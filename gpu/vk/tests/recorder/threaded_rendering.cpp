// The Threaded rendering row (Auto / On / Off): its rule (threaded_rendering.h), Auto's count of cores (vk_progcache.cpp
// usable_cores, cut, on a stand-in GetLogicalProcessorInformation), each reader's half (vk_replay.cpp render_thread_mode,
// vk_recorder.h mode_from_env and its hook) and the menu's threaded_choice with Auto's safety gates, in made-up environments.
#include "child.h"
#include "source_text.h"
#include "gpu/vk/compat/longshot_env.h"

#include "std_all.h"

#include "cut/thr_rule.inc"
using namespace mkwvk::threaded;
namespace threaded = mkwvk::threaded;

// ---- usable_cores on stand-ins: the affinity mask, GetLogicalProcessorInformation, usable_cpus
typedef uintptr_t DWORD_PTR, ULONG_PTR;
typedef uint32_t DWORD;
typedef void* HANDLE;
typedef int BOOL;
enum LOGICAL_PROCESSOR_RELATIONSHIP { RelationProcessorCore = 0, RelationNumaNode = 1, RelationCache = 2, RelationProcessorPackage = 3 };
struct SYSTEM_LOGICAL_PROCESSOR_INFORMATION {
    ULONG_PTR ProcessorMask;
    LOGICAL_PROCESSOR_RELATIONSHIP Relationship;
    uint64_t Reserved[2];
};
static uint64_t fake_mask = 0;
static bool fake_mask_ok = true;
static std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> fake_info;
static int fake_info_fails = 0;   // (1: the size asked for fails; 2: the call with the size fails)
static unsigned fake_cpus = 8;
static HANDLE GetCurrentProcess() { return (HANDLE)(intptr_t)-1; }
static BOOL GetProcessAffinityMask(HANDLE, DWORD_PTR* proc, DWORD_PTR* sys) {
    *proc = (DWORD_PTR)fake_mask, *sys = ~(DWORD_PTR)0;
    return fake_mask_ok;
}
static BOOL GetLogicalProcessorInformation(SYSTEM_LOGICAL_PROCESSOR_INFORMATION* info, DWORD* len) {
    if (fake_info_fails == 1) return 0;
    const DWORD need = (DWORD)(fake_info.size() * sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
    if (!info || *len < need) return *len = need, 0;
    if (fake_info_fails == 2) return 0;
    std::copy(fake_info.begin(), fake_info.end(), info);
    *len = need;
    return 1;
}
static unsigned usable_cpus() { return fake_cpus; }
#include "cut/thr_usable_cores.inc"
static void cpu(std::initializer_list<uint64_t> cores) {   // (one entry a core, with its caches; the package beside)
    fake_info.clear();
    uint64_t all = 0;
    for (uint64_t m : cores) {
        fake_info.push_back({(ULONG_PTR)m, RelationProcessorCore, {0, 0}});
        fake_info.push_back({(ULONG_PTR)m, RelationCache, {0, 0}});
        all |= m;
    }
    for (const auto r : {RelationCache, RelationProcessorPackage, RelationNumaNode}) fake_info.push_back({(ULONG_PTR)all, r, {0, 0}});
}
static bool same(const Choice& c, bool render, bool recorder, Why why) {
    return c.render_thread == render && c.recorder_thread == recorder && c.why == why;
}
static std::string line_of(const Choice& c, unsigned cores, unsigned cpus, const char* unsafe) {
    char b[256];
    describe(b, sizeof b, c, cores, cpus, unsafe);
    return b;
}

// ---- the readers, cut: the row's halves as the menu resolved them
static Choice row;
static bool render_thread_wanted() { return row.render_thread; }
static bool recorder_thread_wanted() { return row.recorder_thread; }
namespace rec {
inline bool (*g_setting_thread)() = nullptr;
#include "cut/thr_mode_from_env.inc"
} // namespace rec
#include "cut/thr_render_thread_mode.inc"
static bool hook() {
    return
#include "cut/thr_hook.inc"
        , true);
}

