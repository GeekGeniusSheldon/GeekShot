"""Under V-Sync On (FIFO), which present the presenter thread waits for until shown (gpu/vk/present_depth.h):

 - the rule, compiled with tests/present_depth_test.cpp and run on a made-up display: the present before where Skip Upscaler
   Wait runs, its own elsewhere, with RX_VK_PRESENT_SHOWN_WAIT=1 and for a trial frame; a swapchain's first present waits
   for none. Below the refresh with the skip, waiting for its own holds the render thread and the game loses frames, the
   present before never does; without the skip neither holds it; faster than the display both hold the game to its rate,
   the queue one present deeper and a refresh later to the screen with the present before, never the swapchain's whole queue;
 - the wiring, read from the source: the rule read at the hand-over (skip_tail_on, the trial frame, the switch) and handed
   to the presenter, which waits for wait_target's present after its present, the one before it on the same swapchain
   (none on a new one), acknowledges a trial frame only for its own present, and gives the frame trace and the perf summary
   the waited present's time from its own present; the switch's row.

python -I -B tests/test_present_depth.py [--cxx g++]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
failures = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures.append(what)


def between(text, start, end):
    i = text.index(start)
    return text[i:text.index(end, i)]


def wiring():
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    try:
        rule = between(replay, "int present_wait_back(bool trial) {", "\nvoid presenter_loop() {")
        loop = between(replay, "void presenter_loop() {", "\nbool present_thread_on() {")
    except ValueError:
        check(False, "the rule (present_wait_back) and the presenter's wait are in vk_replay.cpp")
        return
    check("present_depth::wait_back(sw, skip_tail_on(), trial)" in rule and
          'getenv("RX_VK_PRESENT_SHOWN_WAIT")' in rule,
          "the rule reads Skip Upscaler Wait as it runs (skip_tail_on), the trial frame and RX_VK_PRESENT_SHOWN_WAIT")
    check("presenter.wait_back = present_wait_back(trial.generation != 0);" in replay and
          "present_wait_back(" not in loop and "skip_tail_on()" not in loop,
          "read at the hand-over and handed to the presenter, which reads no setting itself")
    check("const int wait_back = presenter.wait_back;" in loop and
          "present_depth::wait_target(id, wait_back, prev_id)" in loop and
          "wait_for_present(dev.device, sc, target, " in loop and "&& target)" in loop,
          "the presenter waits for wait_target's present, none where there is none before it")
    check(loop.index("vkQueuePresentKHR(") < loop.index("present_depth::wait_target(") and
          "if (made) prev_id = id, prev_at = ts;" in loop and "next_id = 0, prev_id = 0;" in loop,
          "after its present; the present before is this swapchain's, forgotten with a new swapchain")
    check("target == id) acknowledge_output_trial_frame(trial);" in loop and
          "generation != ids_generation" in loop and "ids_generation = generation, next_id = 0, prev_id = 0;" in loop,
          "a trial frame is acknowledged only by its own present's wait; the ids start again with a swapchain made again "
          "(its generation), even on the same handle")
    check("shown_ms = std::chrono::duration<double, std::milli>(tw - target_at).count();" in loop and
          "(target == id || waited_ms > kShownBlockedMs)" in loop and
          "const auto target_at = target == id ? ts : prev_at;" in loop and "shown_wait_us.store(wait_us);" in loop and
          "shown_sum_us.fetch_add(wait_us)" in loop,
          "the frame trace and the perf summary get the waited present's time from its own present, the one before's only "
          "from a wait that blocked (one shown already gives no sample)")
    defs = (ROOT / "gpu/vk/switches.def").read_text(encoding="utf-8")
    check("SW(RX_VK_PRESENT_SHOWN_WAIT, kill, bool," in defs, "the switch has its row")


def unit(cxx, tmp):
    src = ROOT / "tests" / "present_depth_test.cpp"
    exe = Path(tmp, "present_depth_test")
    r = subprocess.run([cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-I", str(ROOT / "gpu" / "vk"), str(src), "-o",
                        str(exe)], capture_output=True, text=True)
    if r.returncode:
        print(r.stdout + r.stderr)
        check(False, "tests/present_depth_test.cpp builds (gpu/vk/present_depth.h)")
        return
    out = subprocess.run([str(exe)], capture_output=True, text=True)
    print(out.stdout.strip())
    check(out.returncode == 0, "tests/present_depth_test.cpp" + (": " + out.stderr.strip() if out.stderr else ""))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        unit(a.cxx, tmp)
    wiring()
    print("%d failed" % len(failures) if failures else "all passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
