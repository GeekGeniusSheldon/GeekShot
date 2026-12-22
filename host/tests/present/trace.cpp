// HOS_PRESENT_TRACE (host/nn_vi.c over nvnQueuePresentTexture): each returned frame's phases, an 8 s stall's row out at
// once, written by a thread of its own and never by the presenting thread (it holds a guest core: a write to a busy disk held
// it 99-372 ms), every row kept through each way out (Windows' window, bridge and windowless stops, the C runtime's exit);
// off or empty, no clock.
#define _CRT_SECURE_NO_WARNINGS
#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include "self_run.h"
#include <stdint.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <condition_variable>
#include <mutex>
typedef long long LONG64;
typedef unsigned long DWORD;
typedef void* HANDLE;
#define WINAPI
#define INFINITE 0xffffffffu
static int64_t InterlockedIncrement64(volatile LONG64* p) { const LONG64 v = *p + 1; *p = v; return v; }
using SRWLOCK = std::mutex;
#define SRWLOCK_INIT {}
static void AcquireSRWLockExclusive(SRWLOCK* lock) { lock->lock(); }
static void ReleaseSRWLockExclusive(SRWLOCK* lock) { lock->unlock(); }
struct CONDITION_VARIABLE { std::condition_variable_any* cv = new std::condition_variable_any; };   // (never destroyed: the writer still waits on it at the exit)
#define CONDITION_VARIABLE_INIT {}
static int SleepConditionVariableSRW(CONDITION_VARIABLE* cv, SRWLOCK* lock, DWORD, unsigned long) { cv->cv->wait(*lock); return 1; }
static void WakeConditionVariable(CONDITION_VARIABLE* cv) { cv->cv->notify_one(); }
static HANDLE CreateThread(void*, size_t, DWORD (*fn)(void*), void* arg, DWORD, DWORD*) {
    std::thread(fn, arg).detach();
    return (HANDLE)1;
}
static int CloseHandle(HANDLE) { return 1; }
#endif
static thread_local bool presenting;           // (run_case's thread inside nvnQueuePresentTexture)
static std::atomic<int> writes_presenting{0};  // (the trace file written or flushed by it meanwhile)
// (the writer held in its write, as by a busy disk, until the presents after it are done; a watchdog lets it go after 3 s)
static std::atomic<bool> writer_hold{false}, writer_held{false}, writer_released{false}, writer_stuck{false};
static void writer_gate() {
    if (presenting) return;
    while (writer_hold) {
        writer_held = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
static volatile int present_interval = 1;
static int64_t next_frame_at, window_start, frames_in_window, shown_at[16];
static volatile LONG64 presents, shown_count;
static volatile uint64_t hos_mkw_pacer;
static uint32_t guest32;
static int scans, steps, sleeps, reads, has_vcore;
static int64_t clock_now, renderer_work, back_work;
typedef struct { int unused; } nvn_tex;
typedef struct { int ntex, crop[4], presents; } nvn_win;
static nvn_win window = {1, {0}, 0};
static nvn_tex texture;
volatile LONG64 hos_present_count;
#define NV(name) static void name(void)
#define P(i) (&window)
#define I(i) 0
static void die(const char*, ...) { exit(91); }
static void held_flush(void) { clock_now += 2000000; }
#define HOS_CHAIN(kind, key) ((void)(key))
static int hos_vcore_away(void) { clock_now += 1000000; return has_vcore; }
static const nvn_tex* win_tex(const nvn_win*, int) { return &texture; }
static void rx_nvn_present(const nvn_tex*, const int*) { clock_now += renderer_work; }
struct detached_window { nvn_win window; };   // (the output preview idle)
int detached_idle_enabled;
uint64_t detached_boot_addr, detached_published_generation, detached_received_queue, detached_received_instance;
uint64_t detached_last_present_window, detached_last_present_generation, detached_last_present_queue, detached_last_present_instance;
uint64_t h2g(const void* ptr) { return (uintptr_t)ptr; }
void rx_nvn_present_trial(const nvn_tex* t, const int crop[4], uint64_t) { rx_nvn_present(t, crop); }
static void hos_vcore_back(void) { clock_now += back_work; }
#define G32(a) guest32
#define G64(a) ((uint64_t)0)
#define GP(a) ((void*)(uintptr_t)(a))
static int64_t hos_now_ns(void) { ++reads; return clock_now; }
static void hos_sleep_ns(int64_t) { ++sleeps; }
static void scan_dt(long long) { ++scans; }
static uint32_t realtime_step(int64_t, int cap) { ++steps; return (uint32_t)cap; }
static int env_on(const char*) { return 0; }
static int env_on_or(const char*, int fallback) { return fallback; }
static int hos_ab_value(const char*, int normal) { return normal; }
static void hos_log(const char*, ...) {}
static uint64_t hos_ticks(void) { return 0; }
#include "cut/trace_pacing_type.inc"
static ViPacing fps_refresh(void) { return {60, 0, 0, 0, 0, 0}; }
static void hos_slow_stretch_present(int, int) {}   // (host/slow_stretch.c)
static void hos_vi_game_pause_notice(void) {}   // (the renderer told the game's pause: no renderer here)
#define fflush(f) (writes_presenting += presenting, writer_gate(), fflush(f))
#define fwrite(p, size, n, f) (writes_presenting += presenting, writer_gate(), fwrite(p, size, n, f))
#include "cut/trace_vi.inc"
#undef fflush
#undef fwrite
#include "cut/trace_present.inc"
#ifdef _WIN32
static HANDLE stop_requested;
static volatile LONG stop_reason = 6;   // (WM_CLOSE already delivered to the stop worker)
static bool os_ending(LONG) { return false; }
static volatile LONG restart_asked;
static int game_restart_via_builder() { abort(); }
static void rx_close_asked() {}
static void hos_input_movie_close() {}
static void hos_pad_speaker_shutdown() {}
static void hos_fs_wait_writes() {}
static void hos_fs_hold_saves() {}
static void hos_sdl_vibration_shutdown() {}
static void hos_ab_end() {}
static void game_shutdown() {}
static void hos_net_finish() {}
static void hos_log_flush() { fflush(stdout); }
static void hos_crash_clean_end() { puts("CLOSE_FINISH"); fflush(stdout); }
#include "cut/trace_close_win.inc"
#include "cut/trace_quit_win.inc"
#include "cut/trace_stop_win.inc"
#endif
static const int64_t times[] = {1000000000LL, 1016666667LL, 1066666667LL, 9066666667LL, 9083333334LL};

static int run_case(const std::string& name) {   // "<on|off> <route>": five presents, then the way out
    const bool on = name.rfind("on", 0) == 0;
    const std::string route = name.substr(name.find(' ') + 1);
    const char* path = getenv("LS_TRACE_FILE");
    if (route == "end-first") {
        const int64_t phases[4] = {};
        hos_vi_present_trace_end();
        present_trace(1, 1000000000LL, phases);
        hos_vi_present_trace_end();
        return 0;
    }
    writer_hold = on;
    for (int i = 0; i < 5; ++i) {
        if (on && i == 3)   // (from the stall's present on: the writer is held, the watchdog runs)
            std::thread([] {
                for (int wait = 0; wait < 300 && !writer_released; ++wait) std::this_thread::sleep_for(std::chrono::milliseconds(10));
                if (!writer_released) writer_stuck = true;
                writer_hold = false;
            }).detach();
        has_vcore = i != 4;
        renderer_work = i == 3 ? 300000000 : 7000000;
        back_work = i == 2 ? 40000000 : 3000000;
        clock_now = times[i] - 3000000 - renderer_work - (has_vcore ? back_work : 0);
        presenting = true;
        nvnQueuePresentTexture();
        presenting = false;
        if (on && i == 3)   // (the stall's row goes to the writer at once, which is held in its write: the next present goes on)
            for (int wait = 0; wait < 300 && !writer_held; ++wait) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (on && i == 4) {   // (then the writer let go: a header and four rows)
            if (!writer_held || writer_stuck) return 7;
            writer_released = true;
            writer_hold = false;
            int lines = 0;
            for (int wait = 0; wait < 500 && lines != 5; ++wait) {
                if (wait) std::this_thread::sleep_for(std::chrono::milliseconds(10));
                FILE* probe = fopen(path, "rb");
                if (!probe) continue;
                int c;
                lines = 0;
                while ((c = fgetc(probe)) != EOF) lines += c == '\n';
                fclose(probe);
            }
            if (lines != 5) return 2;
        }
    }
    if (writes_presenting) return 4;   // (the presenting thread wrote the file)
    if (presents != 5 || shown_count != 5 || scans != 5 || steps != 5 || sleeps != 0 || reads != (on ? 25 : 5) ||
        window.presents != 5 || hos_present_count != 5) return 3;
    printf("STATE %lld %lld %lld %d %d %d\n", (long long)presents, (long long)shown_count, (long long)next_frame_at, scans, steps, sleeps);
    if (route == "end-twice") {
        hos_vi_present_trace_end();
        const int64_t phases[4] = {};
        present_trace(6, times[4] + 1, phases);
        hos_vi_present_trace_end();
    }
#ifdef _WIN32
    if (route == "window") hos_window_closed_exit();
    if (route == "bridge") game_quit();
    if (route == "windowless") {
        stop_requested = CreateEventW(NULL, TRUE, TRUE, NULL);
        if (!stop_requested) return 5;
        stop_worker(nullptr);
        return 6;
    }
#endif
    return 0;   // (the C runtime's exit flushes the last row)
}

static void check_csv(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    std::getline(in, line);
    CHECK(no_cr(line) == "frame,return_ns,interval_ns,present_begin_ns,renderer_begin_ns,renderer_end_ns,vcore_back_ns");
    const long long interval[] = {0, 16666667, 50000000, 8000000000LL, 16666667};
    int i = 0;
    for (; i < 5 && std::getline(in, line); i++) {
        long long f, ret, iv, begin, rb, re, back;
        REQUIRE(std::sscanf(line.c_str(), "%lld,%lld,%lld,%lld,%lld,%lld,%lld", &f, &ret, &iv, &begin, &rb, &re, &back) == 7);
        const long long renderer = i == 3 ? 300000000 : 7000000, vb = i == 4 ? 0 : i == 2 ? 40000000 : 3000000;
        CAPTURE(i);
        CHECK(f == i + 1);
        CHECK(ret == times[i]);
        CHECK(iv == interval[i]);
        CHECK(begin == times[i] - vb - renderer - 3000000);
        CHECK(rb == times[i] - vb - renderer);
        CHECK(re == times[i] - vb);
        CHECK(back == times[i]);
    }
    CHECK(i == 5);
    CHECK(!std::getline(in, line));   // (no row after the end: a present after it is rejected)
}

TEST_CASE("the present trace") {
    TempDir dir;
    ScopedEnv sleep_ms("HOS_FRAME_SLEEP_MS", nullptr);
    std::string state;
    for (const char* mode : {"on", "off", "empty"}) {
        CAPTURE(mode);
        const std::string path = dir / (std::string(mode) + ".csv");
        ScopedEnv file("LS_TRACE_FILE", path.c_str());
        ScopedEnv trace("HOS_PRESENT_TRACE", std::string(mode) == "on" ? path.c_str() : std::string(mode) == "empty" ? "" : nullptr);
        const SelfRun r = run_self(std::string(mode) == "on" ? "on crt" : "off crt");
        REQUIRE(r.status == 0);
        if (state.empty()) state = r.out;
        CHECK(r.out == state);   // (tracing changes no pacing or counter)
        if (std::string(mode) == "on") check_csv(read_file(path));
        else CHECK(!std::filesystem::exists(path));
    }
    std::vector<std::string> routes = {"end-twice", "end-first"};
#ifdef _WIN32
    routes.insert(routes.end(), {"window", "bridge", "windowless"});
#endif
    for (const std::string& route : routes)
        for (const bool on : {true, false}) {
            CAPTURE(route);
            CAPTURE(on);
            const std::string path = dir / (route + (on ? "-on.csv" : "-off.csv"));
            ScopedEnv file("LS_TRACE_FILE", path.c_str());
            ScopedEnv trace("HOS_PRESENT_TRACE", on ? path.c_str() : nullptr);
            const SelfRun r = run_self((on ? "on " : "off ") + route);
            CHECK(r.status == 0);
            if (route == "window" || route == "bridge" || route == "windowless") CHECK(r.out == state + "CLOSE_FINISH\n");
            if (on && route != "end-first") check_csv(read_file(path));
            else CHECK(!std::filesystem::exists(path));
        }
}

LS_SELF_MAIN(run_case)
