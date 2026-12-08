"""Native returned-frame tracing keeps stalls and drains before a Windows windowless stop.

python -I -B tests/test_present_trace.py [--cxx clang++]
For MSVC use --cxx cl in a configured developer prompt. No game or GPU.
"""
import argparse
import csv
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUN_ALL_ARGS = ["--cxx", "{cxx}"]

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import between, block


PREFIX = r'''
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
typedef long long LONG64;
static int64_t InterlockedIncrement64(volatile LONG64 *p) { return ++*p; }
#ifdef TRACE_HAS_END
#include <mutex>
using SRWLOCK = std::mutex;
#define SRWLOCK_INIT {}
static void AcquireSRWLockExclusive(SRWLOCK *lock) { lock->lock(); }
static void ReleaseSRWLockExclusive(SRWLOCK *lock) { lock->unlock(); }
#endif
#endif
static volatile int present_interval = 1;
#ifndef TRACE_HAS_LOCAL_PACING
static int movie_raised;   /* (no movie here) */
static int menu_mhz;   /* (nor a menu) */
static int title_up;   /* (nor the title screen) */
static int game_loading(void) { return 0; }
#endif
static int64_t next_frame_at, window_start, frames_in_window, shown_at[16];
static volatile LONG64 presents, shown_count;
static volatile uint64_t hos_mkw_pacer;
static uint32_t guest32;
static int scans, steps, sleeps, reads;
static int64_t clock_now;
typedef struct { int unused; } nvn_tex;
typedef struct { int ntex, crop[4], presents; } nvn_win;
static nvn_win window = {1, {0}, 0};
static nvn_tex texture;
volatile LONG64 hos_present_count;
static int has_vcore;
static int64_t renderer_work, back_work;
#define NV(name) static void name(void)
#define P(i) (&window)
#define I(i) 0
static void die(const char *fmt, ...) { (void)fmt; exit(91); }
static void held_flush(void) { clock_now += 2000000; }
#define HOS_CHAIN(kind, key) ((void)(key))   /* (HOS_CHAIN off: host/hos.h) */
static int hos_vcore_away(void) { clock_now += 1000000; return has_vcore; }
static const nvn_tex *win_tex(const nvn_win *o, int i) { (void)o; (void)i; return &texture; }
static void rx_nvn_present(const nvn_tex *t, const int crop[4]) {
    (void)t; (void)crop; clock_now += renderer_work;
}
// The trace fixture uses an ordinary native window with the output preview idle.
struct detached_window { nvn_win window; };
int detached_idle_enabled;
uint64_t detached_boot_addr, detached_published_generation;
uint64_t detached_received_queue, detached_received_instance;
uint64_t detached_last_present_window, detached_last_present_generation;
uint64_t detached_last_present_queue, detached_last_present_instance;
uint64_t h2g(const void *ptr) { return (uintptr_t)ptr; }
void rx_nvn_present_trial(const nvn_tex *t, const int crop[4], uint64_t) { rx_nvn_present(t, crop); }
static void hos_vcore_back(void) { clock_now += back_work; }
#define G32(a) guest32
#define G64(a) ((uint64_t)0)
#define GP(a) ((void *)(uintptr_t)(a))
static int64_t hos_now_ns(void) { ++reads; return clock_now; }
static void hos_sleep_ns(int64_t ns) { (void)ns; ++sleeps; }
static void scan_dt(long long frame) { (void)frame; ++scans; }
static uint32_t realtime_step(int64_t now, int cap) { (void)now; ++steps; return (uint32_t)cap; }
#ifndef TRACE_HAS_LOCAL_PACING
static void fps_refresh(void) {}
static int fps_max(void) { return 60; }   /* (nn_vi.c's Frame rate cap: the console's 60 here) */
#endif
static int env_on(const char *name) { (void)name; return 0; }
static int env_on_or(const char *name, int fallback) { (void)name; return fallback; }
static int hos_ab_value(const char *name, int normal) { (void)name; return normal; }
static void hos_log(const char *fmt, ...) { (void)fmt; }
static uint64_t hos_ticks(void) { return 0; }
'''

WINDOWS_SHUTDOWN = r'''
static HANDLE stop_requested;
static volatile LONG stop_reason = 6;  /* WM_CLOSE already delivered to the stop worker */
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
'''

