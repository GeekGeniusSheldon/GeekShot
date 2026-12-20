// RX_VK_ASYNC_IMPORT's read binding next to an import grows it in the background too (gpu/vk/import_grow.h; the map-change
// proposal 04, after B1/B2).
//
// With the switch on, a read binding in a chunk not imported yet is served from a copy while a background thread imports the
// chunk. One next to an import (its chunks overlap one that does not hold it) still grew that import on the replay thread: a tour
// Hyrule Field <-> Market twice left 51 such imports there, 588 ms, the most of what the switch left. Now its range is grown over
// the imports it overlaps, as pool_lookup's plan grows a synchronous one, and sent too; when it is in, bg_drain takes in the imports
// it holds whole (retired, what is known of them carried, as pool_lookup's merge does) and drops it when one reaches past it.
// Not grown, nor taken in when drained: over an import the GPU wrote past what is copied back (gpu_only) or through its mirror
// (gpu_written: a write-back can be left out). Over one with a mirror made, grown; drained only at gpu_buffer_bind's lookups in a
// recording (drain_may_mirror, mirror_upload), where the new pool's mirror is made at once as a binding makes one, inheriting the
// old (else kept for a later drain: the table would point shaders at guest memory meanwhile); in a buffer allocated before the
// old pools are retired, so a driver that refuses the VRAM drops the import and holds the range (the pools, mirrors and page
// table left as they are), and wanted in place of one whose mirror was wanted. Not grown over one the GPU writes in place in a
// submission not done yet (Pool::direct_write_value past mem_completed, noted by note_direct_write and by a storage texel buffer's
// gpu_buffer, carried by both merges and the mirrors' trim): the copy served meanwhile reads guest memory before that write. Not
// grown past 64 MB (the thread holds the import gate for the whole import), or with RX_VK_ASYNC_GROW=0, which also has the drain
// take in only the import at its own start, as before (and so does RX_VK_FOLLOW_STORES=1: a shader's store through the page table
// into a neighbour is noted nowhere). To a range ImportHolds holds: the copy is served and nothing sent. Both merges carry the
// pools' direct_write_epoch too (mirror_make's guard). The pool drained carries when the ones it took in were last bound (else it
// is idle at once and given back under pressure). A lookup waits for a grown import that holds its range only while it is being
// made (bg_current), in chunks only.
//
// The first cases run import_grow.h's rules alone; the last checks the wiring in vk_memory.cpp (bg_drain, pool_lookup and
// import_in_background also run in import_reach.cpp's fixture). Ported from dyst's tests/import_grow_test.cpp +
// tests/test_import_grow.py on #3412.
#include "check.h"
#include "src_rules.h"
#include "gpu/vk/import_grow.h"

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#define OK(...) CHECK((__VA_ARGS__))


using import_grow::Import;
using import_grow::Take;
using import_grow::Why;

static constexpr uint64_t MB = 1ull << 20, C = 4 * MB, A = 0x1000000000ull;
static std::map<uint64_t, Import> imported;   // (by start, disjoint, as vk_memory.cpp's table)
static std::vector<std::pair<uint64_t, uint64_t>> holds;   // (ranges the driver refused not long ago: ImportHolds)
static int asked;
static std::vector<Import> overlapping(uint64_t lo, uint64_t hi) {
    asked++;
    std::vector<Import> out;
    for (const auto& [at, o] : imported)
        if (o.lo < hi && o.hi > lo) out.push_back(o);
    return out;
}
static bool held(uint64_t lo, uint64_t hi) {
    for (const auto& [a, b] : holds)
        if (a == lo && b == hi) return true;
    return false;
}
static void add(uint64_t lo, uint64_t hi, bool gpu_only = false, bool gpu_written = false, bool mirrored = false,
                bool writing = false, uint64_t heat = 0) {
    imported[lo] = {lo, hi, gpu_only, gpu_written, mirrored, writing, false, heat};
}
// (mirror_fits: room for a mirror of so many bytes, or for a hot one; what it was asked)
static uint64_t room = UINT64_MAX, hot_from = 0, fits_lo, fits_hi, fits_heat;
static int fits_asked;
static bool fits(uint64_t lo, uint64_t hi, uint64_t heat) {
    fits_asked++, fits_lo = lo, fits_hi = hi, fits_heat = heat;
    return hi - lo <= room || (hot_from && heat >= hot_from);
}
static import_grow::Range grow(uint64_t lo, uint64_t hi, bool on = true, uint64_t most = import_grow::kMost) {
    return import_grow::grow(lo, hi, on, most, overlapping, held, fits);
}

