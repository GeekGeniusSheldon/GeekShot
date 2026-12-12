// invalidate_quick (vk_replay.cpp, cut): an invalidate with nothing in its range to wait for keeps the game thread's
// virtual core, from lock-free marks (page_marks.h) the write-backs (wb_pages_note) and the GPU-written textures (vw_note)
// set under their locks. The marks, their agreement with the locked tables, their order across threads, the look per switch.
#include "self_run.h"
#include "source_text.h"
#include <regex>
#include "std_all.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/page_marks.h"
#include <random>

using mkwvk::PageMarks;

// ---- vk_memory.cpp: the write-back pages (small: 16 chunks of 64 pages) ----
namespace wbt {
constexpr uint64_t kPageShift = 12, kChunkPages = 64, kPages = 1024;
namespace {
#include "cut/quick_wb.inc"
}   // namespace wbt

// ---- vk_texture.cpp: the list of textures the GPU wrote ----
namespace vwt {
struct Texture {
    uint64_t gpu = 0, guest_size = 0;
    bool vw_listed = false;
};
bool flushable(const Texture&) { return true; }
std::unordered_multimap<uint64_t, Texture*> by_gpu;
#include "cut/quick_vw.inc"
}   // namespace vwt

// ---- vk_replay.cpp: invalidate_quick, with what it asks stood in for ----
namespace qt {
bool pages_there, textures_there, writebacks_there;
uint64_t asked_guest, noted_guest, noted_size;
int asks, notes;
void logf(const char*, ...) {}
bool tex_pages_any(uint64_t, uint64_t) { return pages_there; }
bool texture_gpu_written_ever(uint64_t, uint64_t) { return textures_there; }
bool memory_writeback_ever(uint64_t guest, uint64_t) { asked_guest = guest; asks++; return writebacks_there; }
void memory_note_cpu_read(uint64_t guest, uint64_t size) { noted_guest = guest, noted_size = size, notes++; }
struct Host { uint64_t (*gpu_guest)(uint64_t); };
uint64_t to_guest(uint64_t gpu) { return gpu + 0x1000; }
const Host the_host{to_guest};
const Host* host = &the_host;
#include "cut/quick_decide.inc"
}   // namespace qt

static void marks() {
    PageMarks<256, 64> m;   // (four chunks of one word)
    CHECK((!m.any(0, 255) && !m.any(5, 5) && !m.any(7, 3)));
    m.mark(5, 5);
    CHECK((m.any(5, 5) && m.any(0, 255) && m.any(4, 6) && !m.any(0, 4) && !m.any(6, 255)));
    m.mark(63, 64);   // (a word's last page and the next chunk's first)
    CHECK((m.any(63, 63) && m.any(64, 64) && !m.any(6, 62) && !m.any(65, 255) && m.any(60, 70)));
    m.mark(130, 250);   // (more than a word, in chunk 2 and 3; chunk 1 holds only page 64)
    CHECK((m.any(130, 130) && m.any(250, 250) && m.any(190, 191) && !m.any(129, 129) && !m.any(251, 255) && !m.any(65, 129)));
    m.mark(130, 250);   // (again: no change)
    CHECK((!m.any(65, 129) && !m.any(251, 255)));
    m.mark(255, 100000);   // (past the window: left out)
    CHECK((m.any(255, 255) && m.any(255, 1u << 30) && !m.any(256, 1u << 30) && !m.any(251, 254)));
    PageMarks<256, 64> fresh;
    fresh.mark(300, 400);   // (all past the window)
    CHECK(!fresh.any(0, 1u << 30));
    PageMarks<64, 16> small;   // (chunks of less than a word, as gpu/vk/tests/readback/readback_part.cpp's tables have)
    small.mark(14, 17);
    CHECK((small.any(14, 14) && small.any(15, 15) && small.any(16, 16) && small.any(17, 17) && !small.any(0, 13) &&
          !small.any(18, 63) && small.any(10, 40)));
    small.mark(40, 40);
    CHECK((small.any(33, 47) && !small.any(18, 39) && !small.any(41, 63)));
    }

// Read the tables directly: the production lookups can themselves return early from the marks being checked.
static bool wb_agrees(uint64_t g, uint64_t size) {
    bool ever = false;
    if (size) {
        std::lock_guard lk(wbt::wb_pages_mu);
        wbt::wb_pages.max_in(g >> wbt::kPageShift, (g + size - 1) >> wbt::kPageShift, &ever);
    }
    return wbt::memory_writeback_ever(g, size) == ever;
}

static bool vw_agrees(uint64_t g, uint64_t size) {
    bool listed = false;
    if (size) {
        std::lock_guard lk(vwt::vw_mu);
        for (const auto& [lo, hi] : vwt::vw)
            if (lo < g + size && hi > g) { listed = true; break; }
    }
    return !listed || vwt::texture_gpu_written_ever(g, size);
}

static void agree_wb() {
    constexpr uint64_t P = 1ull << wbt::kPageShift;
    wbt::wb_pages_note(10 * P + 1, 12 * P + 1, 1, 0);
    for (uint64_t p = 10; p <= 12; p++) CHECK(wb_agrees(p * P, 1));
    // Simulate a two-page note whose last covered page was omitted from the marks.
    wbt::wb_pages_note(20 * P, 21 * P, 1, 0);
    {
        std::lock_guard lk(wbt::wb_pages_mu);
        wbt::wb_pages.set(21, 1);
    }
    CHECK((wb_agrees(20 * P, 1) && !wb_agrees(21 * P, 1)));
    wbt::wb_ever.mark(21, 21);
    std::mt19937_64 r(7);
    const uint64_t span = wbt::kPages << wbt::kPageShift;
    for (int round = 0; round < 4000; round++) {
        if (r() % 3 == 0) {   // (a write-back: [lo, hi), some reaching past the table)
            const uint64_t lo = r() % (span + 0x4000), hi = lo + 1 + r() % 0x6000;
            wbt::wb_pages_note(lo, hi, 1 + r() % 50, r() % 2);
        }
        const uint64_t g = r() % (span + 0x4000), size = r() % 3 ? 1 + r() % 0x3000 : 0;
        CHECK(wb_agrees(g, size));
    }
}

static void agree_vw() {
    std::mt19937_64 r(11);
    std::vector<std::unique_ptr<vwt::Texture>> ts;
    const uint64_t top = 1ull << 39;
    vwt::Texture covered;
    covered.gpu = 0x1001, covered.guest_size = 0x2000;
    vwt::vw_note(covered);
    CHECK((vw_agrees(0x1001, 1) && vw_agrees(0x2000, 1) && vw_agrees(0x3000, 1)));
    // Simulate a two-page listed texture with its last page missing from the marks.
    vwt::vw_ever.mark(0x14, 0x14);
    {
        std::lock_guard lk(vwt::vw_mu);
        vwt::vw[0x14000] = 0x16000;
    }
    CHECK((vw_agrees(0x14000, 1) && !vw_agrees(0x15000, 1)));
    {
        std::lock_guard lk(vwt::vw_mu);
        vwt::vw.erase(0x14000);
        vwt::vw.erase(covered.gpu);
    }
    auto addr = [&] { return r() % 4 ? r() % (64ull << 20) : top - (r() % (8ull << 20)); };   // (some at 512 GB's edge)
    for (int round = 0; round < 6000; round++) {
        const unsigned k = (unsigned)(r() % 10);
        if (k < 3) {   // (a texture the GPU wrote, listed)
            auto t = std::make_unique<vwt::Texture>();
            t->gpu = addr() & ~0xffull, t->guest_size = 0x100 + r() % (2ull << 20);
            vwt::by_gpu.emplace(t->gpu, t.get());
            vwt::vw_note(*t);
            ts.push_back(std::move(t));
        } else if (k == 3 && !ts.empty()) {   // (one destroyed: off the list)
            const size_t i = r() % ts.size();
            vwt::vw_forget(*ts[i]);
            auto [a, b] = vwt::by_gpu.equal_range(ts[i]->gpu);
            for (auto it = a; it != b; ++it)
                if (it->second == ts[i].get()) { vwt::by_gpu.erase(it); break; }
            ts.erase(ts.begin() + (long)i);
        } else if (k == 4 && !vwt::vw.empty()) {   // (texels written back: texture_flush_to_guest takes the entry off)
            std::lock_guard lk(vwt::vw_mu);
            vwt::vw.erase(vwt::vw.begin());
        }
        const uint64_t g = addr(), size = r() % 5 ? 1 + r() % 0x20000 : 0;
        // (an empty range: invalidate returns before it asks, and texture_gpu_written_in answers for the point lo)
        CHECK(vw_agrees(g, size));
        CHECK(!vwt::texture_gpu_written_ever(g, 0));
    }
    CHECK((vwt::texture_gpu_written_ever(top - 0x1000, 0x2000) && vwt::texture_gpu_written_ever(top, 0x40) &&
          vwt::texture_gpu_written_ever(0x1000, ~0ull)));   // (past 512 GB, or wrapping: not followed)
}

static void threads() {
    // Two writers note pages, each under the lock what the mark stands for; each note is published after it (as a fence or an
    // event of the game's would be). A reader that acquires the publication must see the mark; so must one that finds the
    // note under the lock. The pages of a round fall in chunks not made yet, shared by both writers (made under make_mu).
    static PageMarks<1u << 20, 1u << 12> m;   // (256 chunks of 4096 pages)
    constexpr int kRounds = 200, kPer = 64;
    std::mutex note_mu;
    std::vector<uint8_t> noted((size_t)2 * kRounds * kPer);
    std::atomic<int> published[2] = {{0}, {0}};
    std::atomic<bool> stop{false};
    auto page = [](int w, int i) { return (uint64_t)(i / kPer) * 4096 + (uint64_t)(i % kPer) * 16 + (uint64_t)w; };
    auto writer = [&](int w) {
        for (int i = 0; i < kRounds * kPer; i++) {
            {
                std::lock_guard lk(note_mu);
                m.mark(page(w, i), page(w, i));
                noted[(size_t)w * kRounds * kPer + (size_t)i] = 1;
            }
            published[w].store(i + 1, std::memory_order_release);
        }
    };
    std::atomic<int> seen{0};   // (the reader's ordered checks; under load it may first run after the writers end)
    auto reader = [&] {
        std::mt19937 r(3);
        while (!stop.load(std::memory_order_acquire)) {
            for (int w = 0; w < 2; w++) {
                const int n = published[w].load(std::memory_order_acquire);
                if (!n) continue;
                const int i = n - 1 - (int)(r() % (unsigned)std::min(n, 300));
                CHECK(m.any(page(w, i), page(w, i)));   // (ordered after its note: marked)
                seen.fetch_add(1, std::memory_order_relaxed);
            }
            const int w = (int)(r() % 2), i = (int)(r() % (unsigned)(kRounds * kPer));
            bool is_noted;
            {
                std::lock_guard lk(note_mu);
                is_noted = noted[(size_t)w * kRounds * kPer + (size_t)i] != 0;
            }
            if (is_noted) CHECK(m.any(page(w, i), page(w, i)));   // (the note seen under its lock: the mark too)
        }
    };
    std::thread rd(reader), a(writer, 0), b(writer, 1);
    a.join(), b.join();
    while (!seen.load(std::memory_order_relaxed)) std::this_thread::yield();   // (at least one ordered check made)
    stop.store(true, std::memory_order_release);
    rd.join();
    for (int w = 0; w < 2; w++)
        for (int i = 0; i < kRounds * kPer; i++) CHECK(m.any(page(w, i), page(w, i)));
    CHECK((!m.any(page(0, 0) + 2, page(0, 0) + 15) && !m.any(kRounds * 4096ull, (1u << 20) - 1)));   // (and nothing else)
    CHECK(seen.load() > 0);
}

#define NEED(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
static int quick(const char* mode) {
    // (default: on; the others are run with a switch set, which turns it off for every call)
    const bool on = !std::strcmp(mode, "quick");
    auto ask = [](uint64_t gpu, uint64_t size, bool pages, bool textures, bool writebacks) {
        qt::pages_there = pages, qt::textures_there = textures, qt::writebacks_there = writebacks;
        qt::notes = qt::asks = 0, qt::noted_guest = qt::noted_size = 0;
        return qt::invalidate_quick(gpu, size);
    };
    const uint64_t g = 0x2345000, s = 64;
    NEED(ask(g, s, false, false, false) == (on ? 1 : 0));
    NEED(qt::notes == (on ? 1 : 0));
    if (on) NEED(qt::noted_guest == g + 0x1000 && qt::noted_size == s && qt::asked_guest == g + 0x1000);
    // (anything that may be there: the slow way, nothing noted here, invalidate notes it)
    NEED(ask(g, s, true, false, false) == 0 && qt::notes == 0);
    NEED(ask(g, s, false, true, false) == 0 && qt::notes == 0);
    NEED(ask(g, s, false, false, true) == 0 && qt::notes == 0);
    // (past 512 GB, or reaching past it: not followed)
    NEED(ask(1ull << 39, s, false, false, false) == 0 && qt::notes == 0);
    NEED(ask((1ull << 39) - 32, s, false, false, false) == 0 && qt::notes == 0);
    NEED(ask(16, ~0ull, false, false, false) == 0 && qt::notes == 0);
    // (an empty range: nothing to look at, kept)
    NEED(ask(g, 0, true, true, true) == (on ? 1 : 0));
    // (counted by 256 a thread: a thread of its own, its counts from 0, adds three batches of its 1000 calls)
    qt::inv_kept = 0, qt::inv_gave = 0;
    std::thread([&] { for (int i = 0; i < 1000; i++) ask(g, s, false, false, i % 4 == 0); }).join();
    NEED(qt::inv_kept.load() + qt::inv_gave.load() == 768);
    NEED(on ? qt::inv_gave.load() == 192 && qt::inv_kept.load() == 576 : qt::inv_kept.load() == 0);
    return 0;
}

TEST_CASE("marks by page, across words and chunks never made, the window's end") { marks(); }
TEST_CASE("memory_writeback_ever agrees with the locked pages, range by range") { agree_wb(); }
TEST_CASE("texture_gpu_written_ever wherever the locked list has a texture, and past 512 GB") { agree_vw(); }
TEST_CASE("a reader ordered after a note sees its mark") { threads(); }

static const char* const switches[] = {"RX_VK_INVALIDATE_QUICK", "RX_VK_LOG_INVALIDATE", "RX_VK_LOG_READBACK"};
TEST_CASE("invalidate_quick keeps the core only with nothing there; its switches turn it off") {
    ScopedEnv a(switches[0], nullptr), b(switches[1], nullptr), c(switches[2], nullptr), d("RX_VK_NO_READBACK_WAIT", nullptr),
        e("RX_VK_NO_VMAP_FLUSH", nullptr);
    CHECK(run_self("quick").status == 0);
    const char* values[] = {"0", "1", "0"};
    for (int i = 0; i < 3; i++) {
        CAPTURE(switches[i]);
        ScopedEnv on(switches[i], values[i]);
        CHECK(run_self("quick-off").status == 0);
    }
}

TEST_CASE("the marks are set under the tables' locks, and invalidate waits only behind the look's tests") {
    const std::string memory = read_repo_file("gpu/vk/vk_memory.cpp"), texture = read_repo_file("gpu/vk/vk_texture.cpp"),
                      replay = read_repo_file("gpu/vk/vk_replay.cpp");
    auto uses = [](const std::string& text, const char* re) {
        std::vector<std::string> out;
        const std::regex r(re);
        for (std::sregex_iterator m(text.begin(), text.end(), r), end; m != end; ++m) out.push_back(m->str());
        return out;
    };
    const std::string note = src_block(memory, "void wb_pages_note(");
    CHECK(src_at(note, "std::lock_guard lk(wb_pages_mu);") < src_at(note, "wb_ever.mark("));
    CHECK(src_at(note, "wb_ever.mark(") < src_at(note, "wb_pages.set("));
    CHECK(src_count(memory, "wb_pages.set(") == 1);
    CHECK(uses(memory, R"(\bwb_ever\.\w+)") == std::vector<std::string>{"wb_ever.mark", "wb_ever.any"});
    const std::string listing = src_block(texture, "void vw_note(");
    CHECK(src_at(listing, "std::lock_guard lk(vw_mu);") < src_at(listing, "vw_ever.mark("));
    CHECK(src_at(listing, "vw_ever.mark(") < src_at(listing, "vw[t.gpu]"));
    CHECK(src_count(texture, "vw[t.gpu]") == 2);
    CHECK(src_has(src_block(texture, "void vw_forget(const Texture& t) {"), "vw[t.gpu]"));
    CHECK(uses(texture, R"(\bvw_ever\.\w+)") == std::vector<std::string>{"vw_ever.mark", "vw_ever.any"});
    const std::string inv = src_block(replay, "void invalidate(uint64_t gpu, uint64_t size) {");
    CHECK(src_has(inv, "(memory_writeback_value(host->gpu_guest(gpu), size, &ever), ever)"));
    const std::string tex = inv.substr(src_at(inv, "if (!texture_gpu_written_in(gpu, size)) {"));
    CHECK(src_at(tex, "if (!replay_behind()) return;") < src_at(tex, "if (!tex_pages_any(gpu, size)) return;"));
    CHECK(src_at(tex, "if (!tex_pages_any(gpu, size)) return;") < src_at(tex, "unforced ? sync_settle() : wait_queue_empty();"));
    CHECK(src_count(inv, "memory_note_cpu_read(") == 1);
    const std::string quick = src_block(replay, "int invalidate_quick(");
    std::set<std::string> known(std::begin(switches), std::end(switches));
    for (const char* s : switches) CHECK(src_has(quick, std::string("\"") + s + "\""));
    for (const char* s : {"RX_VK_NO_READBACK_WAIT", "RX_VK_READBACK_NO_CATCHUP", "RX_VK_READBACK_EXACT", "RX_VK_READBACK_PART",
                          "RX_VK_LOG_READBACK_WAITS", "RX_VK_LOG_READBACK_RANGES", "RX_VK_READBACK_OFF_FILE"})
        known.insert(s);   // (switches acting only inside the branches the look keeps it out of)
    for (const std::string& s : uses(inv, R"("RX_VK_[A-Z0-9_]+")")) CHECK_MESSAGE(known.count(s.substr(1, s.size() - 2)), "unknown ", s);
    for (const char* h : {"tex_pages_any(gpu, size)", "texture_gpu_written_ever(gpu, size)", "memory_writeback_ever(host->gpu_guest(gpu), size)",
                          "if (kept) memory_note_cpu_read(host->gpu_guest(gpu), size);"})
        CHECK(src_has(quick, h));
    CHECK(src_has(replay, "t.nvn_invalidate_quick = invalidate_quick;"));
    const std::string wrapper = src_block(read_repo_file("host/rx_backend.c"), "void rx_nvn_invalidate(");
    CHECK(src_at(wrapper, "vk->nvn_invalidate_quick(gpu, size)") < src_at(wrapper, "hos_vcore_away()"));
}

static int run_case(const char* c) { return quick(c); }
LS_SELF_MAIN(run_case)
