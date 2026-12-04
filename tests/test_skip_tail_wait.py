"""Skip Upscaler Wait's frame limiter rule (no game/GPU required): the game's wait for the frame before ends once the GPU has
done that frame up to its gameplay upscale, and only where that part is known to hold the frame's effects; every other case
waits as before (-1). skip_tail_on, skip_tail_before_dispatch (the part's end before the upscale, its note) and skip_tail_wait
are cut from gpu/vk/vk_replay.cpp and compiled with stand-ins for the replay's state; one process a device case, as the
renderer decides once whether the device can.

Each case checks one rule: the row off, no VRAM mirrors, uniform updates not written at each part's end and a part ending only
before a plain draw (Intel) never wait for the part, nor end one; on, the part is ended only before the upscale's own program;
the wait is for the fence's own frame's part, never a frame before's or after's (two frames ahead flickered); a frame with no
part (presented, or a later one recorded) waits as before; a poll is answered 0 until the part is done, a wait out of time
waits as before; guest memory read in place after the part, or a submission stopped while memory was read in place since the
frame before's part, waits as before; with the render thread, the frame's jobs handed over first; a waiting limiter hears a
part noted on another thread; the newest 64 parts are kept.

python -I -B tests/test_skip_tail_wait.py [--cxx g++]
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block, between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
typedef int VkCommandBuffer;
static bool env1(const char* n) { const char* e = getenv(n); return e && *e == '1'; }
static std::atomic<int> logged{0};
static void logf(const char* f, ...) { va_list a; va_start(a, f); printf("log: "); vprintf(f, a); printf("\n"); va_end(a); logged++; }
// (the device: VRAM mirrors, each part's uniform updates at its end, a part's end before a plain draw only; the row)
static bool memory_mirrors_on() { return env1("MIRRORS"); }
static struct { struct { bool split_ub_flush, split_before_draw; } policy; } dev = {{env1("UB"), env1("DRAWS_ONLY")}};
std::atomic<int> skip_tail_want{0};   // (the row, as the menu publishes it)
/* BEFORE_DRAW */
// (the replay's state the rule reads)
struct Prog { uint64_t serial = 0; struct { uint64_t data = 0; } sd[1]; };
struct NvnState { bool has_prog = false; Prog prog; };
struct Rec { uint64_t part = 0; };
static Rec rec_one, *rec_cur = &rec_one;
static int rec_parts = 0;
static const int kMaxParts = 256;
static uint64_t rec_cur_value = 0;
static bool dump_on() { return false; }
static int splits = 0;
void split_part(VkCommandBuffer&) { splits++, rec_parts++, rec_cur->part++; }
std::atomic<uint64_t> skip_tail_serial{0}, skip_tail_code{0}, skip_tail_presented{0};
std::mutex rec_map_mu;
std::condition_variable rec_map_cv;
static std::map<uint64_t, uint64_t> value_rec;   // (value -> its first part)
static uint64_t in_place = 0;                    // (the newest part that read guest memory in place)
static uint64_t memory_in_place_part() { return in_place; }
static std::atomic<int> blocked_n{0};
// (the render thread's queue: the jobs handed over with their values, and the newest done)
enum { FR_WAIT = 1 };
static bool async = false;
static bool async_on() { return async; }
static std::mutex q_mu;
static std::condition_variable q_idle, q_cv;
static std::deque<std::pair<uint64_t, uint64_t>> handed_values;
static uint64_t q_done = 0, gate_upto = 0;
static struct { int64_t fences = 0; } gate_st;
static bool gate_on() { return false; }
static void gate_need_value(uint64_t) {}
static void rt_ready_note() {}   // (RX_VK_RT_HOME's wake stamp and its rescue in the wait: test_rt_pin's)
template <class Cv, class P>
static bool rt_held_wait_until(std::unique_lock<std::mutex>& lk, Cv& cv, std::chrono::steady_clock::time_point end, P done) {
    return cv.wait_until(lk, end, done);
}
static uint64_t queue_flush_for(int, uint64_t) { return 0; }
// (the GPU: parts done up to gpu_done; vk_part_or_next_wait's answer for the part, as the timeline would give it)
static std::atomic<uint64_t> gpu_done{0};
static int vk_part_or_next_wait(uint64_t part, uint64_t timeout_ns) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeout_ns);
    while (gpu_done.load() < part) {
        if (!timeout_ns || std::chrono::steady_clock::now() >= end) return 0;
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    return 1;
}
bool skip_tail_on();
/* NOTE */
/* ON */
/* WAIT */
static int fails = 0;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL: %s (line %d)\n", what, __LINE__); fails++; } else printf("ok: %s\n", what); } while (0)
static NvnState upscale_state(uint64_t serial, uint64_t code) { NvnState s; s.has_prog = true; s.prog.serial = serial; s.prog.sd[0].data = code; return s; }
static void reset() {
    { std::lock_guard lk(skip_tail_mu); skip_tail_parts.clear(); }
    value_rec.clear(), in_place = 0, blocked_n = 0, async = false, handed_values.clear(), q_done = 0;
    skip_tail_presented = 0, gpu_done = 0, rec_one.part = 1, rec_parts = 0, splits = 0;
}
// (frame `value` recorded up to its upscale: the upscale's dispatch in part `part`, which ends right before it)
static void frame_to_upscale(uint64_t value, uint64_t part) {
    VkCommandBuffer cmd = 0;
    rec_cur_value = value, rec_one.part = part;
    skip_tail_before_dispatch(cmd, upscale_state(7, 9));
}
static const uint64_t kLong = 2000000000ull, kShort = 3000000ull;   // (2 s; 3 ms)
int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    VkCommandBuffer cmd = 0;
    skip_tail_note_upscale(7, 9);   // (the gameplay upscale's program: serial 7, code 9)
    if (mode != "on") {   // (the row off, or a device that cannot: the old wait, and no part ended before the upscale)
        skip_tail_want = mode == "row-off" ? 0 : 1;
        reset();
        frame_to_upscale(5, 10);
        CHECK(splits == 0, "no part ended before the upscale");
        gpu_done = 100;
        CHECK(skip_tail_wait(5, 0) == -1 && skip_tail_wait(5, kShort) == -1, "the frame limiter waits as before");
        return fails ? 1 : 0;
    }
    skip_tail_want = 1;
    // the part ends right before the upscale's own program, and nowhere else
    reset();
    rec_cur_value = 5, rec_one.part = 10;
    skip_tail_before_dispatch(cmd, upscale_state(8, 9));
    skip_tail_before_dispatch(cmd, upscale_state(7, 3));
    NvnState none;
    skip_tail_before_dispatch(cmd, none);
    CHECK(splits == 0, "another program's dispatch ends no part");
    skip_tail_before_dispatch(cmd, upscale_state(7, 9));
    CHECK(splits == 1 && rec_one.part == 11, "the upscale's dispatch begins a part of its own");
    // the part done: the frame is done up to its upscale
    CHECK(skip_tail_wait(5, 0) == 0, "a poll before the part is done: not yet (0)");
    CHECK(skip_tail_wait(5, kShort) == -1, "a wait out of time: as before (-1)");
    gpu_done = 10;
    CHECK(skip_tail_wait(5, 0) == 1 && skip_tail_wait(5, kLong) == 1, "the part before the upscale done: the frame waited for (1)");
    // the fence's own frame's part only: the frame before's or after's part is not this frame's
    reset();
    frame_to_upscale(4, 8);
    frame_to_upscale(6, 12);
    gpu_done = 100;
    CHECK(skip_tail_wait(5, 0) == 0, "no part of frame 5 noted: a poll is not answered by frame 4's nor frame 6's part");
    value_rec[6] = 12;
    CHECK(skip_tail_wait(5, 0) == -1, "frame 6 recorded with no part of frame 5: as before (-1)");
    // a frame with no upscale (a menu, a movie): its present replayed with no part noted
    reset();
    frame_to_upscale(4, 8);
    skip_tail_presented = 5;
    CHECK(skip_tail_wait(5, kLong) == -1, "frame 5 presented with no upscale: as before (-1)");
    // nothing noted, nothing presented, out of time: as before, not a timeout to the game
    reset();
    CHECK(skip_tail_wait(5, kShort) == -1, "no part and no present before the time is out: as before (-1)");
    // guest memory read in place after the part: the tail reads guest memory itself
    reset();
    frame_to_upscale(5, 10);
    gpu_done = 100;
    in_place = 12;
    CHECK(skip_tail_wait(5, kLong) == -1, "guest memory read in place after the part: as before (-1)");
    in_place = 10;
    CHECK(skip_tail_wait(5, kLong) == 1, "read in place no later than the part: the frame waited for (1)");
    // a submission stopped at an event wait (the rest of its recording not made): as before where a part since the frame before's
    // read guest memory in place
    reset();
    frame_to_upscale(4, 8);
    frame_to_upscale(5, 10);
    gpu_done = 100;
    blocked_n = 1, in_place = 9;
    CHECK(skip_tail_wait(5, kLong) == -1, "stopped, memory read in place since the frame before's part: as before (-1)");
    in_place = 7;
    CHECK(skip_tail_wait(5, kLong) == 1, "stopped, no memory read in place since the frame before's part: the frame waited for (1)");
    blocked_n = 0, in_place = 9;
    CHECK(skip_tail_wait(5, kLong) == 1, "not stopped, read in place before the part: the frame waited for (1)");
    // the render thread: the frame's jobs handed over and run first
    reset();
    frame_to_upscale(5, 10);
    gpu_done = 100;
    async = true, handed_values = {{4, 99}, {5, 100}, {6, 101}};
    q_done = 99;
    CHECK(skip_tail_wait(5, 0) == 0, "frame 5's last job not run: a poll is not yet (0)");
    CHECK(skip_tail_wait(5, kShort) == -1, "frame 5's last job not run in time: as before (-1)");
    q_done = 100;
    CHECK(skip_tail_wait(5, kLong) == 1, "frame 5's jobs run: the frame waited for (1)");
    // a limiter waiting hears a part noted on another thread
    reset();
    gpu_done = 100;
    {
        const auto t0 = std::chrono::steady_clock::now();
        std::thread note([] { std::this_thread::sleep_for(std::chrono::milliseconds(20)); frame_to_upscale(5, 10); });
        const int r = skip_tail_wait(5, kLong);
        note.join();
        const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        CHECK(r == 1 && ms < 500, "a part noted while the limiter waits: heard, the frame waited for (1)");
    }
    // the newest 64 parts kept
    reset();
    for (uint64_t v = 1; v <= 70; v++) frame_to_upscale(v, 2 * v + 10);
    gpu_done = 1000;
    {
        std::lock_guard lk(skip_tail_mu);
        CHECK(skip_tail_parts.size() == 64 && skip_tail_parts.front().first == 7, "the newest 64 parts kept");
    }
    CHECK(skip_tail_wait(70, 0) == 1, "the newest frame's part found");
    printf("%s\n", fails ? "FAILED" : "all cases hold");
    return fails ? 1 : 0;
}
"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    note = between(replay, "std::mutex skip_tail_mu;", "void split_part(VkCommandBuffer& cmd) {")
    src = (FIXTURE.replace("/* BEFORE_DRAW */", block(replay, "bool part_ends_before_draw() {"))
           .replace("/* NOTE */", note)
           .replace("/* ON */", block(replay, "bool skip_tail_on() {") + "\n" + block(replay, "void skip_tail_note_upscale(uint64_t serial, uint64_t code) {"))
           .replace("/* WAIT */", block(replay, "int skip_tail_wait(uint64_t f, uint64_t timeout_ns) {")))
    base = {k: v for k, v in os.environ.items() if k not in ("MIRRORS", "UB", "DRAWS_ONLY")}
    runs = (("on", dict(base, MIRRORS="1", UB="1", DRAWS_ONLY="0")),
            ("row-off", dict(base, MIRRORS="1", UB="1", DRAWS_ONLY="0")),
            ("no-mirrors", dict(base, MIRRORS="0", UB="1", DRAWS_ONLY="0")),
            ("no-ub", dict(base, MIRRORS="1", UB="0", DRAWS_ONLY="0")),
            ("intel", dict(base, MIRRORS="1", UB="1", DRAWS_ONLY="1")))
    with tempfile.TemporaryDirectory(prefix="skip-tail-") as tmp:
        tmp = Path(tmp)
        c, exe = tmp / "wait.cpp", tmp / ("wait.exe" if os.name == "nt" else "wait")
        c.write_text(src, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-variable",
                        "-Wno-unused-parameter", "-pthread", str(c), "-o", str(exe)], check=True)
        for mode, env in runs:
            print("--", mode)
            r = subprocess.run([str(exe), mode], capture_output=True, text=True, timeout=120, env=env)
            print(r.stdout, end="")
            if r.returncode:
                raise SystemExit("FAIL: %s\n%s" % (mode, r.stderr))
    print("PASS: the frame limiter waits for the frame up to its upscale only where its part is known, as before elsewhere")


if __name__ == "__main__":
    main()