TEST_CASE("the range grown over the imports it overlaps, and what refuses it") {
    // no import there: the binding's chunks as they are (a fresh chunk's import, as B1 sent it)
    imported.clear();
    auto r = grow(A, A + C);
    OK(r.why == Why::kGrown && r.lo == A && r.hi == A + C);
    // a binding across an import's end into the next chunk: the range grown down over it (the synchronous path's merge)
    add(A, A + C);
    r = grow(A, A + 2 * C);
    OK(r.why == Why::kGrown && r.lo == A && r.hi == A + 2 * C);
    // its chunks starting below an import that reaches past them: grown up over it
    imported.clear(), add(A + C, A + 3 * C);
    r = grow(A, A + 2 * C);
    OK(r.why == Why::kGrown && r.lo == A && r.hi == A + 3 * C);
    // grown over one, it reaches the next: grown again, until none reaches past it (asked again after each growth)
    imported.clear(), add(A, A + 2 * C), add(A + 2 * C, A + 4 * C), add(A + 5 * C, A + 6 * C);
    asked = 0;
    r = grow(A + C, A + 3 * C);
    OK(r.why == Why::kGrown && r.lo == A && r.hi == A + 4 * C && asked >= 2);
    // an import next to the range, not overlapping it, is not taken: the imports stay apart where they only meet
    imported.clear(), add(A, A + C);
    r = grow(A + C, A + 2 * C);
    OK(r.why == Why::kGrown && r.lo == A + C && r.hi == A + 2 * C);

    // refused, the synchronous path's: over an import the GPU wrote past what is copied back (its bytes in its mirror alone,
    // and the copy served meanwhile reads guest memory)
    imported.clear(), add(A, A + C, true);
    OK(grow(A, A + 2 * C).why == Why::kGpuOnly);
    imported.clear(), add(A, A + C), add(A + C, A + 2 * C, true);
    OK(grow(A + C / 2, A + C + C / 2).why == Why::kGpuOnly);   // (the second one, reached by the binding itself)
    // (written through its mirror: a write-back left out keeps those bytes there alone too)
    imported.clear(), add(A, A + C, false, true);
    OK(grow(A, A + 2 * C).why == Why::kGpuWritten);
    imported.clear(), add(A, A + C), add(A + C, A + 2 * C, false, true);
    OK(grow(A + C / 2, A + C + C / 2).why == Why::kGpuWritten);
    OK(grow(A + 3 * C, A + 4 * C).why == Why::kGrown);   // (one apart from it: as it is)
    // (with a mirror: grown over it, as over one with none. The drain decides when it is taken in: takes_in, below)
    imported.clear(), add(A, A + C, false, false, true);
    r = grow(A, A + 2 * C);
    OK(r.why == Why::kGrown && r.lo == A && r.hi == A + 2 * C && r.over);
    imported.clear(), add(A, A + C), add(A + C, A + 3 * C, false, false, true);
    r = grow(A + C / 2, A + C + C / 2);
    OK(r.why == Why::kGrown && r.lo == A && r.hi == A + 3 * C);
    // (written in place by a submission not done yet: the copy served meanwhile would read guest memory before that write)
    imported.clear(), add(A, A + C, false, false, false, true);
    OK(grow(A, A + 2 * C).why == Why::kWriting);
    imported.clear(), add(A, A + 2 * C), add(A + 2 * C, A + 3 * C, false, false, false, true);
    OK(grow(A + C, A + 2 * C + C / 2).why == Why::kWriting);   // (the binding reaches both)
    // (reached only once grown: the merge escape leaves a smaller import inside a larger one, pool_lookup's "left
    // overlapping"; the range grows over the larger, then overlaps the smaller. Each pass asks each refusal)
    for (int k = 0; k < 2; k++) {
        imported.clear(), add(A, A + 4 * C), add(A + C, A + 2 * C, false, false, k == 0, k == 1);
        asked = 0;
        r = grow(A + 3 * C + C / 2, A + 4 * C + C / 2);
        OK(r.why == (k == 0 ? Why::kGrown : Why::kWriting) && asked == 2);   // (a mirror: grown, k == 0)
    }
    // (over a mirror whose new one would not fit: not sent, left to the synchronous path. Sent, the drain would drop it and the
    // next binding there send it again (the cold review of the L1 fix on #3412). Asked for the range grown, with the heat of
    // every import it holds; not asked where none has a mirror)
    imported.clear(), add(A, A + C, false, false, true, false, 5), add(A + C, A + 2 * C, false, false, false, false, 7);
    room = C, fits_asked = 0;
    r = grow(A + C / 2, A + C + C / 2);
    OK(r.why == Why::kNoRoom && r.over && fits_asked == 1 && fits_lo == A && fits_hi == A + 2 * C && fits_heat == 12);
    hot_from = 12;   // (hot enough for the last of the budget: sent)
    OK(grow(A + C / 2, A + C + C / 2).why == Why::kGrown);
    hot_from = 0, room = 2 * C;
    OK(grow(A + C / 2, A + C + C / 2).why == Why::kGrown);
    imported.clear(), add(A, A + C), room = 0, fits_asked = 0;
    OK(grow(A, A + 2 * C).why == Why::kGrown && fits_asked == 0);   // (no mirror there: no mirror to make)
    imported.clear(), room = 0;
    OK(grow(A, A + C).why == Why::kGrown && fits_asked == 0);   // (no import there: as before growth)
    // (held as well: kHeld, the copy served and nothing sent. Left to the synchronous path, the same range is held there and
    // the binding would get nothing; the drain never sees a held range, so there is no drop to loop on)
    holds = {{A, A + 2 * C}};
    imported.clear(), add(A, A + C, false, false, true), fits_asked = 0;
    OK(grow(A, A + 2 * C).why == Why::kHeld && fits_asked == 0);
    holds.clear(), room = UINT64_MAX;
    // the switch off
    imported.clear(), add(A, A + C);
    OK(grow(A, A + 2 * C, false).why == Why::kOff);
    OK(grow(A + 4 * C, A + 5 * C, false).why == Why::kGrown);   // (the switch only matters next to an import)

    // past most (64 MB): refused once grown past it, and the binding's own chunks as before
    imported.clear(), add(A, A + import_grow::kMost - C);
    OK(grow(A + import_grow::kMost - 2 * C, A + import_grow::kMost + C).why == Why::kTooLarge);
    r = grow(A + import_grow::kMost - 2 * C, A + import_grow::kMost);
    OK(r.why == Why::kGrown && r.lo == A && r.hi == A + import_grow::kMost);   // (64 MB exactly)
    OK(grow(A + import_grow::kMost - 2 * C, A + import_grow::kMost, true, 32 * MB).why == Why::kTooLarge);   // (a lesser most)
    imported.clear();   // (a binding whose chunks alone are larger, next to no import: sent as before growth)
    OK(grow(A, A + 2 * import_grow::kMost).why == Why::kGrown);
    OK(grow(A, A + 2 * C, true, 0).why == Why::kGrown);   // (most 0: nothing to grow, sent as it is)
    imported.clear(), add(A, A + C);
    OK(grow(A, A + 2 * C, true, 0).why == Why::kTooLarge);   // (and over an import, refused)

    // grown to a range the driver refused not long ago: held (the caller serves the copy and sends nothing). The binding's
    // own chunks next to no import are sent as before growth, held or not (import_pool returns at once for those, as it did)
    imported.clear(), add(A, A + C), holds = {{A, A + 2 * C}};
    OK(grow(A + C / 2, A + 2 * C).why == Why::kHeld);
    holds = {{A + C, A + 2 * C}};
    OK(grow(A + C / 2, A + 2 * C).why == Why::kGrown);   // (another range held: grown)
    imported.clear(), add(A + C, A + 2 * C), holds = {{A, A + 2 * C}};
    r = grow(A, A + 2 * C);   // (holding an import whole, its ends where they were: held too)
    OK(r.why == Why::kHeld && r.over);
    imported.clear(), holds = {{A, A + C}};
    OK(grow(A, A + C).why == Why::kGrown);
    holds.clear();
}