SUFFIX = r'''
int main(int argc, char **argv) {
    if (argc != 4) return 90;
    const int enabled = !strcmp(argv[1], "enabled");
    const char *route = argv[3];
#ifdef TRACE_HAS_END
    if (!strcmp(route, "end-first")) {
        const int64_t phases[4] = {};
        hos_vi_present_trace_end();
        present_trace(1, 1000000000LL, phases);
        hos_vi_present_trace_end();
        return 0;
    }
#endif
    const int64_t times[] = {1000000000LL, 1016666667LL, 1066666667LL, 9066666667LL, 9083333334LL};
    for (int i = 0; i < 5; ++i) {
        has_vcore = i != 4;
        renderer_work = i == 3 ? 300000000 : 7000000;
        back_work = i == 2 ? 40000000 : 3000000;
        clock_now = times[i] - 3000000 - renderer_work - (has_vcore ? back_work : 0);
        nvnQueuePresentTexture();
        if (enabled && i == 3) {
            FILE *probe = fopen(argv[2], "rb");
            if (!probe) return 1; /* old source is red: no trace */
            int lines = 0, c;
            while ((c = fgetc(probe)) != EOF) if (c == '\n') ++lines;
            fclose(probe);
            if (lines != 5) return 2; /* header + four returned frames flushed after the stall */
        }
    }
    if (presents != 5 || shown_count != 5 || scans != 5 || steps != 5 || sleeps != 0 ||
        reads != (enabled ? 25 : 5) || window.presents != 5 || hos_present_count != 5) return 3;
    printf("STATE %lld %lld %lld %d %d %d\n", (long long)presents, (long long)shown_count,
           (long long)next_frame_at, scans, steps, sleeps);
    if (!enabled) {
        FILE *probe = fopen(argv[2], "rb");
        if (probe) { fclose(probe); return 4; }
    }
#ifdef TRACE_HAS_END
    if (!strcmp(route, "end-twice")) {
        hos_vi_present_trace_end();
        const int64_t phases[4] = {};
        present_trace(6, times[4] + 1, phases);
        hos_vi_present_trace_end();
    }
#endif
#ifdef _WIN32
    if (!strcmp(route, "window")) hos_window_closed_exit();
    if (!strcmp(route, "bridge")) game_quit();
    if (!strcmp(route, "windowless")) {
        stop_requested = CreateEventW(NULL, TRUE, TRUE, NULL);
        if (!stop_requested) return 5;
        stop_worker(nullptr);
        return 6;
    }
#endif
    return 0; /* normal CRT exit flushes the remaining buffered row */
}
'''

