// Under FIFO with frame generation (RX_VK_FG_FIFO_CAP=1; off by default) the game's frames come at most at the multiplier's
// share of refresh - refresh^2/3600 a second while frames are made (vk_reflex.cpp fifo_min_interval_us); a set whose game
// frame would be over a refresh late keeps the most frames that bring it within one (vk_framegen.cpp fifo_catch_up,
// fifo_pick). One process a run: the switch is read once.
#include "self_run.h"
#include "std_all.h"
enum VkPresentModeKHR { VK_PRESENT_MODE_IMMEDIATE_KHR = 0, VK_PRESENT_MODE_MAILBOX_KHR = 1, VK_PRESENT_MODE_FIFO_KHR = 2 };
enum class FgMaker { None, BuiltIn, Dlss, Fsr3, DlssPaused };
struct { VkPresentModeKHR swap_mode = VK_PRESENT_MODE_FIFO_KHR; } dev;
struct { int framegen = 3; } opts;
static bool fg_on = true;
static int mhz = 165000;
static FgMaker maker = FgMaker::Dlss;
bool framegen_on() { return fg_on; }
static int runtime_most = 0;   /* (DLSS FG's runtime's most + 1, #1486: 0 no cap) */
int framegen_now() { return runtime_most && opts.framegen > runtime_most ? runtime_most : opts.framegen; }
FgMaker framegen_maker() { return maker; }
int display_refresh_mhz() { return mhz; }
bool env_value_off(const char* v) { return v && v[0] == '0'; }
#include "cut/fg_fifo_min_interval.inc"
#include "cut/fg_fifo_catch_up.inc"
#define EXPECT(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)
static int failures = 0;
static int run_case(const char* mode) {
    if (!std::strcmp(mode, "off")) {   // (RX_VK_FG_FIFO_CAP unset or 0: off by default)
        EXPECT(fifo_min_interval_us() == 0);
        return failures ? 1 : 0;
    }
    /* the cap. 165 Hz: 165 - 165^2/3600 = 157.4375 frames a second out */
    EXPECT(fifo_min_interval_us() == 19056);   /* 3x: 52.5 game frames a second */
    opts.framegen = 2; EXPECT(fifo_min_interval_us() == 12704);   /* 78.7 */
    opts.framegen = 4; EXPECT(fifo_min_interval_us() == 25407);
    mhz = 60000; opts.framegen = 2; EXPECT(fifo_min_interval_us() == 33899);   /* 60 Hz: 59 out */
    mhz = 144000; opts.framegen = 3; EXPECT(fifo_min_interval_us() == 21702);   /* 144 Hz: 138.2 out */
    mhz = 165000;
    /* the multiplier as it runs: 8x saved, DLSS FG's runtime at most 6x (#1486), held as 6x */
    opts.framegen = 8; runtime_most = 6;
    EXPECT(fifo_min_interval_us() == (uint32_t)std::ceil(1e6 * 6 / (165.0 - 165.0 * 165.0 / 3600.0)));
    opts.framegen = 3; runtime_most = 0;
    maker = FgMaker::BuiltIn; EXPECT(fifo_min_interval_us() == 19056);   /* any maker */
    maker = FgMaker::Fsr3; EXPECT(fifo_min_interval_us() == 19056);
    /* none: no frames made lately (DLSS-G paused: menus, movies), not FIFO, Auto or Off, off, the refresh not known */
    maker = FgMaker::DlssPaused; EXPECT(fifo_min_interval_us() == 0);
    maker = FgMaker::None; EXPECT(fifo_min_interval_us() == 0);
    maker = FgMaker::Dlss;
    dev.swap_mode = VK_PRESENT_MODE_MAILBOX_KHR; EXPECT(fifo_min_interval_us() == 0);
    dev.swap_mode = VK_PRESENT_MODE_IMMEDIATE_KHR; EXPECT(fifo_min_interval_us() == 0);
    dev.swap_mode = VK_PRESENT_MODE_FIFO_KHR;
    opts.framegen = 1; EXPECT(fifo_min_interval_us() == 0);
    opts.framegen = 0; EXPECT(fifo_min_interval_us() == 0);
    opts.framegen = 3; fg_on = false; EXPECT(fifo_min_interval_us() == 0);
    fg_on = true; mhz = 0; EXPECT(fifo_min_interval_us() == 0);
    /* the catch-up, ns. A 165 Hz refresh; the set before's last slot at 100 ms, so this set's first slot at 106.06 */
    const int64_t R = 6060606, ms = 1000000;
    int64_t d[8];
    const auto dues = [&](int64_t d0, int64_t step, int made) {
        for (int k = 0; k <= made; k++) d[k] = d0 + k * step;
        return d;
    };
    /* 3x at 60 game frames a second (5.56 ms apart): the game frame's slot 118.18 */
    EXPECT(fifo_catch_up(2, dues(105 * ms, 5555556, 2), 100 * ms, 0, R, 100 * ms, 0) == 0);   /* 2.07 after its time */
    EXPECT(fifo_catch_up(2, dues(101010100, 5555556, 2), 100 * ms, 0, R, 100 * ms, 0) == 0);   /* exactly a refresh: kept */
    EXPECT(fifo_catch_up(2, dues(101010099, 5555556, 2), 100 * ms, 0, R, 100 * ms, 0) == 1);   /* 1 ns more: a made frame out */
    EXPECT(fifo_catch_up(2, dues(80 * ms, 5555556, 2), 100 * ms, 0, R, 100 * ms, 0) == 1);     /* far behind: at most made - 1 */
    /* 2x keeps its one made frame; nothing made: nothing out */
    EXPECT(fifo_catch_up(1, dues(80 * ms, 8333333, 1), 100 * ms, 0, R, 100 * ms, 0) == 0);
    EXPECT(fifo_catch_up(0, dues(80 * ms, 0, 0), 100 * ms, 0, R, 100 * ms, 0) == 0);
    /* which frames are shown: spread over the set, the last the game's */
    const int p63[] = {1, 3, 5}, p65[] = {0, 1, 3, 4, 5}, p32[] = {1, 2}, p64[] = {1, 2, 4, 5};
    for (int k = 0; k < 3; k++) EXPECT(fifo_pick(6, 3, k) == p63[k]);
    for (int k = 0; k < 5; k++) EXPECT(fifo_pick(6, 5, k) == p65[k]);
    for (int k = 0; k < 2; k++) EXPECT(fifo_pick(3, 2, k) == p32[k]);
    for (int k = 0; k < 4; k++) EXPECT(fifo_pick(6, 4, k) == p64[k]);
    for (int k = 0; k < 6; k++) EXPECT(fifo_pick(6, 6, k) == k);
    /* 6x at 43 game frames a second (3.88 ms apart), due on its first slot: all 6 shown leave the game frame 10.9 ms
       late; the 3rd left out, 4.9 */
    EXPECT(fifo_catch_up(5, dues(106060606, 3875969, 5), 100 * ms, 0, R, 100 * ms, 0) == 1);
    /* a refresh behind: 5 shown leave it 10.9 ms late; 4 (the 2nd, 3rd, 5th and 6th), 4.9 */
    EXPECT(fifo_catch_up(5, dues(100 * ms, 3875969, 5), 100 * ms, 0, R, 100 * ms, 0) == 2);
    /* 6x at 27 a second (6.17 ms apart, over a refresh): each frame at its own time, none out */
    EXPECT(fifo_catch_up(5, dues(106060606, 6172840, 5), 100 * ms, 0, R, 100 * ms, 0) == 0);
    /* 6x far behind: at most made - 1 = 4 out, a made frame and the game's stay */
    EXPECT(fifo_catch_up(5, dues(60 * ms, 3875969, 5), 100 * ms, 0, R, 100 * ms, 0) == 4);
    /* taken early, 2 of the set before still to show from 100: its first slot 112.12 */
    EXPECT(fifo_catch_up(2, dues(110 * ms, 5555556, 2), 100 * ms, 2, R, 100 * ms, 0) == 0);
    EXPECT(fifo_catch_up(2, dues(104 * ms, 5555556, 2), 100 * ms, 2, R, 100 * ms, 0) == 1);
    /* a line fallen behind now starts again from now (fifo_slot): late against its own time only by now */
    EXPECT(fifo_catch_up(2, dues(99 * ms, 5555556, 2), 50 * ms, 0, R, 100 * ms, 0) == 0);
    EXPECT(fifo_catch_up(2, dues(90 * ms, 5555556, 2), 50 * ms, 0, R, 100 * ms, 0) == 1);
    /* no slot yet, or the refresh not known */
    EXPECT(fifo_catch_up(2, dues(50 * ms, 5555556, 2), 0, 0, R, 100 * ms, 0) == 0);
    EXPECT(fifo_catch_up(2, dues(50 * ms, 5555556, 2), 100 * ms, 0, 0, 100 * ms, 0) == 0);
    if (failures) return 1;
    return 0;
}

TEST_CASE("the FIFO cap and catch-up, on; off unset and at 0") {
    {
        ScopedEnv on("RX_VK_FG_FIFO_CAP", "1");
        const SelfRun r = run_self("on");
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
    for (const char* off : {(const char*)nullptr, "0"}) {
        ScopedEnv e("RX_VK_FG_FIFO_CAP", off);
        const SelfRun r = run_self("off");
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
}
LS_SELF_MAIN(run_case)
