// The ASTC blocks' kinds read ahead (RX_VK_KINDS_AHEAD, gpu/vk/kinds_ahead.h): a storage is due only once it stayed unwritten
// for kQuietMs, sent at the generation of the look that found it due; and where the renderer keeps what the helper read.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/kinds_ahead.h"
#include "std_all.h"
using namespace mkwvk::kinds_ahead;

namespace {
struct Pages {   // (a page's generation by where its storage starts: what memory_written_since says of it)
    std::map<uint64_t, uint64_t> wrote;
    bool operator()(uint64_t gpu, uint64_t, uint64_t gen) const {
        const auto it = wrote.find(gpu);
        return it != wrote.end() && it->second > gen;
    }
};
}  // namespace

TEST_CASE("a storage is due once quiet for kQuietMs, at the generation it was found quiet; a write starts the wait again") {
    Watch w;
    Pages pages;
    std::vector<Due> due;
    w.made({0x1000, 4096, 4, 4}, 0);
    w.look(0, 5, pages, &due);   // (the first look notes the generation, whatever was written before)
    CHECK(due.empty());
    pages.wrote[0x1000] = 7;     // (the game fills it after the announcement)
    w.look(50, 7, pages, &due);
    CHECK(due.empty());
    w.look(50 + kQuietMs - 1, 9, pages, &due);
    CHECK(due.empty());
    w.look(50 + kQuietMs, 11, pages, &due);
    REQUIRE(due.size() == 1);
    CHECK(due[0].item.gpu == 0x1000);
    CHECK(due[0].item.size == 4096);
    CHECK(due[0].gen == 11);   // (no write before the read the helper makes after it: a later one is newer)
    CHECK(w.watched() == 0);
    due.clear();
    w.look(1000, 12, pages, &due);
    CHECK(due.empty());   // (sent once)
}

TEST_CASE("due but put back (the capture keeps a copy): due again once quiet, given up kStaleMs after it was made") {
    Watch w;
    Pages pages;
    std::vector<Due> due;
    w.made({0x1000, 4096, 4, 4}, 100);
    w.look(100, 1, pages, &due);
    w.look(100 + kQuietMs, 1, pages, &due);
    REQUIRE(due.size() == 1);
    CHECK(due[0].made_ms == 100);
    w.again(due[0]);
    due.clear();
    w.look(200 + kQuietMs, 2, pages, &due);   // (quiet from this look)
    CHECK(due.empty());
    w.look(200 + 2 * kQuietMs, 3, pages, &due);
    REQUIRE(due.size() == 1);
    CHECK(due[0].gen == 3);
    w.again(due[0]);
    due.clear();
    w.look(101 + kStaleMs, 4, pages, &due);
    CHECK(due.empty());
    CHECK(w.watched() == 0);
    w.made({0x2000, 4096, 4, 4}, 0);   // (made again meanwhile: the new announcement stays)
    w.again({{0x2000, 64, 4, 4}, 1, 0});
    w.look(0, 1, pages, &due);
    w.look(kQuietMs, 1, pages, &due);
    REQUIRE(due.size() == 1);
    CHECK(due[0].item.size == 4096);
}

TEST_CASE("the kinds sent back: a content the kinds file knows keeps the file's kinds (review F1)") {
    constexpr uint32_t kOpaque = 1, kGray = 2;
    // (one piece the file knows: its blocks were not read, so any is false and scanned untouched; the file's answer goes back)
    CHECK(answer(true, true, kOpaque, false, kOpaque | kGray) == kOpaque);
    CHECK(answer(true, true, kGray, false, kOpaque | kGray) == kGray);
    CHECK(answer(true, true, 0, false, kOpaque | kGray) == 0);   // (the file knows it is neither)
    // (one piece the file did not know: what its blocks said; none counted, none)
    CHECK(answer(true, false, 0, true, kOpaque) == kOpaque);
    CHECK(answer(true, false, 0, false, kOpaque | kGray) == 0);
    // (several pieces: always read, the blocks' answer whether the file knew it or not)
    CHECK(answer(false, true, kGray, true, kOpaque) == kOpaque);
    CHECK(answer(false, false, 0, true, kGray) == kGray);
}

TEST_CASE("released, made again, never quiet, and the bound") {
    Watch w;
    Pages pages;
    std::vector<Due> due;
    w.made({0x1000, 4096, 4, 4}, 0);
    w.made({0x2000, 4096, 8, 8}, 0);
    w.gone(0x1000);
    w.look(0, 1, pages, &due);
    w.look(kQuietMs, 1, pages, &due);
    REQUIRE(due.size() == 1);
    CHECK(due[0].item.gpu == 0x2000);
    CHECK(due[0].item.bw == 8);
    due.clear();
    w.made({0x3000, 4096, 4, 4}, 0);   // (written every look: never due, let go after kStaleMs)
    for (int64_t t = 0; t <= kStaleMs + 50; t += 50) {
        pages.wrote[0x3000] = (uint64_t)t + 2;
        w.look(t, (uint64_t)t + 2, pages, &due);
    }
    CHECK(due.empty());
    CHECK(w.watched() == 0);
    for (uint64_t i = 0; i < kMost + 10; i++) w.made({0x10000 + i * 0x1000, 64, 4, 4}, 0);
    CHECK(w.watched() == kMost);
    w.made({0x10000, 128, 4, 4}, 0);   // (one watched already, at the same place: made again)
    CHECK(w.watched() == kMost);
}

