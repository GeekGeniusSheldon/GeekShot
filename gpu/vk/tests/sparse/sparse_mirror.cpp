// Sparse VRAM mirrors (sparse_mirror.h; RX_VK_MIRROR_SPARSE, on by default under 16 GB of VRAM): the header's block rules, sparse_release (cut)
// letting idle blocks go, and vk_memory.cpp's use of them wherever a block with no memory could be reached or waited for.
#include "check.h"
#include "src_rules.h"
#include "gpu/vk/sparse_mirror.h"

#include "std_all.h"

namespace {
struct Pool { uint64_t lo, hi; };
constexpr uint64_t K = 64 * 1024;
std::vector<uint8_t> live_of(uint64_t lo, uint64_t hi, std::vector<Pool> pools) {
    return sparse_mirror::live_blocks(lo, hi, K, pools.begin(), pools.end());
}
}  // namespace

TEST_CASE("a sparse mirror's blocks: those a pool is in, spans, runs, copies clipped and cut") {
    // a mirror of 8 blocks; the game's pools in blocks 1 and 3-4 (the second crosses a block's end)
    const uint64_t lo = 0x10000000;
    auto live = live_of(lo, lo + 8 * K, {{lo + K + 100, lo + K + 200}, {lo + 3 * K + 4096, lo + 5 * K - 4096}});
    CHECK_MESSAGE((live == std::vector<uint8_t>({0, 1, 0, 1, 1, 0, 0, 0})), "the blocks a pool is in, and only those");

    // a pool that starts far below the mirror and reaches into it, with a later small one before the mirror
    live = live_of(lo, lo + 4 * K, {{lo - 64 * K, lo + 2 * K - 1}, {lo - 4 * K, lo - 2 * K}});
    CHECK_MESSAGE((live == std::vector<uint8_t>({1, 1, 0, 0})), "an earlier, longer pool still counts");

    // a pool past the mirror's end, one ending at its start, an empty one
    live = live_of(lo, lo + 2 * K, {{lo - K, lo}, {lo + K, lo + K}, {lo + 2 * K, lo + 3 * K}});
    CHECK_MESSAGE((live == std::vector<uint8_t>({0, 0})), "pools touching the ends but not in it, and an empty one, reach nothing");

    // a mirror whose size is not whole blocks: its last block is still a block
    live = live_of(lo, lo + K + 4096, {{lo + K, lo + K + 4096}});
    CHECK_MESSAGE((live.size() == 2 && live[1] == 1 && live[0] == 0), "a last partial block");
    CHECK_MESSAGE(live_of(lo, lo, {{lo, lo + K}}).empty(), "an empty mirror has no blocks");

    // block_span
    size_t a = 0, e = 0;
    sparse_mirror::block_span(K - 1, 2, K, 8, &a, &e);
    CHECK_MESSAGE((a == 0 && e == 2), "a range across a block's end reaches both");
    sparse_mirror::block_span(3 * K, K, K, 8, &a, &e);
    CHECK_MESSAGE((a == 3 && e == 4), "a whole block reaches it alone");
    sparse_mirror::block_span(7 * K, 4 * K, K, 8, &a, &e);
    CHECK_MESSAGE((a == 7 && e == 8), "clamped to the mirror's blocks");
    sparse_mirror::block_span(2 * K, 0, K, 8, &a, &e);
    CHECK_MESSAGE(a == e, "an empty range reaches none");

    // runs
    const std::vector<uint8_t> has = {1, 1, 0, 1, 0, 0, 1, 1};
    std::vector<std::pair<size_t, size_t>> got;
    sparse_mirror::runs(has.size(), [&](size_t i) { return has[i]; }, true, [&](size_t f, size_t c) { got.push_back({f, c}); });
    CHECK_MESSAGE((got == std::vector<std::pair<size_t, size_t>>({{0, 2}, {3, 1}, {6, 2}})), "runs of blocks with memory");
    got.clear();
    sparse_mirror::runs(has.size(), [&](size_t i) { return has[i]; }, false, [&](size_t f, size_t c) { got.push_back({f, c}); });
    CHECK_MESSAGE((got == std::vector<std::pair<size_t, size_t>>({{2, 1}, {4, 2}})), "runs of blocks with none");

    // clip: a copy from one mirror into another, cut where either side's block has no memory
    const auto src_has = [&](uint64_t o) { return has[o / K] != 0; };
    const auto all = [](uint64_t) { return true; };
    auto out = sparse_mirror::clip({{0, 0, 8 * K}}, K, src_has, all);
    CHECK_MESSAGE((out.size() == 3 && out[0].src == 0 && out[0].size == 2 * K && out[1].src == 3 * K && out[1].size == K &&
              out[2].src == 6 * K && out[2].size == 2 * K),
          "a whole copy keeps the blocks with memory, merged");
    // offsets that differ between source and destination: cut at both sides' block ends
    out = sparse_mirror::clip({{K / 2, 0, 2 * K}}, K, all, [&](uint64_t d) { return d < K; });
    CHECK_MESSAGE((out.size() == 1 && out[0].src == K / 2 && out[0].dst == 0 && out[0].size == K),
          "the destination's block with none cut off, though the source's block end is elsewhere");
    out = sparse_mirror::clip({{0, 0, 3 * K}}, K, [&](uint64_t s) { return s / K != 1; }, all);
    CHECK_MESSAGE((out.size() == 2 && out[0].size == K && out[1].src == 2 * K && out[1].size == K), "a hole in the middle");
    out = sparse_mirror::clip({{4096, 4096, 100}}, K, all, all);
    CHECK_MESSAGE((out.size() == 1 && out[0].src == 4096 && out[0].size == 100), "a small copy inside one block, kept whole");
    out = sparse_mirror::clip({{0, 0, K}}, K, [](uint64_t) { return false; }, all);
    CHECK_MESSAGE(out.empty(), "nothing from a source with no memory");

    // cut_src: a pending refill's range cut out of the copies by their source offsets
    out = sparse_mirror::cut_src({{0, 100, 3 * K}}, {{K, 2 * K}});
    CHECK_MESSAGE((out.size() == 2 && out[0].src == 0 && out[0].dst == 100 && out[0].size == K && out[1].src == 2 * K &&
              out[1].dst == 100 + 2 * K && out[1].size == K),
          "a range in the middle cut out, the destinations kept in step");
    out = sparse_mirror::cut_src({{0, 0, K}, {2 * K, 2 * K, K}}, {{K / 2, 5 * K / 2}});
    CHECK_MESSAGE((out.size() == 2 && out[0].size == K / 2 && out[1].src == 5 * K / 2 && out[1].dst == 5 * K / 2 && out[1].size == K / 2),
          "a range over two copies' ends");
    out = sparse_mirror::cut_src({{0, 0, K}}, {{0, K}});
    CHECK_MESSAGE(out.empty(), "a range over the whole copy");
    out = sparse_mirror::cut_src({{0, 0, K}}, {{2 * K, 3 * K}, {K, K}});
    CHECK_MESSAGE((out.size() == 1 && out[0].size == K), "ranges past it, and an empty one, leave it whole");
}