TEST_CASE("the imports a drained import takes in, kept for a later drain, or dropped") {
    // drained: the imports it holds whole are taken in; one reaching past it, or one the GPU wrote past its copy since the range
    // was sent (the synchronous path takes it in, at a binding, and its mirror with it), drops it. One with a mirror made: taken
    // in where the drain can make the new pool's mirror at once (may_mirror: at a binding), else kept for a later drain
    // (on and may_mirror as a binding's drain in a recording has them, where a case does not say)
    const auto takes_in = [](uint64_t lo, uint64_t hi, const std::vector<Import>& o, bool on = true, bool may_mirror = true,
                             bool fits = true) {
        return import_grow::takes_in(lo, hi, o, on, may_mirror, fits);
    };
    OK(takes_in(A, A + 2 * C, {}) == Take::kIn);
    OK(takes_in(A, A + 2 * C, {{A, A + C, false, false}}) == Take::kIn);
    OK(takes_in(A, A + 4 * C, {{A, A + C, false, false}, {A + 2 * C, A + 4 * C, false, false}}) == Take::kIn);
    OK(takes_in(A, A + 4 * C, {{A, A + C, false, false}, {A + 2 * C, A + 4 * C, true, false}}) == Take::kDrop);   // (GPU-only since)
    OK(takes_in(A, A + 4 * C, {{A, A + C, false, false}, {A + 2 * C, A + 4 * C, false, true}}) == Take::kDrop);   // (written since)
    OK(takes_in(A, A + 2 * C, {{A, A + C, true, false}}) == Take::kDrop);   // (the import at its own start too)
    OK(takes_in(A, A + 2 * C, {{A + C, A + 3 * C, false, false}}) == Take::kDrop);   // (grown further by a synchronous import meanwhile)
    OK(takes_in(A + C, A + 2 * C, {{A, A + 2 * C, false, false}}) == Take::kDrop);   // (a chunk imported ahead that an import since covers in part)
    // (a mirror made since: in where the drain makes the new one; later where it cannot, the imports left as they are)
    const std::vector<Import> mirrored{{A, A + C, false, false}, {A + 2 * C, A + 4 * C, false, false, true}};
    OK(takes_in(A, A + 4 * C, mirrored) == Take::kIn);
    OK(takes_in(A, A + 4 * C, mirrored, true, true) == Take::kIn);
    OK(takes_in(A, A + 4 * C, mirrored, true, false) == Take::kLater);
    OK(takes_in(A, A + 2 * C, {{A, A + C, false, false, true}}, true, false) == Take::kLater);   // (at its own start too)
    OK(takes_in(A, A + 4 * C, {{A, A + C, false, false}}, true, false) == Take::kIn);   // (none mirrored: in, anywhere)
    // (BeanBot's L1 on #3412: over a mirror, taken in only where the new mirror is made. Its mirror would not fit: dropped, the
    // old mirrors and the page table's entries for them left as they are, not retired for a pool with none)
    OK(takes_in(A, A + 4 * C, mirrored, true, true, false) == Take::kDrop);
    OK(takes_in(A, A + 2 * C, {{A, A + C, false, false, true}}, true, true, false) == Take::kDrop);   // (at its own start too)
    OK(takes_in(A, A + 4 * C, {{A, A + C, false, false}}, true, true, false) == Take::kIn);   // (none mirrored: no mirror to make)
    OK(takes_in(A, A + 4 * C, mirrored, true, false, false) == Take::kLater);   // (not at a binding: later, as before)
    // (and BeanBot's L2: one written in place in this part, by a store or a storage texel buffer, keeps the new mirror from being
    // made in this part (mirror_make's guard): later, whichever of them was written)
    const std::vector<Import> written_now{{A, A + C, false, false, false, false, true}, {A + 2 * C, A + 4 * C, false, false, true}};
    OK(takes_in(A, A + 4 * C, written_now) == Take::kLater);
    OK(takes_in(A, A + 2 * C, {{A, A + C, false, false, true, true, true}}) == Take::kLater);
    OK(takes_in(A, A + 2 * C, {{A, A + C, false, false, false, false, true}}) == Take::kIn);   // (no mirror there: in)
    // (one it would drop all the same, with a mirrored one beside it: dropped, not kept)
    OK(takes_in(A, A + 4 * C, {{A, A + C, false, false, true}, {A + 2 * C, A + 4 * C, false, true}}, true, false) == Take::kDrop);
    OK(takes_in(A, A + 2 * C, {{A, A + C, false, false, true}, {A + C, A + 3 * C, false, false}}, true, false) == Take::kDrop);
    // (in place now is no reason to drop it: guest memory is the import's, and the write lands in both)
    OK(takes_in(A, A + 2 * C, {{A, A + C, false, false, false, true}}) == Take::kIn);
    // the switch off: only the import at its own start, as before growth
    OK(takes_in(A, A + 2 * C, {{A, A + C, false, false}}, false) == Take::kIn);
    OK(takes_in(A, A + 2 * C, {{A + C, A + 2 * C, false, false}}, false) == Take::kDrop);
    OK(takes_in(A, A + 4 * C, {{A, A + C, false, false}, {A + 2 * C, A + 4 * C, false, false}}, false) == Take::kDrop);
    OK(takes_in(A, A + 2 * C, {}, false) == Take::kIn);
    OK(takes_in(A, A + 2 * C, {{A, A + C, false, false, true}}, false, false) == Take::kLater);   // (a mirror at its start)
}

