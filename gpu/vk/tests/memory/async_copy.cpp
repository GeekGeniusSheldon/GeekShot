// RX_VK_ASYNC_IMPORT's copy is what the import would have shown (the map-change proposal 04's B1; gpu/vk/vk_memory.cpp).
//
// With the switch on, a read binding of at most 4 MB in a chunk not imported yet sends the chunk's import to a background thread
// and is served from a copy in the recording's stream meanwhile. That copy was made from live guest memory at record time: with
// the render thread on, a frame after the submission the draw belongs to, and before the GPU had written back pages it had yet to
// (the import reads them in queue order, after those write-backs). A range bound by many draws was copied again for each, and the
// stream had no indirect usage, though a draw's or a dispatch's arguments go through the same binding.
//
// Now the copy is read as submitted (the captures' pages over guest memory, as memory_read_as_submitted reads), at the physical
// range the import will hold; a range with a page the GPU has yet to write back, or a late capture copy, takes the synchronous
// path, which waits for the import; and a range copied before in the same recording, as of the same capture, takes that copy.
// The first two cases run gpu/vk/async_copy.h's rules (late, Memo); the rest checks the wiring in the source. Ported from dyst's
// tests/async_copy_test.cpp + tests/test_async_copy.py on #3412.
#include "check.h"
#include "src_rules.h"
#include "gpu/vk/async_copy.h"

#include <cstdint>
#include <vector>

namespace {
struct Ref {
    uint64_t buffer = 0, offset = 0;
};
}  // namespace

TEST_CASE("async_copy::late refuses a range with a page the copy cannot take now") {
    // (late: a page whose write-back the GPU has not finished, or a late capture copy; the pages asked are the range's own)
    uint64_t asked_first = 0, asked_last = 0;
    uint64_t wb = 0;
    std::vector<uint64_t> held;
    std::vector<uint64_t> looked;
    const auto wb_max = [&](uint64_t first, uint64_t last) { return asked_first = first, asked_last = last, wb; };
    const auto is_held = [&](uint64_t page) {
        looked.push_back(page);
        for (uint64_t h : held)
            if (h == page) return true;
        return false;
    };
    CHECK(!async_copy::late(0x10000, 256, 100, wb_max, is_held));
    CHECK((asked_first == 0x10 && asked_last == 0x10 && looked.size() == 1 && looked[0] == 0x10));
    // (a range across a page's end: both pages)
    looked.clear();
    CHECK(!async_copy::late(0x10FFF, 2, 100, wb_max, is_held));
    CHECK((asked_first == 0x10 && asked_last == 0x11 && looked.size() == 2));
    // (4 MB from a page's start: 1024 pages, the last one 0x10 + 1023)
    looked.clear();
    CHECK(!async_copy::late(0x10000, 4ull << 20, 100, wb_max, is_held));
    CHECK((asked_last == 0x10 + 1023 && looked.size() == 1024));
    // (the GPU's progress: a write-back at it is done, one past it is not)
    wb = 100;
    CHECK(!async_copy::late(0x10000, 4096, 100, wb_max, is_held));
    wb = 101;
    CHECK(async_copy::late(0x10000, 4096, 100, wb_max, is_held));
    wb = 0;
    // (a late capture copy in the middle of the range)
    held = {0x12};
    CHECK(async_copy::late(0x10000, 3 * 4096, 100, wb_max, is_held));
    CHECK(!async_copy::late(0x10000, 2 * 4096, 100, wb_max, is_held));
    held.clear();
    // (nothing to read: not late; a range past the address space's end: refused, the safe side. No page asked of either)
    looked.clear(), asked_first = asked_last = 7;
    CHECK(!async_copy::late(0x10000, 0, 100, wb_max, is_held));
    CHECK(async_copy::late(UINT64_MAX - 10, 4096, 100, wb_max, is_held));
    CHECK((looked.empty() && asked_first == 7 && asked_last == 7));
}

