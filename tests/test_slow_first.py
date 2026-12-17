"""What an earlier run found slow for minutes compiles first, and is play's from the hand-off (gpu/vk/precompile_handoff.h
slow_first_s, slow_first, order's first places, Giants::hand_over; vk_draw.cpp precompile_run; reports/2026-11-15-slow-first.md).

Compute 44511d69 (126,010 SPIR-V words, a giant but not heavy) takes about 15 minutes (889 s in run 25, 965.6 s in run 34). In the
twelve runs read (runs 32 and 34-36, I39's eight) the precompile claimed it in its last minutes, among the largest computes or last of
the slow list, with four giants in flight: deferred at the giant bound, still deferred at the hand-off, and play's dispatch began it
at the load into play, so its dispatches were left out for about the first 15 minutes of play in every start. It runs:
- tests/slow_first_test.cpp against the real header: RX_VK_SLOW_FIRST_S and the pick (compute and mesh fallback programs found slow
  for 240 s or more, none heavy, the longest first, at most the giant limit less one); the order with them first, the rest as
  before; before the game the slow one is the first run and a giant like any other (four in flight at most); at the hand-off with
  the memory short of a room it is handed to play, and the giants and a heavy one then go on beside it, one at a time (not handed,
  it keeps them back until it ends); a try alone still waits for it, and while young it keeps a heavy one back; never handed: a run
  not first, a heavy one's, one gone to its try alone, one begun after the hand-off; sixteen workers over 400 items with the hand-off
  in the middle;
- the source's wiring: the switch read once; precompile_run's pick (not heavy, the precompile's limit less one) and order, its
  first line and setup line; the hand-off's hand_over after the memory gate and its line; behind_worker leaving a run before its
  place is given back, and its try alone naming its run; the gate's counts; the documentation's row.
No GPU or game. python -I -B tests/test_slow_first.py [--cxx clang++] [--arch x86_64]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def block(text, marker, start=0):
    """From marker to the end of the braces it opens"""
    at = text.index(marker, start)
    end = text.index("{", at) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[at:end]


def check_source(fails):
    handoff = (VK / "precompile_handoff.h").read_text(encoding="utf-8")
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    docs = (ROOT / "docs" / "dev" / "reference" / "switches.md").read_text(encoding="utf-8")
    try:
        giants = block(handoff, "class Giants {")
        run = block(draw, "void precompile_run(void (*progress)(size_t done, size_t total)) {")
        behind = block(run, "const auto behind_worker = [pre, total, tag_of, behind_done] {")
        alone = block(behind, "const auto compute_alone = [&](const VkComputePipelineCreateInfo& ci) -> VkPipeline {")
        first = block(draw, "double slow_first_time() {")
        hand = block(run, "[&](double quiet_s) {")
    except ValueError as e:
        fails.append("a function not found (%s)" % e)
        return
    # (the gate: its places and the memory gate count all giants in flight but the handed ones; a try alone all of them)
    for needle in ("bool may_start() { return !held_ && counted() < limit_ && memory_lets(true); }",
                   "unsigned counted() const { return running_ > handed_ ? running_ - handed_ : 0u; }",
                   "!memory_lets_giant_start(m, room_mb_) && !memory_lets_first_giant(m, counted())", "return counted() < fit;",
                   "if (held_ || running_ || !memory_lets(false) || !slot().alone_go(ticket)) return false;",
                   "if (at < first && r.giant && !r.alone && !r.handed) r.handed = true, handed_++, n++;",
                   "if (it->second.handed) handed_--;", "if (it->second.handed) it->second.handed = false, handed_--;",
                   "run_begin(at, true, true);"):
        if needle not in giants:
            fails.append("precompile_handoff.h Giants lacks: " + needle)
    if "running_ < limit_" in giants or "memory_lets_first_giant(m, running_)" in giants or "running_ < fit" in giants:
        fails.append("precompile_handoff.h Giants: a place or the memory gate still counts a handed run")
    if 'precompile_handoff::slow_first_s(getenv("RX_VK_SLOW_FIRST_S"));' not in first:
        fails.append("slow_first_time: not RX_VK_SLOW_FIRST_S, read once")
    for needle in ("computes_n + fallbacks_n, [&](size_t i) { return slow_of[i]; }, slow_first_time(), gate.limit() > 1 ? gate.limit() - 1 : 0,",
                   "[pre](size_t i) { return !pre->heavy[i]; });",
                   "[&](size_t i) { return words_of[i]; }, first);", "pre->first_n = first.size();",
                   '"vk: precompile: first: %s %016llx variant %016llx (%s, %llu SPIR-V words): an earlier run found it slow, %.1f s "',
                   '"vk: precompile: in this order for Metal\'s compiler service (RX_VK_COMPILER_SERVICE): first %zu an earlier run found slow "'):
        if needle not in run:
            fails.append("precompile_run lacks: " + needle)
    # (the heavy table filled before the pick reads it)
    if run.find("pre->heavy[item] = precompile_handoff::heavy_compile(") > run.find("precompile_handoff::slow_first("):
        fails.append("precompile_run: the pick reads the heavy table before it is filled")
    # (at the hand-off: handed after the hold, the share's bound and the memory gate are set, before the line)
    if "pre->giants->memory(giant_room(), system_memory_read, giant_memory_said);" not in hand or \
            "const size_t handed = pre->giants->hand_over(pre->first_n);" not in hand or \
            hand.find("const size_t handed = pre->giants->hand_over(pre->first_n);") < \
            hand.find("pre->giants->memory(giant_room(), system_memory_read, giant_memory_said);") or \
            '"vk: precompile: behind the game: %zu compiles begun first, an earlier run having found them slow (RX_VK_SLOW_FIRST_S), "' \
            not in hand:
        fails.append("the hand-off: the first runs not handed to play after the memory gate is set, or not said")
    # (a run left before its place is given back, both where a run ends and where the worker stops)
    for left, end in (("if (in_run) pre->giants->run_left(run_at, alone);\n", "if (giant) pre->giants->end();\n"),
                      ("if (in_run) pre->giants->run_left(run_at, alone), in_run = alone = false;",
                       "if (giant) pre->giants->end(), giant = false;")):
        if left not in behind or end not in behind or behind.find(left) > behind.find(end):
            fails.append("behind_worker: a run's place given back before the run is left: " + end.strip())
    if "const size_t ticket = pre->giants->solo_ask(run_at);" not in alone:
        fails.append("behind_worker's compute_alone: its try alone does not name its run")
    # (before the game a first run asks at the thread's own class, as play's dispatch would: not lowered as a giant's)
    if "thread_qos.want(precompile_handoff::qos_for(pre->qos, pre->behind->on(), giant && run_at >= pre->first_n)," not in behind:
        fails.append("behind_worker: a run put first is lowered as a giant's before the game")
    if behind.find("size_t run_at = 0;") > behind.find("const auto compute_alone ="):
        fails.append("behind_worker: run_at declared after compute_alone, which names it")
    if "`RX_VK_SLOW_FIRST_S=<s>`" not in docs:
        fails.append("docs/dev/reference/switches.md: no row for RX_VK_SLOW_FIRST_S")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--arch", help="build for this architecture and run under arch(1): x86_64 runs under Rosetta")
    a = p.parse_args()
    fails = []
    check_source(fails)
    arch = ["-arch", a.arch] if a.arch else []
    run = ["/usr/bin/arch", "-" + a.arch] if a.arch else []
    with tempfile.TemporaryDirectory(prefix="slow-first-") as tmp:
        exe = Path(tmp) / "slow_first"
        built = subprocess.run([a.cxx, *arch, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + str(VK),
                                str(ROOT / "tests/slow_first_test.cpp"), "-o", str(exe)], capture_output=True, text=True)
        if built.returncode:
            fails.append("the slow first fixture did not build:\n" + (built.stdout + built.stderr)[-3000:])
        else:
            ran = subprocess.run([*run, str(exe)], capture_output=True, text=True, timeout=180)
            print(ran.stdout.strip())
            if ran.returncode:
                fails.append("the slow first fixture failed:\n" + (ran.stdout + ran.stderr)[-3000:])
    if fails:
        raise SystemExit("FAIL:\n" + "\n".join(fails))
    print("PASS: what an earlier run found slow for minutes compiles first, a giant like any other before the game, and play's from "
          "the hand-off: the giants and heavy ones go on beside it")


if __name__ == "__main__":
    main()