// ---- the menu's threaded_choice, cut, on stand-ins (the row, the cores, the pools' mirrors)
namespace mkwvk {
struct LsSettings { int threaded_rendering = 0; };
static LsSettings start_settings;
static const LsSettings& settings_start() { return start_settings; }
static unsigned fake_cores = 0;
static bool fake_mirrors = false;
static bool fake_deck = false;
static int mirrors_asked = 0;
static unsigned usable_cpus() { return fake_cores * 2; }
static unsigned usable_cores() { return fake_cores; }
static bool pools_mirrored() { return mirrors_asked++, fake_mirrors; }
static bool deck_render_thread_ok() { return fake_deck; }
static void logf(const char* f, ...) {
    va_list ap;
    va_start(ap, f);
    std::printf("LOG: ");
    std::vprintf(f, ap);
    std::printf("\n");
    va_end(ap);
}
#include "cut/thr_choice.inc"
} // namespace mkwvk

TEST_CASE("the rule: both threads from 4 cores, the recorder thread alone below, On and Off the player's word") {
    CHECK((AUTO == 0 && ON == 1 && OFF == 2));
    CHECK(kAutoCores == 4);
    CHECK(kAutoEnabled);
    for (unsigned cores = 0; cores <= 256; cores++) {
        CAPTURE(cores);
        CHECK(same(auto_picks(cores), cores >= 4, true, cores >= 4 ? Why::AutoBothThreads : Why::AutoFewCores));
    }
    for (const int setting : {-1, (int)AUTO, (int)ON, (int)OFF, 7})
        for (const bool gate : {false, true})
            for (const bool unsafe : {false, true})
                for (unsigned cores = 0; cores <= 16; cores++) {
                    const Choice c = choose(setting, cores, unsafe, gate);
                    CHECK((!c.render_thread || c.recorder_thread));
                    CHECK(auto_picked(c) == (c.why == Why::AutoBothThreads));
                    if (c.why == Why::AutoFewCores) CHECK((!c.render_thread && c.recorder_thread));
                    CHECK(auto_picked(c) == (setting != ON && setting != OFF && c.render_thread));
                    if (setting == ON) CHECK(same(c, true, true, Why::On));
                    if (setting == OFF) CHECK(same(c, false, false, Why::Off));
                    if (setting != ON && setting != OFF) {   // (a value none of the row's: Auto)
                        const Why why = !gate ? Why::AutoGate : unsafe ? Why::AutoUnsafe : cores < 4 ? Why::AutoFewCores : Why::AutoBothThreads;
                        CHECK(same(c, why == Why::AutoBothThreads, why == Why::AutoBothThreads || why == Why::AutoFewCores, why));
                    }
                    // (no buffer-pool mirrors: the recorder thread alone with serial replay where Auto picked the threads)
                    const Choice nm = without_mirrors(c);
                    if (c.why == Why::AutoBothThreads) CHECK(same(nm, false, true, Why::AutoRecorderOnly));
                    else CHECK(same(nm, c.render_thread, c.recorder_thread, c.why));
                }
    CHECK(same(choose(AUTO, 4, false), true, true, Why::AutoBothThreads));   // (as built: the gate on)
    CHECK(same(choose(AUTO, 3, false), false, true, Why::AutoFewCores));
    CHECK(same(without_mirrors(Choice{false, true, Why::AutoRecorderOnly}), false, true, Why::AutoRecorderOnly));
}