def check_csv(path):
    with path.open() as stream:
        rows = list(csv.DictReader(stream))
    times = [1000000000, 1016666667, 1066666667, 9066666667, 9083333334]
    assert list(rows[0]) == ["frame", "return_ns", "interval_ns", "present_begin_ns",
                             "renderer_begin_ns", "renderer_end_ns", "vcore_back_ns"]
    frames = [int(r["frame"]) for r in rows]
    assert frames == [1, 2, 3, 4, 5], f"{path.stem}: expected all five frame rows, got {frames}"
    assert [int(r["return_ns"]) for r in rows] == times
    assert [int(r["interval_ns"]) for r in rows] == [0, 16666667, 50000000, 8000000000, 16666667]
    assert sum(int(r["interval_ns"]) for r in rows) == times[-1] - times[0]
    for i, row in enumerate(rows):
        renderer = 300000000 if i == 3 else 7000000
        back = 0 if i == 4 else 40000000 if i == 2 else 3000000
        assert int(row["present_begin_ns"]) == times[i] - back - renderer - 3000000
        assert int(row["renderer_begin_ns"]) == times[i] - back - renderer
        assert int(row["renderer_end_ns"]) == times[i] - back
        assert int(row["vcore_back_ns"]) == times[i]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT)
    parser.add_argument("--cxx", default="clang++")
    args = parser.parse_args()
    source = (args.source / "host/nn_vi.c").read_text(encoding="utf-8")
    native = (args.source / "host/nvn_native.c").read_text(encoding="utf-8")
    trace = between(source, "int hos_vi_present_trace_enabled(", "void hos_vi_native_presented(")
    has_end = "void hos_vi_present_trace_end(" in trace
    actual = block(source, "void hos_vi_native_presented(")
    pacing = ""
    if "const ViPacing pacing = fps_refresh();" in actual:
        pacing_type = between(source, "typedef struct {\n    int cap, movie, menu_mhz, title, loading;", "/* (the time between")
        pacing = pacing_type + "static ViPacing fps_refresh(void) { return {60, 0, 0, 0, 0}; }"
    if "static int64_t present_period(" in source:   # (the presents' period and slack, beside the cap's code)
        start = source.index("static int64_t present_period(")
        end = source.index("\n", source.index("static int64_t present_slack(", start))
        actual = source[start:end] + "\n" + actual
    present = block(native, "NV(nvnQueuePresentTexture) {")
    windows = ""
    if os.name == "nt":
        close = (args.source / "host/hos_close.c").read_text(encoding="utf-8")
        control = (args.source / "host/control.c").read_text(encoding="utf-8")
        stop = (args.source / "host/windows_stop.c").read_text(encoding="utf-8")
        windows = "\n".join([WINDOWS_SHUTDOWN, block(close, "void hos_close_finish(void) {"),
                             block(close, "void hos_window_closed_exit("),
                             block(control, "static void game_quit("), block(stop, "static DWORD WINAPI stop_worker(")])
    states = []
    with tempfile.TemporaryDirectory(prefix="present-trace-") as tmp:
        folder = Path(tmp)
        cpp, exe = folder / "fixture.cpp", folder / "fixture.exe"
        body = "\n".join(["#define TRACE_HAS_END" if has_end else "",
                          "#define TRACE_HAS_LOCAL_PACING" if pacing else "",
                          PREFIX, pacing, trace, actual, present, windows, SUFFIX])
        cpp.write_text(body, encoding="utf-8")
        if Path(args.cxx).name.lower() in ("cl", "cl.exe", "clang-cl", "clang-cl.exe"):
            command = [args.cxx, "/nologo", "/std:c++17", "/EHsc", "/W4", "/WX", str(cpp),
                       "/Fo" + str(folder / "fixture.obj"), "/Fe" + str(exe)]
        else:
            command = [args.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)]
        subprocess.run(command, cwd=folder, check=True)
        for mode in ("enabled", "disabled", "empty"):
            path = folder / (mode + ".csv")
            env = os.environ.copy()
            env.pop("HOS_PRESENT_TRACE", None)
            env.pop("HOS_FRAME_SLEEP_MS", None)
            if mode == "enabled":
                env["HOS_PRESENT_TRACE"] = str(path)
            elif mode == "empty":
                env["HOS_PRESENT_TRACE"] = ""
            ran = subprocess.run([str(exe), mode, str(path), "crt"], env=env, cwd=folder,
                                 capture_output=True, text=True, check=True, timeout=15)
            states.append(ran.stdout)
            if mode == "enabled":
                check_csv(path)
            else:
                assert not path.exists(), "disabled trace created a file"
        assert states[0] == states[1] == states[2], "tracing changed pacing/counters"
        routes = ["window", "bridge", "windowless"] if os.name == "nt" else []
        if has_end:
            routes += ["end-twice", "end-first"]
        for route in routes:
            for enabled in (True, False):
                mode = "enabled" if enabled else "disabled"
                path = folder / f"{route}-{mode}.csv"
                env.pop("HOS_PRESENT_TRACE", None)
                if enabled:
                    env["HOS_PRESENT_TRACE"] = str(path)
                ran = subprocess.run([str(exe), mode, str(path), route], env=env, cwd=folder,
                                     capture_output=True, text=True, check=True, timeout=15)
                if route in ("window", "bridge", "windowless"):
                    assert ran.stdout == states[0] + "CLOSE_FINISH\n", route
                if enabled and route != "end-first":
                    check_csv(path)
                else:
                    assert not path.exists(), f"{route}-{mode} created a trace"
            print(f"PASS: {route} present-trace shutdown with tracing enabled and disabled", flush=True)
        # A missing renderer-end timestamp loses the renderer/core-wait split.
        anchor = "phases[2] = hos_now_ns();"
        assert body.count(anchor) == 1, "missing renderer-end timestamp anchor"
        cpp.write_text(body.replace(anchor, "phases[2] = (hos_now_ns(), phases[1]);"), encoding="utf-8")
        subprocess.run(command, cwd=folder, check=True)
        env["HOS_PRESENT_TRACE"] = str(folder / "broken.csv")
        subprocess.run([str(exe), "enabled", env["HOS_PRESENT_TRACE"], "crt"], env=env, cwd=folder,
                       check=True, timeout=15)
        try:
            check_csv(folder / "broken.csv")
        except AssertionError:
            pass
        else:
            raise SystemExit("the phase check accepted a missing renderer-end timestamp")
    print("PASS: native present phases distinguish renderer/core waits;8s stall kept; unset/empty add no clocks; bad phase rejected")


if __name__ == "__main__":
    main()