TEST_CASE("an announcement's token: current until released or made again at the same place") {
    Live live;
    const uint64_t a = live.made(0x1000);
    CHECK(live.current(0x1000, a));
    CHECK(!live.current(0x2000, a));
    const uint64_t b = live.made(0x1000);   // (made again: what was queued for the first is not read)
    CHECK(!live.current(0x1000, a));
    CHECK(live.current(0x1000, b));
    live.gone(0x1000);
    CHECK(!live.current(0x1000, b));
    CHECK(live.size() == 0);
    for (uint64_t i = 0; i < kMost * 4; i++) live.made(0x10000 + i * 0x1000);
    const uint64_t first = live.made(0x10000);   // (one noted already, made again: still noted at the bound)
    CHECK(live.current(0x10000, first));
    CHECK(live.made(0x9000000000) == 0);   // (the bound: a new one declined, nothing noted let go, O(1))
    CHECK(!live.current(0x9000000000, 0));
    CHECK(live.current(0x10000, first));
    CHECK(live.size() == kMost * 4);
}

TEST_CASE("the watch keeps the token of the latest announcement through again()") {
    Watch w;
    Pages pages;
    std::vector<Due> due;
    w.made({0x1000, 4096, 4, 4}, 0, 7);
    w.look(0, 1, pages, &due);
    w.look(kQuietMs, 1, pages, &due);
    REQUIRE(due.size() == 1);
    CHECK(due[0].token == 7);
    w.again(due[0]);
    due.clear();
    w.look(kQuietMs, 2, pages, &due);
    w.look(2 * kQuietMs, 2, pages, &due);
    REQUIRE(due.size() == 1);
    CHECK(due[0].token == 7);
}

TEST_CASE("an announcement's token is let go once nothing more is to be done for it, not one announced again since") {
    Live live;
    const uint64_t first = live.made(0x1000);
    live.done(0x1000, first);
    CHECK(live.size() == 0);
    CHECK(!live.current(0x1000, first));
    const uint64_t old = live.made(0x1000), again = live.made(0x1000);
    live.done(0x1000, old);   // (what was read of the one before)
    CHECK(live.current(0x1000, again));
    // (a session's textures, all alive: the table does not fill)
    Live session;
    bool all = true;
    for (uint64_t i = 1; i <= kMost * 8; i++) {
        const uint64_t t = session.made(i << 12);
        all = all && t != 0;
        session.done(i << 12, t);
    }
    CHECK(all);
    CHECK(session.size() == 0);
}

TEST_CASE("the watch says what it gives up and what it does not take, so their tokens are let go") {
    Watch w;
    REQUIRE(w.made({0x1000, 64, 4, 4}, 0, 7));
    std::vector<Due> due, given_up;
    const auto always = [](uint64_t, uint64_t, uint64_t) { return true; };
    w.look(kStaleMs, 1, always, &due, &given_up);
    CHECK(given_up.empty());
    w.look(kStaleMs + 1, 2, always, &due, &given_up);
    CHECK(due.empty());
    REQUIRE(given_up.size() == 1);
    CHECK(given_up[0].item.gpu == 0x1000);
    CHECK(given_up[0].token == 7);
    CHECK(w.watched() == 0);
    for (uint64_t i = 1; i <= kMost; i++) w.made({i << 12, 64, 4, 4}, 0, i);
    CHECK(!w.made({(kMost + 1) << 12, 64, 4, 4}, 0, 1));
    CHECK(!w.again({{(kMost + 1) << 12, 64, 4, 4}, 0, 0, 1}));
    CHECK(w.made({1 << 12, 64, 4, 4}, 0, 2));   // (one watched already is watched again)
}

TEST_CASE("the renderer: one answer, the device policy's, for the announcements, the helper and the raw hash memo's bound") {
    // (device_policy.h kinds_ahead, off on an integrated GPU unless RX_VK_KINDS_AHEAD is set: its values are device_policy.cpp's)
    const std::string tex = read_repo_file("gpu/vk/vk_texture.cpp");
    CHECK(src_has(tex, "bool kinds_ahead_on() { return dev.policy.kinds_ahead; }"));
    CHECK(!src_has(tex, "getenv(\"RX_VK_KINDS_AHEAD\")"));
    CHECK(!src_has(tex, "auto_hw_handheld"));
    CHECK(src_has(tex, "size_t raw_hash_memo_most() { return kinds_ahead_on() ? 32768 : 4096; }"));
    CHECK(src_has(src_block(tex, "void kinds_ahead_made(const nvn_tex* t) {"), "if (!kinds_ahead_on() ||"));
    CHECK(src_has(src_block(tex, "void texture_ahead_gone(const nvn_tex* t) {"), "kinds_ahead_on()"));
    const std::string frame = src_block(tex, "void kinds_ahead_frame() {");
    CHECK(src_at(frame, "if (!kinds_ahead_on()) return;") < src_at(frame, "cxx_escape::spawn(\"texture kinds\", kinds_ahead_thread)"));
}