TEST_CASE("Auto's count: the physical cores among the usable logical processors") {
    const uint64_t deck[] = {0x3, 0xC, 0x30, 0xC0};   // (4 cores, 8 threads, siblings side by side)
    CHECK(cores_of(deck, 4, 0xFF) == 4);
    CHECK(cores_of(deck, 4, 0x55) == 4);
    CHECK(cores_of(deck, 4, 0x0F) == 2);
    CHECK(cores_of(deck, 4, 0x01) == 1);
    CHECK(cores_of(deck, 4, 0) == 0);
    CHECK(cores_of(deck, 0, 0xFF) == 0);
    CHECK(cores_of(deck, 4, ~0ull) == 4);
    uint64_t linux_smt[8], smt_off[16], hybrid[14], wide[32];
    for (int i = 0; i < 8; i++) linux_smt[i] = 1ull << i | 1ull << (i + 8);   // (siblings i and i + 8)
    for (int i = 0; i < 16; i++) smt_off[i] = 1ull << i;
    for (int i = 0; i < 6; i++) hybrid[i] = 3ull << (2 * i);   // (6 cores with SMT, 8 without)
    for (int i = 0; i < 8; i++) hybrid[6 + i] = 1ull << (12 + i);
    for (int i = 0; i < 32; i++) wide[i] = 3ull << (2 * i);
    const struct { const uint64_t* masks; unsigned n; uint64_t usable; unsigned want; } counts[] = {
        {linux_smt, 8, 0xFFFF, 8}, {linux_smt, 8, 0x000F, 4}, {linux_smt, 8, 0x0F0F, 4}, {linux_smt, 8, 0x0707, 3},
        {smt_off, 16, 0xF, 4}, {smt_off, 16, 0x3F, 6}, {smt_off, 16, 0xFF, 8}, {smt_off, 16, 0xFFFF, 16},
        {hybrid, 14, (1ull << 20) - 1, 14}, {hybrid, 14, 0xFFF, 6}, {wide, 32, ~0ull, 32}, {wide, 32, 1ull << 63, 1}};
    for (const auto& c : counts) CHECK(cores_of(c.masks, c.n, c.usable) == c.want);
    // (usable_cores as vk_progcache.cpp has it)
    cpu({0x3, 0xC, 0x30, 0xC0});
    const struct { uint64_t mask; bool ok; unsigned cpus; int fails; unsigned want; } deck_runs[] = {
        {0xFF, true, 8, 0, 4}, {0x0F, true, 4, 0, 2}, {0x55, true, 4, 0, 4}, {0xFF, false, 8, 0, 4}, {0, true, 8, 0, 4},
        {0xFF, true, 8, 1, 8}, {0xFF, true, 8, 2, 8}};   // (the mask not read or empty: every core; the cores not read: the logical count)
    for (const auto& r : deck_runs) {
        fake_mask = r.mask, fake_mask_ok = r.ok, fake_cpus = r.cpus, fake_info_fails = r.fails;
        CHECK(usable_cores() == r.want);
    }
    fake_info_fails = 0, fake_mask_ok = true;
    fake_info.clear();   // (no core listed, or caches only)
    CHECK(usable_cores() == 8);
    fake_info.push_back({(ULONG_PTR)0xFF, RelationCache, {0, 0}});
    CHECK(usable_cores() == 8);
    cpu({0x3, 0xC}), fake_mask = 0x300, fake_cpus = 2;   // (no listed core in the mask)
    CHECK(usable_cores() == 2);
    cpu({0x1, 0x2, 0x4, 0x8, 0x10, 0x20, 0x40, 0x80}), fake_mask = 0xFF, fake_cpus = 4;   // (never more than the logical count)
    CHECK(usable_cores() == 4);
    cpu({1ull, 1ull << 1, 1ull << 2, 1ull << 3, 1ull << 4, 1ull << 5, 1ull << 6, 1ull << 7, 1ull << 8, 1ull << 9, 1ull << 10, 1ull << 11,
         1ull << 12, 1ull << 13, 1ull << 14, 1ull << 15});   // (a 9950X3D with SMT off, held to N cores)
    for (const unsigned n : {3u, 4u, 5u, 6u, 8u}) {
        fake_mask = (1ull << n) - 1, fake_cpus = n;
        CHECK(usable_cores() == n);
    }
    cpu({3ull << 0, 3ull << 2, 3ull << 4, 3ull << 6, 3ull << 8, 3ull << 10}), fake_mask = 0xFFF, fake_cpus = 12;
    CHECK(usable_cores() == 6);
}