TEST_CASE("async_copy::Memo gives a copy back only within its recording and capture") {
    // (the memo: the same range in the same recording, as of the same capture, takes the copy; anything else does not)
    async_copy::Memo<Ref> memo;
    CHECK(!memo.find(0x10000, 256, 1, 5));
    memo.put(0x10000, 256, 1, 5, Ref{11, 512});
    const Ref* r = memo.find(0x10000, 256, 1, 5);
    REQUIRE(r);
    CHECK((r->buffer == 11 && r->offset == 512));
    CHECK(!memo.find(0x10000, 256, 2, 5));    // (the next recording: its stream is another)
    CHECK(!memo.find(0x10000, 256, 1, 6));    // (a capture taken since: the bytes as submitted are others)
    CHECK(!memo.find(0x10000, 512, 1, 5));    // (another size)
    CHECK(!memo.find(0x10100, 256, 1, 5));    // (another start)
    // (no recording: never a copy, even one put with 0)
    memo.put(0x20000, 64, 0, 5, Ref{12, 0});
    CHECK(!memo.find(0x20000, 64, 0, 5));
    // (two ranges in one slot: the later one's copy, the earlier one copied again)
    uint64_t other = 0x10000 + 256;
    while (async_copy::Memo<Ref>::slot_of(other, 256) != async_copy::Memo<Ref>::slot_of(0x10000, 256)) other += 256;
    memo.put(other, 256, 1, 5, Ref{13, 0});
    CHECK(!memo.find(0x10000, 256, 1, 5));
    const Ref* later = memo.find(other, 256, 1, 5);
    REQUIRE(later);
    CHECK(later->buffer == 13);
    // (ranges a page apart spread over the slots, not into a few)
    std::vector<int> used(64, 0);
    for (uint64_t g = 0; g < 64 * 4096; g += 4096) used[async_copy::Memo<Ref>::slot_of(0x40000000 + g, 4096)]++;
    int empty = 0;
    for (int u : used) empty += u == 0;
    CHECK(empty < 32);
}

TEST_CASE("RX_VK_ASYNC_IMPORT's copy is read as submitted, refused for late pages, taken again within its recording") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const size_t from = draw.find("constexpr VkBufferUsageFlags kStreamUse =");
    REQUIRE(from != std::string::npos);
    CHECK_MESSAGE(src_has(draw.substr(from, draw.find(';', from) - from), "VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT"),
                  "the recording's stream has no indirect usage (kStreamUse), and gpu_buffer_bind serves a draw's arguments from a "
                  "copy in it under RX_VK_ASYNC_IMPORT");
    const std::string memory = read_repo_file("gpu/vk/vk_memory.cpp");
    const std::string bind = src_block(memory, "BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t size, bool written, bool may_copy) {");
    const size_t a = src_at(bind, "static const bool async_import =");
    const std::string async_block = bind.substr(a, src_at(bind, "Pool* p = pool_of(guest, size);", a) - a);
    CHECK_MESSAGE((!src_has(async_block, "host->gpu_ptr") && !src_has(async_block, "stream_copy(")),
                  "gpu_buffer_bind's RX_VK_ASYNC_IMPORT copy reads live guest memory at record time, not as submitted");
    // (4d39e6a9a: never for a binding the GPU may write or whose device address is taken: may_copy)
    src_has_all(async_block, {"!written && may_copy &&", "import_in_background(guest, size))\n            if (const BufferRef r = async_copy_binding(guest, size)) return r;"});
    // (F8 on #3412: an indirect indexed draw's indices, bound by asking for 4 bytes, are never a copy: fast_vi_bind passes
    // may_copy on and goes past the span lookup, which binds with copies allowed; the async DLSS tail copies only what may be)
    const std::string vi = src_block(draw, "inline BufferRef fast_vi_bind(uint64_t addr, uint64_t size, bool may_copy = true) {");
    src_in_order(vi, {"return gpu_buffer_bind(addr, size, false, may_copy);", "if (!may_copy) return gpu_buffer_bind(addr, size, false, false);",
                      "gpu_buffer_bind_with_span(addr, size, &span);"});
    CHECK(src_has(draw, ": fast_vi_bind(d.ibuf, 4, false);"));
    // (and the 8-bit widening before such a draw, which binds the same 4 bytes: BeanBot's F8 again at 340637995)
    const std::string w8 = src_block(draw, "void widen8_before_draw(");
    CHECK(src_has(w8, ": gpu_buffer_bind(d.ibuf, indirect ? 4 : index_bytes(d), false, !indirect);"));
    src_has_all(bind, {"if (!tl_span_out && (may_copy || !tail_open)) {", "if (tail_open && !written && size && !may_copy) memory_tail_in_place("});
    CHECK(src_has(memory, "BufferRef async_copy_binding("));
    const std::string copy = src_block(memory, "BufferRef async_copy_binding(uint64_t guest, uint64_t size) {");
    CHECK_MESSAGE(!src_has(copy, "host->gpu_ptr"), "async_copy_binding reads live guest memory");
    // (the refusal before anything is sent, and before "under way" says yes: a binding refused imports its own chunk alone, as
    // with the switch off, rather than wait behind the background queue's 16)
    const std::string late = src_block(memory, "bool async_copy_late(uint64_t guest, uint64_t size) {");
    src_in_order(late, {"return async_copy::late(", "guest, size, vk_timeline_completed(),", "std::lock_guard wk(wb_pages_mu);",
                        "wb_pages.max_in(first, last, nullptr)", "late_pages.count((uint32_t)page)",
                        "late_defer.count((uint32_t)page)"});
    CHECK_MESSAGE((src_count(late, "wb_pages_mu") == 1 && src_at(late, "std::lock_guard wk(wb_pages_mu);") < src_at(late, "wb_pages.max_in(")),
                  "async_copy_late holds the write-backs' lock beyond their own lookup");
    const std::string send = src_block(memory, "bool import_in_background(uint64_t guest, uint64_t size) {");
    src_in_order(send, {"for (auto o = imported.lower_bound(b); o != imported.begin();) {",
                        "if (g.why != import_grow::Why::kGrown && !held_now) {", "if (async_copy_late(guest, size)) {", "st_async_late++;",
                        "return false;",
                        "if (held_now) {",   // (a held range's copy: promised only once the copy said yes)
                        "std::lock_guard lk(bg_mu);", "if ((x >= lo && x < hi) || (x <= guest && end >= guest + size)) return true;",
                        "bg_queue.push_back({g.lo, g.hi});"});
    CHECK_MESSAGE(src_at(memory, "bool async_copy_late(") < src_at(memory, "bool import_in_background("),
                  "vk_memory.cpp defines async_copy_late after import_in_background, which asks it");
    CHECK_MESSAGE((!src_has(copy, "async_copy::late(") && !src_has(copy, "async_copy_late(")),
                  "async_copy_binding asks the refusal again: import_in_background asks it before it sends");
    // (the memo first; the read as submitted at the physical range; the copy; the memo)
    src_in_order(copy, {"const uint64_t rec = recording_number(), view = cap_view_gen.load(std::memory_order_acquire);",
                        "if (!rec || !size) return {};", "memo.find(guest, size, rec, view)",
                        "const int read = submitted_read_unlocked(guest, bytes.data(), size, at, live);",
                        "const int64_t from = mapped_submitted_read_locked(guest, at, bytes.data(), size);",
                        "if (!from && live) std::memcpy(bytes.data(), live, size);", "const BufferRef r = stream_copy(bytes.data(), size);",
                        "memo.put(guest, size, rec, view, r);"});
    CHECK(src_has(draw, "uint64_t recording_number() { return cur ? cur->ub_snap_epoch : 0; }"));
}