TEST_CASE("the renderer: generations and memos on the replay thread, the helper reads bytes only") {
    const std::string tex = read_repo_file("gpu/vk/vk_texture.cpp");
    const std::string helper = src_block(tex, "void kinds_ahead_thread() {");
    for (const char* never : {"memory_generation", "memory_written_since", "kinds_memo[", "raw_hash_memo", "guest_bytes", "gpu_ptr"})
        CHECK_MESSAGE(!src_has(helper, never), "the helper thread touches ", never);
    // (the hash and the kinds of the same bytes: each piece copied before either reads it, by the copy that neither faults nor
    // commits a page the game gave back)
    const size_t copied = src_at(helper, "r.read = host->nvn_gpu_snapshot(it.gpu + at, copy.data(), k);");
    CHECK(copied != std::string::npos);
    CHECK(copied < src_at(helper, "h.add(copy.data(), k);"));
    CHECK(src_has(helper, "astc_opaque::blocks_kinds(copy.data() + (c - at)"));
    // (a content the file knows, its blocks not read: the file's kinds, not none)
    CHECK(src_has(helper, "r.kinds = kinds_ahead::answer(one, r.known, file_kinds, any, kinds);"));
    // (the helper skips what was released or made again since it was queued: its token no longer current)
    CHECK(src_has(helper, "} while (!kinds_live.current(r.due.item.gpu, r.due.token) && ++kinds_ahead_n.released);"));
    // (the kinds' file is written on the helper where there is one, outside its lock)
    CHECK(src_at(helper, "write_file = std::exchange(kinds_file_asked, false);") < src_at(helper, "kinds_file_write();"));
    CHECK(src_has(src_block(tex, "void kinds_file_frame() {"), "if (!kinds_ahead_write_file()) kinds_file_write();"));
    // (the game's threads only note: no walk of the watch or the queue, no shadow lookup under kinds_ahead_mu, review of the
    // Steam Deck farm run)
    const std::string gone = src_block(tex, "void texture_ahead_gone(const nvn_tex* t) {");
    CHECK(src_has(gone, "kinds_live.gone(t->gpu);"));
    CHECK(!src_has(gone, "erase_if"));
    CHECK(!src_has(gone, "kinds_watch"));
    const std::string made = src_block(tex, "void kinds_ahead_made(const nvn_tex* t) {");
    CHECK(src_has(made, "std::clamp(t->d.levels, 1u, 32u)"));
    CHECK(src_has(made, "kinds_ahead_useful.load("));
    CHECK(src_has(made, "kinds_live.made(t->gpu)"));
    CHECK(src_at(made, "if (!token) {") < src_at(made, "kinds_events.push_back("));   // (a declined one is no event: 0 reads as a release)
    CHECK(!src_has(made, "kinds_watch"));
    const std::string frame = src_block(tex, "void kinds_ahead_frame() {");
    CHECK(src_at(frame, "if (!bc_ready()) {") < src_at(frame, "kinds_watch.look("));   // (no BC image: nothing watched)
    // (the watch's walk and the shadow lookups outside kinds_ahead_mu; what is queued checked current under it, so a release
    // between the look and the queue is not read)
    const size_t looked = src_at(frame, "kinds_watch.look("), shadow = src_at(frame, "memory_has_shadow("),
                 queued = src_at(frame, "kinds_to_read.push_back(d);");
    CHECK(queued != std::string::npos);
    CHECK(looked < shadow);
    CHECK(shadow < queued);
    CHECK(src_count(frame.substr(looked, shadow - looked), "kinds_ahead_mu") == 0);
    CHECK(src_has(frame.substr(shadow, queued - shadow), "if (kinds_live.current(d.item.gpu, d.token))"));
    // (what the helper read is kept only where nothing wrote the storage since it was sent)
    const size_t stale = src_at(frame, "if (memory_written_since(it.gpu, it.size, r.due.gen)) {");
    CHECK(stale != std::string::npos);
    CHECK(stale < src_at(frame, "raw_hash_memo["));
    CHECK(stale < src_at(frame, "kinds_memo[key]"));
    CHECK(src_has(frame, "memory_has_shadow"));
    CHECK(src_has(src_block(tex, "void texture_ahead_made(const nvn_tex* t) {"), "kinds_ahead_made(t);"));
    CHECK(src_has(src_block(tex, "void texture_ahead_frame(int64_t draws) {"), "kinds_ahead_frame();"));
}