namespace release {
struct Pool {
    enum { MIRROR_ON };
    bool sparse = true;
    int mstate = MIRROR_ON, mirror = 1;
    uint64_t lo = 0, hi = 128, address = 1000, last_value = 4, resident_bytes = 128;
    std::vector<int*> blocks, released;
    std::vector<uint8_t> wanted, has;
    std::vector<uint64_t> block_dead_since, last_bound;
    std::vector<uint32_t> release_gen;
};
struct GuestPool { uint64_t lo, hi; };
struct DeadBlock { int buffer; Pool* pool; size_t index; int* alloc; uint64_t value; uint32_t gen; };
struct { struct { bool sparse_keep = false; } policy; } dev;
std::map<uint64_t, Pool> imported;
std::vector<GuestPool> guest_pools;
std::vector<DeadBlock> dead_blocks;
uint64_t mirror_epoch = 0, mem_rec_value = 5, mirror_bytes = 128;
int64_t st_sparse_released = 0;
std::atomic<uint64_t> pools_gen{0};
int page_updates = 0, stamp_updates = 0;
uint64_t sparse_block(const Pool&) { return 64; }
uint64_t last_bound_of(const Pool& p, size_t i) { return p.last_bound[i]; }
void block_has_set(Pool& p, size_t i, bool value) { p.has[i] = value; }
void guest_pages_set(uint64_t a, uint64_t e, uint64_t address) {
    CHECK((a == 64 && e == 128 && address == 1064));
    ++page_updates;
}
void update_bind_stamp_fast() { ++stamp_updates; }

#include "cut/sparse_release.inc"

void check_release(bool keep) {
    int live_alloc = 1, idle_alloc = 2;
    Pool p;
    p.blocks = {&live_alloc, &idle_alloc};
    p.released = {nullptr, nullptr};
    p.wanted = {0, 0}; p.has = {1, 1};
    p.block_dead_since = {0, 0}; p.last_bound = {0, 0}; p.release_gen = {0, 0};
    imported.clear(); imported.emplace(0, p);
    guest_pools = {{0, 64}}; dead_blocks.clear();
    mirror_bytes = 128; st_sparse_released = 0; pools_gen = 0;
    page_updates = stamp_updates = 0; dev.policy.sparse_keep = keep;
    mirror_epoch = kSparseIdleEpochs;
    sparse_release();
    mirror_epoch += kSparseIdleEpochs;
    sparse_release();
    const Pool& result = imported.begin()->second;
    CHECK((result.blocks[0] == &live_alloc && result.has[0]));
    if (keep) {
        CHECK((result.blocks[1] == &idle_alloc && result.has[1] && !result.released[1]));
        CHECK((result.block_dead_since[1] == 0 && dead_blocks.empty()));
        CHECK((result.resident_bytes == 128 && mirror_bytes == 128));
        CHECK((!page_updates && !stamp_updates && !st_sparse_released && pools_gen == 0));
    } else {
        CHECK((!result.blocks[1] && !result.has[1] && result.released[1] == &idle_alloc));
        CHECK((dead_blocks.size() == 1 && dead_blocks[0].pool == &result && dead_blocks[0].index == 1 &&
               dead_blocks[0].alloc == &idle_alloc && dead_blocks[0].value == 5 && dead_blocks[0].gen == 1));
        CHECK((result.resident_bytes == 64 && mirror_bytes == 64));
        CHECK((page_updates == 1 && stamp_updates == 1 && st_sparse_released == 1 && pools_gen == 1));
    }
}
}  // namespace release

