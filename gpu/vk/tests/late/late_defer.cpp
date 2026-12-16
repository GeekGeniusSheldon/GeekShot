// The late pages left to their reads (vk_memory.cpp, RX_VK_LATE_DEFER, cut): without mirrors a capture's late page
// outside the texture storage is waited for at its first CPU read, which copies it again; the rules that turn it on
// (readback_early.h), and take_capture's and the reads' wiring.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/readback_early.h"
#include "gpu/vk/setting_text.h"
using mkwvk::SettingText;
using mkwvk::setting_choice;
// (the late_defer setting as the game sets it from RX_VK_LATE_DEFER: unset Auto, an off word Off (1), another value On (2))
struct { int late_defer = 0; } fixture_settings;
static const auto& settings_start() {
    const char* e = getenv("RX_VK_LATE_DEFER");
    fixture_settings.late_defer = !e ? 0 : env_value_off(e) ? 1 : 2;
    return fixture_settings;
}
#include <utility>
#define NEED(ok) do { if (!(ok)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)
constexpr uint64_t kPageShift = 12;
using VkBuffer = uintptr_t;
constexpr uintptr_t VK_NULL_HANDLE = 0;
struct VmaAllocationT {};
using VmaAllocation = VmaAllocationT*;
std::vector<int32_t> unused_stage_index;
namespace {
#include "cut/late_rangewalk.inc"
;
}
#include "cut/late_capture.inc"
;
std::mutex shadow_mu;
std::vector<std::pair<uint64_t, uint64_t>> tex_merged;
void logf(const char*, ...) {}
// (the GPU's progress, its waits, guest memory and the flushes, as the fixture sets and counts them)
uint64_t completed_now = 0;
std::vector<uint64_t> waited;
uint64_t vk_timeline_completed() { return completed_now; }
void vk_timeline_wait(uint64_t v) { waited.push_back(v); if (completed_now < v) completed_now = v; }
uint8_t guest[16 * 4096];
struct Host { uint8_t* guest_base() { return guest; } } the_host;
Host* host = &the_host;
int copies = 0;
bool guarded_copy(void* dst, const void* src, size_t n) { std::memcpy(dst, src, n); copies++; return true; }
std::vector<std::pair<uint64_t, uint64_t>> flushed;   // (offset, size)
void flush_mapped_range(VmaAllocation, uint64_t offset, uint64_t size) { flushed.push_back({offset, size}); }
bool mirrors = false, early = true, render_thread = false;
bool readback_early_on() { return early; }
bool replay_render_thread_on() { return render_thread; }
std::vector<uint64_t> texture_pages;   // (pages a texture's own storage covers: vk_replay.cpp's tex_pages)
bool texture_storage_any(uint64_t gpu, uint64_t size) {
    for (uint64_t p : texture_pages)
        if (p << kPageShift < gpu + size && (p + 1) << kPageShift > gpu) return true;
    return false;
}
#include "cut/late_defer_section.inc"
namespace {
bool mirror_on() { return mirrors; }
}
static int fixture_main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "main")) {   // (late_defer_on as a fresh process sees it)
        mirrors = !std::strcmp(argv[1], "mirrors");
        render_thread = !std::strcmp(argv[1], "render-thread");
        early = std::strcmp(argv[1], "no-early") != 0 && !render_thread;
        if (st_ld_reads || st_ld_read_waits || st_ld_read_wait_ms) return 1;
        std::printf("%d\n", late_defer_on() ? 1 : 0);
        return 0;
    }
    // late_defer_on: no mirrors here, nothing set
    NEED(late_defer_on());
    // late_defer_split: pages 1..6 written, 2, 4 and 5 late (4 in the texture storage) for write-backs 9, 7 and 11
    Capture c;
    c.pages = {1, 2, 3, 4, 5, 6};
    c.late = {1, 3, 4};
    c.late_pv = {9, 7, 11};
    c.late_value = 11;
    std::vector<uint32_t> out;
    std::vector<uint64_t> out_pv;
    NEED(late_defer_split(c, out, out_pv) == 0);   // (no texture storage: none waited for)
    NEED((out == std::vector<uint32_t>{1, 3, 4}) && (out_pv == std::vector<uint64_t>{9, 7, 11}));
    tex_merged = {{4ull << kPageShift, 5ull << kPageShift}};   // (page 4 in the shadow's spans, in no texture's storage)
    NEED(late_defer_split(c, out, out_pv) == 0);   // (a pool shared with textures: left to its reads all the same)
    NEED((out == std::vector<uint32_t>{1, 3, 4}) && st_ld_tex == 0);
    texture_pages = {4};   // (and in a texture's storage: it waits)
    NEED(late_defer_split(c, out, out_pv) == 7);   // (page 4's write-back waited for: page 2's, 7 too, with it)
    NEED((out == std::vector<uint32_t>{1, 4}) && (out_pv == std::vector<uint64_t>{9, 11}) && st_ld_tex == 1);
    tex_merged = {{2ull << kPageShift, 6ull << kPageShift}};   // (pages 2 to 5 in the spans, page 5 in a texture's storage:
    texture_pages = {5};                                       // the newest write-back waited for, none left)
    NEED(late_defer_split(c, out, out_pv) == 11 && out.empty() && out_pv.empty() && st_ld_tex == 2);
    texture_pages = {5};
    tex_merged.clear();   // (in a texture's storage but no span: no shadow copy to make, left to its reads)
    NEED(late_defer_split(c, out, out_pv) == 0 && out.size() == 3 && st_ld_tex == 2);
    texture_pages.clear();
    // late_defer_cpu_read: page 2's copy in capture 5's buffer, slot 1, late for write-back 9
    std::vector<uint8_t> buf(4 * 4096, 0xee);
    VmaAllocationT a;
    std::memset(guest + 2 * 4096, 0x42, 4096);
    late_defer[2] = {5, 1, 9};
    NEED(late_defer_any());
    completed_now = 8;
    late_defer_cpu_read(2, 5, 1, &a, buf.data());
    NEED(waited == std::vector<uint64_t>{9});   // (waited for the write-back it missed)
    NEED(copies == 1 && buf[4096] == 0x42 && buf[2 * 4096 - 1] == 0x42 && buf[0] == 0xee && buf[2 * 4096] == 0xee);
    NEED(flushed.size() == 1 && flushed[0].first == 4096 && flushed[0].second == 4096);
    NEED(!late_defer_any());   // (once)
    NEED(st_ld_reads == 1 && st_ld_read_waits == 1 && st_ld_read_wait_ms >= 0);   // (counted for the log)
    late_defer_cpu_read(2, 5, 1, &a, buf.data());
    NEED(copies == 1 && waited.size() == 1);
    // the write-back done already: no wait, still copied again
    late_defer[3] = {5, 2, 9};
    std::memset(guest + 3 * 4096, 0x33, 4096);
    late_defer_cpu_read(3, 5, 2, &a, buf.data());
    NEED(waited.size() == 1 && copies == 2 && buf[2 * 4096] == 0x33);
    NEED(st_ld_reads == 2 && st_ld_read_waits == 1);
    // another capture's copy of the page (a later generation, or another slot): nothing copied, the stale note gone
    late_defer[3] = {5, 2, 12};
    late_defer_cpu_read(3, 6, 0, &a, buf.data());
    NEED(waited.size() == 1 && copies == 2 && !late_defer_any());
    late_defer[3] = {5, 2, 12};
    late_defer_cpu_read(3, 5, 3, &a, buf.data());
    NEED(waited.size() == 1 && copies == 2 && !late_defer_any());
    NEED(st_ld_reads == 2 && st_ld_read_waits == 1);   // (another capture's copy: not a read of a late one)
    return 0;
}
static int run_case(const char* name) {
    char exe[] = "x";
    std::string n = name;
    char* argv[] = {exe, n.data(), nullptr};
    return fixture_main(n == "-" ? 1 : 2, argv);
}