TEST_CASE("a lookup waits for an import under way that will hold its range") {
    // a lookup waits for an import under way that will hold its range: its own, a chunk of it imported ahead, or one grown
    // while it is being made (one queued behind others: the lookup imports its own range)
    using import_grow::waited_for;
    const uint64_t lo = A + C + 16, hi = A + C + 64;   // (a binding in the second chunk)
    OK(waited_for(lo, lo + C, lo, hi, A + C, A + 2 * C, false, false));            // (the range's own, by pool)
    OK(waited_for(A + C, A + 2 * C, lo, hi, A + C, A + 2 * C, true, false));       // (its chunk, queued or not)
    OK(waited_for(A, A + 2 * C, lo, hi, A + C, A + 2 * C, true, true));            // (grown from the chunk below over it, started)
    OK(!waited_for(A, A + 2 * C, lo, hi, A + C, A + 2 * C, true, false));          // (the same, still queued)
    OK(!waited_for(A, A + C, lo, hi, A + C, A + 2 * C, true, true));               // (the chunk below alone: not for it)
    OK(!waited_for(A, A + C + 32, lo, hi, A + C, A + 2 * C, true, true));          // (one that reaches into it but not past it)
    // (by pool: the lookup finds its import by its own start after the wait, so only that one is waited for)
    OK(waited_for(lo, hi, lo, hi, lo, hi, false, false));
    OK(!waited_for(A, A + 2 * C, lo, hi, lo, hi, false, true));
}