TEST_CASE("sparse_release lets an idle block go (not with sparse_keep), keeps the live one") {
    release::check_release(true);
    release::check_release(false);
}

TEST_CASE("vk_memory.cpp: no block with no memory is reached, copied or read; the binds never waited for on the CPU") {
    const std::string mem = read_repo_file("gpu/vk/vk_memory.cpp");
    src_has_all(src_block(mem, "bool mirror_sparse_on()"), {"getenv(\"RX_VK_MIRROR_SPARSE\")", "const bool asked = v ? !env_value_off(v) : policy_rule::mirror_sparse(device_vram_bytes());",
                                                            "residencyNonResidentStrict", "sparseResidencyBuffer", "return asked && can;"});
    const std::string make = src_block(mem, "bool mirror_make(Pool& pool, VkBuffer made, VmaAllocation made_alloc) {");
    src_has_all(make, {"sparse_mirror::live_blocks(p->lo, p->hi", "sparse_fill(*p, sparse_buf, sparse_req, live)",
                       "sparse_table(*p, ma, 0, p->has.size())", "sparse_mirror::clip(", "sparse_mirror::cut_src(out, pending)",
                       "cap_pages_over(*p, p->lo, p->hi, over)", "mirror_bytes += mirror_size(*p);"});
    src_in_order(make, {"if (p->sparse) {   // (the blocks with memory)", "vkCmdCopyBuffer(upload_command_buffer(), p->buffer, p->mirror, 1, &all)"});
    const std::string bind = src_block(mem, "BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t size, bool written, bool may_copy) {");
    const size_t lock = src_at(bind, "std::lock_guard lk(pools_mu);");
    src_has_all(bind.substr(0, lock), {"sparse_has(*p, off, size)", "sparse_touch(*p, off, size);"});
    const std::string slow = bind.substr(lock);
    src_in_order(slow, {"if (p->sparse && !sparse_has(*p, off, size) && sparse_gaps_outside_pools(*p, off, size)) {",
                        "if (p->sparse && !sparse_has(*p, off, size)) {", "mirror_sync(*p);", "return remember({p->mirror, off, size, 0});"});
    const size_t past = slow.find("sparse_gaps_outside_pools(*p, off, size)"), at = slow.find("if (p->sparse && !sparse_has(*p, off, size)) {");
    if (past < at) src_lacks(slow.substr(past, at - past), {"sparse_want("});
    if (at != std::string::npos)
        src_has_all(slow.substr(at, slow.find("mirror_sync(*p);") - at),
                    {"sparse_want(*p, off, size);", "note_direct_write(*p, off, size)", "p->refill.push_back(", "shadow_forget(",
                     "return remember({p->buffer, off, size, 0});"});
    src_has_all(src_block(mem, "bool sparse_gaps_outside_pools("),
                {"sparse_mirror::live_blocks(lo, hi, b, guest_pools.begin(), guest_pools.end(), live)",
                 "if (!block_has(p, i) && i - a < live.size() && live[i - a]) return false;"});
    const std::string grow = src_block(mem, "void sparse_grow_all(const std::vector<Pool*>& pools) {");
    src_has_all(grow, {"sparse_bind_infos(std::move(infos))", "full_barrier(up,", "shadow_forget(p, c.dstOffset, c.size)",
                       "p.released[i] = nullptr;", "++p.release_gen[i];", "mirror_bytes + taking + b > mirror_budget()", "p.refill.clear();"});
    src_in_order(grow, {"vkCmdCopyBuffer(up, p.buffer, p.mirror", "sparse_table(p, ma, i, i + 1)"});
    src_in_order(grow, {"cap_pages_over(p,", "late_fix_emit(", "vkCmdCopyBuffer(up, buf, p.mirror"});
    src_has_all(src_block(mem, "void sparse_release() {"),
                {"guest_pages_set(a, e, p.address + (a - p.lo))", "dead_blocks.push_back(", "std::max(mem_rec_value, p.last_value)",
                 "|| p.wanted[i]", "if (mirror_epoch - p.block_dead_since[i] < kSparseIdleEpochs) continue;",
                 "mirror_epoch - last_bound_of(p, i) < kSparseIdleEpochs", "p.released[i] = p.blocks[i];"});
    src_has_all(src_block(mem, "void sparse_reap() {"),
                {"dead_blocks.front().value <= mem_completed", "sparse_live.count(d.buffer)", "d.pool->release_gen[d.index] != d.gen",
                 "sparse_bind_infos(std::move(infos), &unbound);", "free_sparse_block(", "sparse_live.erase(d.buffer);", "destroy_sparse_buffer(",
                 "dead_sparse.front().value <= mem_completed", "sparse_frees.front().first <= done", "dead_sparse.front().binds <= done"});
    src_has_all(src_block(mem, "void mirror_free(Pool& p) {"), {"dead_sparse.back().blocks.push_back(a)", "std::erase(sparse_wanted, &p);",
                                                                "if (d.pool == &p) d.pool = nullptr;", "mirror_bytes -= std::min(mirror_bytes, size);"});
    src_has_all(src_block(mem, "void memory_end_submission(VkCommandBuffer cmd, uint64_t part) {"),
                {"if (p->sparse) {   // (longshot: never from a sparse mirror's block with no memory",
                 "if (!sparse_gaps_outside_pools(*p, c.src, c.size)) {"});
    src_has_all(src_block(mem, "void retire_pool(std::map<uint64_t, Pool>::iterator it) {"), {"std::erase(sparse_wanted, old)"});
    src_has_all(src_block(mem, "void memory_begin_submission() {"),
                {"if (mirror_sparse_on()) {", "sparse_release();", "sparse_want_live();", "sparse_grow_all(grow);", "sparse_reap();",
                 "vk: sparse mirrors' buffers: %lld taken from the spares, %lld made new; %lld kept as spares, %lld destroyed"});
    src_has_all(src_block(mem, "void sparse_want_live() {"), {"sparse_mirror::live_blocks(", "if (live[i] && !p.blocks[i])"});
    src_has_all(src_block(mem, "void cap_pages_over(Pool& p, uint64_t lo, uint64_t hi, std::map<VkBuffer, std::vector<VkBufferCopy>>& over) {"),
                {"if (p.sparse) {", "block_has(p, (size_t)blk)"});
    CHECK(src_count(read_repo_file("gpu/vk/vk_replay.cpp"),
                    "if (memory_sparse_wait(&sparse_wait)) si.waitSemaphoreInfoCount = 1, si.pWaitSemaphoreInfos = &sparse_wait;") == 4);
    const std::string tl = src_block(mem, "VkResult sparse_tl_bind(");
    src_has_all(tl, {"si.pSignalSemaphores = &sparse_tl;"});
    src_in_order(tl, {"vkCreateSemaphore(", "vkQueueBindSparse(dev.queue, 1, &si, VK_NULL_HANDLE)"});
    for (const char* fn : {"bool sparse_bind_infos(", "VkResult memory_sparse_bind("}) {
        const std::string b = src_block(mem, fn);
        CAPTURE(fn);
        src_lacks(b, {"vkWaitSemaphores("});
        src_in_order(b, {"std::lock_guard qk(dev.present_mu);", "sparse_tl_bind("});
    }
    const std::string tex = read_repo_file("gpu/vk/vk_texture.cpp");
    const std::string flush = src_block(tex, "bool sparse_flush(Texture* tex) {");
    src_has_all(flush, {"memory_sparse_bind(bi, !no_idle, &signaled)", "tex->sparse_tl = signaled;"});
    src_lacks(flush, {"vkWaitForFences(", "vkQueueBindSparse("});
    src_has_all(src_block(tex, "bool readback_submit_wait() {"), {"if (memory_sparse_wait(&sparse_wait))"});
    src_has_all(src_block(tex, "void destroy_later(Texture& tex, uint64_t completed) {"), {"memory_sparse_done(tex.sparse_tl)"});
    const std::string vma = read_repo_file("gpu/vk/vk_vma.cpp");
    src_has_all(src_block(vma, "bool create_sparse_buffer("),
                {"VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT", "vkGetBufferMemoryRequirements"});
    src_has_all(src_block(vma, "bool alloc_sparse_block("),
                {"r.size = req.alignment;", "VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT", "VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT"});
}