TEST_CASE("late pages left to their reads: the split by texture storage, one wait and copy at the read") {
    ScopedEnv c_RX_VK_LATE_DEFER("RX_VK_LATE_DEFER", nullptr);
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; };
    const Case cases[] = {
        {"main", {}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (auto& [k, v] : c.env) {
            CAPTURE(k);
            env.push_back(std::make_unique<ScopedEnv>(k, v));
        }
        const SelfRun r = run_self(c.name);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
using readback_early::Why;
static Why pick(const char* env, bool render_thread, bool mirrors_ = false) {
    readback_early::Facts f;
    f.env = env, f.render_thread = render_thread, f.mirrors = mirrors_;
    return readback_early::choose(f);
}
TEST_CASE("readback_early.h: the early reads' and RX_VK_LATE_DEFER's rules") {
    using namespace readback_early;
    CHECK(pick(nullptr, false) == ON_DEFAULT);              // (unset: on where the pools have no mirror, the Deck)
    CHECK(pick(nullptr, false, true) == OFF_MIRRORS);       // (and off where they have one, discrete cards)
    CHECK(pick(nullptr, true) == OFF_RENDER_THREAD);        // (not with the render thread)
    CHECK(pick("1", false, true) == ON_SWITCH);             // (asked for, with mirrors too)
    for (const char* off : {"0", "off", "false", "no", ""}) CHECK(pick(off, false, false) == OFF_SWITCH);
    CHECK(pick("1", false) == ON_SWITCH);                   // (asked for)
    CHECK(pick("1", true) == OFF_RENDER_THREAD);            // (not with the render thread, even asked for)
    for (const char* off : {"0", "off", "false", "no", ""}) CHECK(pick(off, false) == OFF_SWITCH);
    CHECK((on(ON_SWITCH) && on(ON_DEFAULT) && !on(OFF_MIRRORS) && !on(OFF_SWITCH) && !on(OFF_RENDER_THREAD)));
    // RX_VK_LATE_DEFER: follows the early reads or render thread unless given; never with mirrors
    CHECK((defer(nullptr, false, true) && !defer(nullptr, false, false)));
    CHECK((defer(nullptr, false, false, true) && !defer("0", false, false, true)));
    CHECK((defer("1", false, false) && !defer("0", false, true) && !defer("off", false, true)));
    CHECK((!defer(nullptr, true, true) && !defer(nullptr, true, false, true) && !defer("1", true, true)));
    }

TEST_CASE("late_defer_on: by the mirrors, the early reads and RX_VK_LATE_DEFER") {
    ScopedEnv clear("RX_VK_LATE_DEFER", nullptr);
    const struct { const char* name; const char* env; int want; } cases[] = {
        {"on", nullptr, 1}, {"on", "0", 0}, {"on", "1", 1}, {"mirrors", nullptr, 0}, {"mirrors", "1", 0},
        {"no-early", nullptr, 0}, {"no-early", "1", 1}, {"render-thread", nullptr, 1}, {"render-thread", "0", 0}};
    for (const auto& c : cases) {
        CAPTURE(c.name); CAPTURE(c.env);
        ScopedEnv e("RX_VK_LATE_DEFER", c.env);
        const SelfRun r = run_self(c.name);
        CHECK(r.status == 0);
        CHECK(std::atoi(r.out.c_str()) == c.want);
    }
}
LS_SELF_MAIN(run_case)