TEST_CASE("vk_memory.cpp's wiring of the growth: the switch, import_in_background, bg_drain, pool_lookup, the stores noted") {
    const std::string memory = read_repo_file("gpu/vk/vk_memory.cpp");
    const std::string mirrored = "q.mstate == Pool::MIRROR_ON";
    // (the switch read once, for the three places that follow it)
    const std::string grow_on = src_block(memory, "bool async_grow_on() {");
    CHECK_MESSAGE(src_has(grow_on, "env_on_or(\"RX_VK_ASYNC_GROW\", 1)"), "async_grow_on does not read RX_VK_ASYNC_GROW, on by default");
    // (a shader's store through the page table, RX_VK_FOLLOW_STORES=1, into a neighbour is noted nowhere)
    CHECK_MESSAGE(src_has(grow_on, "&& !env_on_or(\"RX_VK_FOLLOW_STORES\", 0)"),
                  "async_grow_on grows beside imports under RX_VK_FOLLOW_STORES=1, whose stores are not noted");
    const std::string send = src_block(memory, "bool import_in_background(uint64_t guest, uint64_t size) {");
    // (grown before the copy's refusal and before anything is sent; the imports it overlaps with what refuses them; the grown
    // range is what goes to the thread and what the queue keeps as under way)
    // (held: the copy served, nothing sent, after the copy's own refusal)
    src_in_order(send, {("over.push_back({q.lo, q.hi, q.gpu_only, q.gpu_written, " + mirrored + ",").c_str(),
                        "q.direct_write_value > mem_completed, q.direct_write_epoch == mirror_epoch,",
                        "std::lock_guard lk(import_holds_mu);", "return !import_holds.allow(a, b, now) || !grow_holds.allow(a, b, now);",
                        "const import_grow::Range g = import_grow::grow(lo, hi, async_grow_on(), import_grow::kMost, overlapping, held, fits);",
                        "const bool held_now = g.why == import_grow::Why::kHeld;", "if (g.why != import_grow::Why::kGrown && !held_now) {",
                        "st_bg_grow_refused[(int)g.why]++;", "if (async_copy_late(guest, size)) {", "if (held_now) {",
                        "st_bg_grow_refused[(int)g.why]++;", "return true;", "std::lock_guard lk(bg_mu);",
                        "bg_inflight.emplace(g.lo, g.hi);", "bg_queue.push_back({g.lo, g.hi});"});
    CHECK_MESSAGE(!src_has(send.substr(0, send.find("const import_grow::Range g =")), "import_span()"),
                  "import_in_background caps the growth by import_span: RX_VK_IMPORT_SPAN_MB=0 would refuse it all");
    CHECK_MESSAGE(!src_has(send, "bg_queue.push_back({lo, hi});"),
                  "import_in_background sends the binding's chunks, not the range grown over its neighbours");
    CHECK_MESSAGE(!src_has(send, "import_on_hold("),
                  "import_in_background asks import_on_hold, which notes a hold on the replay thread's import");
    // (the in-place write's submission: noted with the write, before the readbacks')
    const std::string note = src_block(memory, "void note_direct_write(Pool& p, uint64_t off, uint64_t size) {");
    src_in_order(note, {"p.direct_write_value = std::max(p.direct_write_value, mem_rec_value);", "if (size <= (1u << 20))"});
    // (a store through a storage texel buffer writes the pool in place too: texel_buffer_ownership.cpp runs it)
    const std::string texel = src_block(read_repo_file("gpu/vk/vk_texture.cpp"), "VkBufferView texel_buffer_view(");
    CHECK_MESSAGE(src_has(texel, "gpu_buffer(t->gpu, size, storage)"),
                  "texel_buffer_view does not tell gpu_buffer a storage texel buffer is written");
    CHECK_MESSAGE(src_has(memory, "st_bg_grow_refused[import_grow::kWhys]"), "st_bg_grow_refused does not count every Why of import_grow.h");
    const std::string main_ = src_block(memory, "void bg_main() {");
    src_in_order(main_, {"bg_queue.pop_front();", "bg_current = r.first;", "import_pool(r.first, r.second, p)", "bg_inflight.erase(r.first);",
                         "bg_current = UINT64_MAX;", "bg_done_cv.notify_all();"});
    const std::string drain = src_block(memory, "void bg_drain() {");
    src_in_order(drain, {"if (imp != imported.end() && imp->second.hi >= p.hi) {",
                         "over.push_back(o), spans.push_back({q.lo, q.hi, q.gpu_only, q.gpu_written,", (mirrored + ",").c_str(),
                         "q.direct_write_value > mem_completed, q.direct_write_epoch == mirror_epoch, q_heat});", "heat += q_heat;",
                         // (BeanBot's L1 on #3412: whether the new mirror fits is asked before anything is retired, where it would be taken in,
                         // with the heat of what it takes in, and takes_in decides by it)
                         "import_grow::Take take = import_grow::takes_in(p.lo, p.hi, spans, async_grow_on(), may_mirror);", "p.heat = heat;",
                         "if (take == import_grow::Take::kIn && mirrored) {", "fits = mirror_fits(p.hi - p.lo, heat, p.hi - p.lo);",
                         "if (!fits) take = import_grow::takes_in(p.lo, p.hi, spans, async_grow_on(), may_mirror, false);",
                         "if (take == import_grow::Take::kLater) {", "later.emplace_back(lo, std::move(p));",
                         "if (take == import_grow::Take::kDrop) {", "if (mirrored && !fits) st_bg_mirror_refused++;",
                         // (28d2a0633, BeanBot's F1 and L1: the new mirror's whole buffer is allocated before anything is retired; a driver
                         // that refuses it drops the import and holds the range, the pools, mirrors and page table left as they are)
                         "VkBuffer mirror_buf = VK_NULL_HANDLE;",
                         "if (mirrored && !create_device_buffer(p.hi - p.lo, pool_usage(), mirror_buf, mirror_mem)) {",
                         "grow_holds.deny_for(p.lo, p.hi, import_now_ms());", "destroy_import(p);", "const bool at_start = imp != imported.end();",
                         "for (auto o : over)",
                         "p.gpu_only |= o->second.gpu_only, p.gpu_written |= o->second.gpu_written, p.trims = std::max(p.trims, o->second.trims),",
                         "p.trim_epoch = std::max(p.trim_epoch, o->second.trim_epoch), p.last_value = std::max(p.last_value, o->second.last_value),",
                         "p.direct_write_value = std::max(p.direct_write_value, o->second.direct_write_value),",
                         "p.direct_write_epoch = std::max(p.direct_write_epoch, o->second.direct_write_epoch), retire_pool(o);",
                         "if (over.size() > (at_start ? 1u : 0u)) st_bg_grown++;", "Pool& n = imported_add(std::move(p))->second;",
                         "guest_pages_set(n.lo, n.hi, n.address);",
                         "if (mirror_buf && n.direct_write_epoch != mirror_epoch && mirror_make(n, mirror_buf, mirror_mem)) made = true, st_bg_mirrored++;",
                         "else if (mirror_buf) destroy_buffer(mirror_buf, mirror_mem), st_bg_mirror_failed++;",
                         "if ((mirrored || wanted) && n.mstate == Pool::MIRROR_NONE) {", "mirror_wanted.push_back(&n);",
                         "if (made) publish_cap_ranges();", "for (auto& r : later) bg_ready.push_back(std::move(r));"});
    // (mirror_make refuses by mirror_fits alone before it allocates: what the drain asked is what it is refused by; a buffer the
    // caller allocated skips its own refusals)
    const std::string make = src_block(memory, "bool mirror_make(Pool& pool, VkBuffer made, VmaAllocation made_alloc) {");
    const std::string asked = "if (!mirror_fits(n, __atomic_load_n(&p->heat, __ATOMIC_RELAXED), take)) {";
    CHECK_MESSAGE((src_has(make, asked) && !src_has(make.substr(0, make.find(asked)), "mirror_budget()")),
                  "mirror_make does not refuse by mirror_fits before it allocates");
    const std::string fits = src_block(memory, "bool mirror_fits(uint64_t size, uint64_t heat, uint64_t take) {");
    for (const char* rule : {"mirror_bytes + take > mirror_budget()", "size > (1ull << 30)", "tight", "heat < mirror_hot_bytes()", "small_full"})
        CHECK_MESSAGE(src_has(fits, rule), "mirror_fits does not ask ", rule);
    // (the cold review of the L1 fix: a range grown over a mirror is sent only where its mirror would fit, as the drain asks;
    // else the drain dropped it and the next binding sent it again)
    src_in_order(send, {"q.direct_write_value > mem_completed, q.direct_write_epoch == mirror_epoch,",
                        "__atomic_load_n(&q.heat, __ATOMIC_RELAXED)});",
                        "const auto fits = [](uint64_t a, uint64_t b, uint64_t heat) { return mirror_fits(b - a, heat, b - a); };",
                        "import_grow::grow(lo, hi, async_grow_on(), import_grow::kMost, overlapping, held, fits);"});
    // (BeanBot's L2 on #3412: a store through a storage texel buffer notes its part, mirror_make's guard, as note_direct_write)
    const std::string texel_pool = src_block(memory, "BufferRef gpu_buffer(uint64_t gpu, uint64_t size, bool written) {");
    CHECK_MESSAGE(src_has(texel_pool, "if (written) p->direct_write_value = std::max(p->direct_write_value, mem_rec_value), p->direct_write_epoch = mirror_epoch;"),
                  "gpu_buffer does not note a storage texel buffer's write in place in this part");
    // (the drain may make a mirror only at a binding's lookups, in a recording: elsewhere the upload command buffer is not this
    // thread's open one, or there is none)
    CHECK_MESSAGE(src_has(drain, "const bool may_mirror = drain_may_mirror && mirror_on() && mirror_upload;"),
                  "bg_drain makes a mirror outside a binding's lookups in a recording");
    const std::string bind = src_block(memory, "BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t size, bool written, bool may_copy) {");
    src_in_order(bind, {"std::lock_guard lk(pools_mu);", "MayMirror() { drain_may_mirror = true; }", "~MayMirror() { drain_may_mirror = false; }",
                        "} may_mirror;", "import_in_background(guest, size)", "Pool* p = pool_of(guest, size);"});
    CHECK_MESSAGE(src_count(memory, "drain_may_mirror = true") == 1, "drain_may_mirror is set outside gpu_buffer_bind's lookups");
    CHECK_MESSAGE(!src_has(drain, "retire_pool(imp)"), "bg_drain retires the import at the same start apart from the others it takes in");
    // (pool_lookup's merge carries the same flags: the two must stay alike)
    const std::string lookup = src_block(memory, "Pool* pool_lookup(uint64_t guest, uint64_t size) {");
    for (const char* flag : {"p.gpu_only |= o->second.gpu_only", "p.gpu_written |= o->second.gpu_written",
                             "p.trims = std::max(p.trims, o->second.trims)", "p.trim_epoch = std::max(p.trim_epoch, o->second.trim_epoch)",
                             "p.direct_write_value = std::max(p.direct_write_value, o->second.direct_write_value)",
                             "p.direct_write_epoch = std::max(p.direct_write_epoch, o->second.direct_write_epoch)"})
        CHECK_MESSAGE((src_has(lookup, flag) && src_has(drain, flag)), "pool_lookup's merge and bg_drain's take-in do not carry the same flag: ", flag);
    src_in_order(lookup, {"import_grow::waited_for(x, end, range.lo, range.hi, want_lo, want_hi, chunk != 0,", "x == bg_current && async_grow_on()))"});
    // (the mirrors' trim: the pools made from a pool's live parts keep its in-place writes)
    CHECK_MESSAGE(src_has(memory, "m.direct_write_value = direct_write_value;"),
                  "the mirrors' trim does not carry the in-place writes to the pools it makes");
    CHECK_MESSAGE(src_has(memory, "#include \"import_grow.h\""), "vk_memory.cpp does not include import_grow.h");
    CHECK_MESSAGE(src_has(read_repo_file("gpu/vk/switches.def"), "SW(RX_VK_ASYNC_GROW, kill, bool,"), "switches.def has no RX_VK_ASYNC_GROW row");
}