TEST_CASE("the start's line for each answer") {
    const char* nm = "the buffer pools have no mirrors";
    CHECK(line_of(choose(ON, 2, true), 2, 4, nullptr) == "On (the render thread and the recorder thread)");
    CHECK(line_of(choose(OFF, 16, false), 16, 16, nullptr) == "Off");
    CHECK(line_of(choose(AUTO, 4, false, false), 4, 8, nullptr) ==
          "Auto: off (Auto is turned off in this build; 4 cores of 8 logical processors, its rule is the render thread and the recorder thread from 4 cores)");
    CHECK(line_of(choose(AUTO, 8, true), 8, 8, "RX_VK_DUMP") == "Auto: off (not safe on this run: RX_VK_DUMP)");
    CHECK(line_of(Choice{false, false, Why::AutoUnsafe}, 6, 12, nm) == "Auto: off (not safe on this run: the buffer pools have no mirrors)");
    for (const unsigned c : {4u, 5u, 6u, 8u})
        CHECK(line_of(without_mirrors(choose(AUTO, c, false)), c, 2 * c, nm) ==
              "Auto: the recorder thread only (" + std::to_string(c) + " cores of " + std::to_string(2 * c) +
                  " logical processors; the render thread off: the buffer pools have no mirrors)");
    CHECK(line_of(without_mirrors(choose(AUTO, 8, false)), 8, 16, nullptr) ==
          "Auto: the recorder thread only (8 cores of 16 logical processors; the render thread off: ?)");
    CHECK(line_of(choose(AUTO, 2, false), 2, 4, nullptr) == "Auto: the recorder thread only (2 cores of 4 logical processors; the render thread from 4 cores)");
    const std::pair<unsigned, unsigned> on_lines[] = {{4, 8}, {5, 5}, {8, 16}, {6, 12}};
    for (const auto& [c, l] : on_lines)
        CHECK(line_of(choose(AUTO, c, false), c, l, nullptr) ==
              "Auto: on, the render thread and the recorder thread (" + std::to_string(c) + " cores of " + std::to_string(l) + " logical processors)");
    char b[16];   // (a short buffer: cut, never overrun)
    std::memset(b, 'x', sizeof b);
    describe(b, 8, choose(AUTO, 4, false), 4, 8, nullptr);
    CHECK(std::strlen(b) == 7);
    CHECK(b[8] == 'x');
}

