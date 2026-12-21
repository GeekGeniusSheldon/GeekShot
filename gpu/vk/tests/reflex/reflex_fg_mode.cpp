// NVIDIA Reflex's sleep mode with frame generation (vk_reflex.cpp): at least On while the renderer's frame generation runs,
// the row's Off included; RX_VK_REFLEX over both; the decision published for the hooks; the hint bit only where frame
// generation holds the row's Off; a mode the driver refuses asked again next frame.
#include "check.h"
#include "std_all.h"

std::atomic<int> reflex_row{0};
static bool fg = false;
static bool framegen_on() { return fg; }
typedef int VkResult;
enum { VK_SUCCESS = 0, VK_ERROR_UNKNOWN = -13, VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV = 1 };
struct VkLatencySleepModeInfoNV { int sType; const void* pNext = nullptr; int lowLatencyMode = 0, lowLatencyBoost = 0; uint32_t minimumIntervalUs = 0; };
static VkResult next_result = VK_SUCCESS;
static int calls = 0, driver_mode = -1;
static VkResult set_mode_stub(int, int, const VkLatencySleepModeInfoNV* m) {
    calls++;
    if (next_result == VK_SUCCESS) driver_mode = m->lowLatencyMode ? (m->lowLatencyBoost ? 2 : 1) : 0;
    return next_result;
}
struct { int device = 1; } dev;
static void logf(const char*, ...) {}
struct Reflex { bool ready = true; int swapchain = 1, mode = -1, refused = -1; uint32_t interval_us = 0;
                VkResult (*set_mode)(int, int, const VkLatencySleepModeInfoNV*) = set_mode_stub; };
static Reflex& rx() { static Reflex r; return r; }
std::atomic<int> mode_now{-1}, mode_taken{-1};
std::atomic<bool> fg_holds{false}, fg_runs{false};
#include "cut/reflex_mode.inc"

TEST_CASE("Reflex's mode: the row, frame generation and RX_VK_REFLEX") {
    CHECK(wanted_mode() == 0);   // (before the first decision)
    for (const char* env : {(const char*)nullptr, "0"}) {
        ScopedEnv e("RX_VK_REFLEX", env);
        for (int row = 0; row <= 2; row++)
            for (int f = 0; f <= 1; f++) {
                CAPTURE(row);
                CAPTURE(f);
                CAPTURE(env != nullptr);
                reflex_row = row, fg = f;
                const int want = env ? 0 : f ? std::max(1, row) : row;
                CHECK(decide_mode() == want);
                reflex_row = 2, fg = false;   // (the settings change after it: the hooks still read the decision)
                CHECK(wanted_mode() == want);
                CHECK(fg_holds.load() == (!env && f && row == 0));
                CHECK(fg_runs.load() == f);   // (also under RX_VK_REFLEX: off_paced reads it)
            }
    }
}

TEST_CASE("a refused mode is asked again at the next frame, and set once the driver takes it") {
    reflex_row = 0, fg = false;
    decide_mode(), apply_mode(0);
    fg = true;
    decide_mode();
    next_result = VK_ERROR_UNKNOWN;
    apply_mode(0);
    CHECK(rx().mode == 0);
    CHECK_FALSE(reflex_fg_holds_on());
    const int before = calls;
    apply_mode(0);
    CHECK(calls == before + 1);
    next_result = VK_SUCCESS;
    apply_mode(0);
    CHECK(rx().mode == 1);
    CHECK(driver_mode == 1);
    CHECK(reflex_fg_holds_on());
    const int after = calls;
    apply_mode(0);
    CHECK(calls == after);   // (a set mode is not asked for again)
}
