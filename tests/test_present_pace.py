"""The present pacer without frame generation (gpu/vk/present_pace.h), and the game's step that follows the same line:

 - the rule, compiled with tests/present_pace_test.cpp and run on made-up frames: the game held to its cap with its
   frames ready over 6 ms of spread goes out within a millisecond of the period, the line comes earlier until the wait is
   about half the spread, a late frame moves the line, a game that cannot hold its cap stops it and one back at the cap's
   rate starts it again, a new cap or none lets it go;
 - the wiring, read from the source: the presenter thread waits for the slot after the copy's fence and before its present,
   with Frame pacing on and RX_VK_PRESENT_PACE (HOS_AB may flip it), not with frame generation or under FIFO at a cap
   the refresh holds; the host steps the game by the frame's place in its display queue (HOS_STEP_SHOWN), not with
   HOS_NO_PACING. Which wait the pacer is handed as the game's (game_wait), with Threaded rendering and without, is
   checked on present_image's real drain-to-hand-over route by tests/test_present_acquire_ahead.py.

python -I -B tests/test_present_pace.py [--cxx g++]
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
    loop = between(replay, "void presenter_loop() {", "\nbool present_thread_on() {")
    check(loop.index("presenter_wait_copy(done)") < loop.index("pace_present(game_at, game_wait, pace_period);") < loop.index("vkQueuePresentKHR("),
          "the presenter waits for the slot after the copy's fence, before its present")
    pace = between(replay, "void pace_present(int64_t game_at, int64_t game_wait, int64_t period) {", "\nvoid presenter_loop() {")
    check("presenter.game_at = present_shown_at;" in replay and "presenter.game_wait = " in replay and
          "present_pace::due(pace.line, now, game_at, game_wait," in pace,
          "the line is the game's clock: each frame's game present, handed over with it")
    check("settings_now().frame_pacing" in pace and 'host->ab_value("RX_VK_PRESENT_PACE", env)' in pace,
          "pacing follows Frame pacing and RX_VK_PRESENT_PACE, live (HOS_AB)")
    check("presenter.pace_period = pace_cap_period();" in replay and "pace_cap_period()" not in pace and
          "pace_cap_period()" not in loop,
          "the period is read at the hand-over, not on the presenter thread (opts.framegen is the applier's)")
    cap = between(replay, "int64_t pace_cap_period() {", "\n}\n")
    check("framegen_on()" in cap and "VK_PRESENT_MODE_FIFO_KHR" in cap and "frame_rate_cap_now()" in cap,
          "no pacing uncapped, with frame generation, or under FIFO at a cap the refresh holds")
    vi = (ROOT / "host/nn_vi.c").read_text(encoding="utf-8")
    presented = between(vi, "void hos_vi_native_presented(", "\n}\n")
    check(presented.index("shown = shown_at[n & 15]") < presented.index("realtime_step(") and
          'const int64_t step_at = !no_pacing && hos_ab_value("HOS_STEP_SHOWN", step_shown) ? shown : now;' in presented and
          'realtime_step(step_at, cap);' in presented,
          "the host steps the game by its display queue's place (HOS_STEP_SHOWN), the call's time with HOS_NO_PACING")
    defs = (ROOT / "gpu/vk/switches.def").read_text(encoding="utf-8")
    check("SW(RX_VK_PRESENT_PACE, kill, bool," in defs and "SW(HOS_STEP_SHOWN, kill, bool," in defs,
          "both switches have their rows")


def unit(cxx, tmp):
    exe = Path(tmp, "present_pace_test")
    subprocess.run([cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "gpu" / "vk"),
                    str(ROOT / "tests" / "present_pace_test.cpp"), "-o", str(exe)], check=True)
    out = subprocess.run([str(exe)], capture_output=True, text=True)
    print(out.stdout.strip())
    check(out.returncode == 0, "tests/present_pace_test.cpp" + (": " + out.stderr.strip() if out.stderr else ""))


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