constexpr int SPLIT = -2;   // (a row with its halves apart, the render thread alone, so each reader's own half shows)
TEST_CASE("each reader takes its half of the row; RX_VK_ASYNC and RX_VK_RECORDER over them") {
    enum { R_OFF = 0, R_SYNC = 1, R_DEFER = 2, R_THREAD = 3 };
    const struct { int setting; unsigned cores; bool unsafe, mirrored; const char* async; const char* recorder; int render, mode; } cases[] = {
        {AUTO, 2, 0, 1, nullptr, nullptr, 0, R_THREAD}, {AUTO, 3, 0, 1, nullptr, nullptr, 0, R_THREAD},
        {AUTO, 4, 0, 1, nullptr, nullptr, 1, R_THREAD}, {AUTO, 5, 0, 1, nullptr, nullptr, 1, R_THREAD},
        {AUTO, 6, 0, 1, nullptr, nullptr, 1, R_THREAD}, {AUTO, 16, 0, 1, nullptr, nullptr, 1, R_THREAD},
        {AUTO, 3, 0, 0, nullptr, nullptr, 0, R_THREAD}, {AUTO, 4, 0, 0, nullptr, nullptr, 0, R_THREAD},   // (no mirrors: recorder alone)
        {AUTO, 5, 0, 0, nullptr, nullptr, 0, R_THREAD}, {AUTO, 16, 0, 0, nullptr, nullptr, 0, R_THREAD},
        {AUTO, 8, 1, 1, nullptr, nullptr, 0, R_OFF}, {AUTO, 8, 1, 0, nullptr, nullptr, 0, R_OFF}, {AUTO, 4, 1, 1, nullptr, nullptr, 0, R_OFF},
        {ON, 2, 1, 1, nullptr, nullptr, 1, R_THREAD}, {ON, 4, 0, 0, nullptr, nullptr, 1, R_THREAD},
        {OFF, 16, 0, 1, nullptr, nullptr, 0, R_OFF}, {OFF, 8, 0, 0, nullptr, nullptr, 0, R_OFF},
        {AUTO, 4, 0, 1, nullptr, "thread", 1, R_THREAD}, {AUTO, 4, 0, 1, nullptr, "off", 1, R_OFF}, {AUTO, 5, 0, 1, nullptr, "0", 1, R_OFF},
        {AUTO, 3, 0, 1, nullptr, "thread", 0, R_THREAD}, {AUTO, 6, 0, 1, nullptr, "sync", 1, R_SYNC}, {AUTO, 6, 0, 1, nullptr, "defer", 1, R_DEFER},
        {AUTO, 8, 0, 0, nullptr, "off", 0, R_OFF}, {AUTO, 8, 0, 0, nullptr, "sync", 0, R_SYNC},
        {AUTO, 8, 0, 0, "1", nullptr, 1, R_THREAD}, {AUTO, 6, 0, 1, "0", nullptr, 0, R_THREAD}, {AUTO, 2, 0, 1, "1", nullptr, 1, R_THREAD},
        {OFF, 16, 0, 1, "1", "thread", 1, R_THREAD}, {ON, 16, 0, 1, "0", "sync", 0, R_SYNC},
        {SPLIT, 8, 0, 1, nullptr, nullptr, 1, R_OFF}, {SPLIT, 8, 0, 1, nullptr, "thread", 1, R_THREAD}, {SPLIT, 8, 0, 1, "0", nullptr, 0, R_OFF}};
    for (const auto& k : cases) {
        INFO("row ", k.setting, ", ", k.cores, " cores, unsafe ", k.unsafe, ", mirrored ", k.mirrored, ", RX_VK_ASYNC ",
             k.async ? k.async : "-", ", RX_VK_RECORDER ", k.recorder ? k.recorder : "-");
        std::string out;
        CHECK(in_child([&] {
                  ScopedEnv a("RX_VK_ASYNC", k.async), r("RX_VK_RECORDER", k.recorder);
                  row = k.setting == SPLIT ? Choice{true, false, Why::On} : choose(k.setting, k.cores, k.unsafe);
                  if (auto_picked(row) && !k.mirrored) row = without_mirrors(row);
                  hook();
                  bool refused = true;
                  const int render = render_thread_mode() != 0, mode = rec::mode_from_env(&refused);
                  std::printf("render=%d recorder=%d refused=%d\n", render, mode, (int)refused);
                  return render == k.render && mode == k.mode && !refused ? 0 : 1;
              }, &out) == 0);
        INFO(out);
    }
}