TEST_CASE("the bindings that are written, or read by device address, are never served a copy (BeanBot's F2 and F3 on #3412)") {
    // (a copy is a read of guest memory as submitted, in the recording's stream: a write lands in it, lost; and the stream has
    // no device address. gpu_buffer_bind's may_copy is the only fence, so each such call site passes false)
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK_MESSAGE(src_count(draw, "gpu_buffer_bind(base, n, d.is_written && !bare, !d.is_written)") == 1,
                  "build_descriptors' storage binding lets a written one take a copy: the shader's writes go to the stream");
    CHECK_MESSAGE(src_count(draw, "gpu_buffer_bind(base, m, d.is_written && !bare, !d.is_written)") == 2,
                  "build_descriptors' storage binding lets a written one take a copy: the shader's writes go to the stream");
    CHECK_MESSAGE(src_has(draw, "gpu_buffer_bind(base, wide_n, false, !d.is_written)"),
                  "the longer binding of a written storage buffer may take a copy: an import sent and stream spent for nothing");
    CHECK_MESSAGE((src_has(draw, "const BufferRef args = gpu_buffer_bind(d.indirect, bytes, false, false);") &&
                   src_has(draw, "gpu_buffer_bind(d.indirect, 8, false, false)")),
                  "a mesh fallback's records, read by device address, may take a copy: the stream has no device address");
    const std::string temporal = read_repo_file("gpu/vk/vk_temporal.cpp");
    for (int k = 0; k < 4; k++)
        CHECK_MESSAGE(src_has(temporal, ("gpu_buffer_bind(reads.gpu[" + std::to_string(k) + "], reads.size[" + std::to_string(k) +
                                         "], false, false)").c_str()),
                      "a skinned draw's read, by device address, may take a copy: the stream has no device address");
    for (const char* f : {"gpu/vk/vk_rt_scene.cpp", "gpu/vk/vk_rt_hit.cpp"})
        CHECK_MESSAGE(src_has(read_repo_file(f), "gpu_buffer_bind(gpu, size, false, false)"),
                      "a ray tracing guest_address may take a copy: the stream has no device address");
}