TEST_CASE("the menu's threaded_choice: Auto's safety gates and the mirrors, run") {
    const std::string body = src_block(read_repo_file("gpu/vk/settings/settings.cpp"), "static const threaded::Choice& threaded_choice() {");
    CHECK(!src_has(body, "RX_VK_ASYNC"));   // (the row's answer alone: the switches are read over it by their readers)
    CHECK(!src_has(body, "RX_VK_RECORDER"));
    const struct { int setting; unsigned cores; bool mirrors, deck; const char* gate; const char* value; int render, recorder, asked; const char* line; } cases[] = {
        {AUTO, 4, 1, 0, nullptr, nullptr, 1, 1, 1, "Auto: on, the render thread and the recorder thread (4 cores of 8 logical processors)"},
        {AUTO, 5, 1, 0, nullptr, nullptr, 1, 1, 1, "Auto: on, the render thread and the recorder thread (5 cores of 10 logical processors)"},
        {AUTO, 3, 1, 0, nullptr, nullptr, 0, 1, 0, "Auto: the recorder thread only (3 cores of 6 logical processors; "},
        {AUTO, 3, 0, 0, nullptr, nullptr, 0, 1, 0, "Auto: the recorder thread only (3 cores of 6 logical processors; "},
        {AUTO, 4, 0, 0, nullptr, nullptr, 0, 1, 1, "Auto: the recorder thread only (4 cores of 8 logical processors; the render thread off: the buffer pools have no mirrors)"},
        {AUTO, 4, 0, 1, nullptr, nullptr, 1, 1, 1, "Auto: on, the render thread and the recorder thread (4 cores of 8 logical processors)"},
        {AUTO, 8, 0, 0, nullptr, nullptr, 0, 1, 1, "Auto: the recorder thread only (8 cores of 16 logical processors; the render thread off: the buffer pools have no mirrors)"},
        {AUTO, 8, 0, 0, "RX_VK_CAPTURE", "0", 0, 0, 0, "Auto: off (not safe on this run: RX_VK_CAPTURE)"},
        {AUTO, 8, 0, 0, "RX_VK_LOW_SPEC", "1", 0, 0, 0, "Auto: off (not safe on this run: RX_VK_LOW_SPEC)"},
        {AUTO, 8, 0, 0, "RX_VK_DUMP", "1", 0, 0, 0, "Auto: off (not safe on this run: RX_VK_DUMP)"},
        {AUTO, 4, 1, 0, "RX_VK_CAPTURE", "0", 0, 0, 0, "Auto: off (not safe on this run: RX_VK_CAPTURE)"},
        {AUTO, 4, 1, 0, "RX_VK_CAPTURE", "1", 1, 1, 1, "Auto: on, "},
        {AUTO, 4, 1, 0, "RX_VK_LOW_SPEC", "1", 0, 0, 0, "Auto: off (not safe on this run: RX_VK_LOW_SPEC)"},
        {AUTO, 4, 1, 0, "RX_VK_LOW_SPEC", "0", 1, 1, 1, "Auto: on, "},
        {AUTO, 4, 1, 0, "RX_VK_DUMP", "1", 0, 0, 0, "Auto: off (not safe on this run: RX_VK_DUMP)"},
        {AUTO, 4, 1, 0, "RX_VK_BENCH", "1", 0, 0, 0, "Auto: off (not safe on this run: RX_VK_BENCH)"},
        {AUTO, 16, 1, 0, "RX_VK_BENCH", "1", 0, 0, 0, "Auto: off (not safe on this run: RX_VK_BENCH)"},
        {ON, 2, 0, 0, "RX_VK_CAPTURE", "0", 1, 1, 0, "On"},   // (On is the player's word: nothing checked)
        {OFF, 16, 1, 0, nullptr, nullptr, 0, 0, 0, "Off"}};
    for (const auto& k : cases) {
        INFO("row ", k.setting, ", ", k.cores, " cores, mirrors ", k.mirrors, ", deck ", k.deck, ", ", k.gate ? k.gate : "-", "=", k.value ? k.value : "-");
        std::string out;
        CHECK(in_child([&] {
                  for (const char* g : {"RX_VK_CAPTURE", "RX_VK_LOW_SPEC", "RX_VK_DUMP", "RX_VK_BENCH"}) unsetenv(g);
                  if (k.gate) setenv(k.gate, k.value, 1);
                  mkwvk::start_settings.threaded_rendering = k.setting;
                  mkwvk::fake_cores = k.cores, mkwvk::fake_mirrors = k.mirrors, mkwvk::fake_deck = k.deck;
                  const Choice& c = mkwvk::threaded_choice();
                  std::printf("render=%d recorder=%d asked=%d\n", (int)c.render_thread, (int)c.recorder_thread, mkwvk::mirrors_asked);
                  return c.render_thread == (bool)k.render && c.recorder_thread == (bool)k.recorder && mkwvk::mirrors_asked == k.asked ? 0 : 1;
              }, &out) == 0);
        INFO(out);
        CHECK(src_count(out, "LOG: vk: Threaded rendering: ") == 1);
        CHECK(src_has(out, std::string("LOG: vk: Threaded rendering: ") + k.line));
    }
}
