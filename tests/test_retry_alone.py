"""A failed compile is tried again alone in one place for both kinds (gpu/vk/precompile_handoff.h Board; vk_draw.cpp behind_worker's
compute_alone and compute_retry_alone; MoltenVK's compiler_service only): a giant of the precompile's (TitleStall) and a dispatch's
build that failed beside a giant compile (LoadingStall).

Each branch brought a retry alone of its own, and merged they had two places to wait in, two bounds and two wordings, and a giant
of the precompile's that gave its place back for its try alone stayed counted on the board play's compiles share, so that no try
alone of play's ever ran after it. It runs:
- tests/retry_alone_test.cpp against the real header: the given-back giant counted no more; one try alone at a time, with play's
  giants waiting and its small compiles not; play's tries ahead of the precompile's; the hold until the game's first frame and a
  compile play waits for holding only the precompile's; one total of RX_VK_ALONE_TRIES tries alone a program, the precompile's
  and play's together (solo_again between the precompile's), its use said once; a queued try holding the giants back until
  cancelled;
- the source's wiring: one compute_alone_tries (RX_VK_ALONE_TRIES) and one count a program (alone_left, alone_spend) for both;
  behind_worker's compute_alone tries while the program has tries left, queued again between, each with a new pipeline cache
  (Retry::Fresh), as compute_alone_one's tries are; a dispatch's build tries again alone only with tries left, and says once that
  none are; the lines of both from the same three functions; Giants keeps no queue of its own.
No GPU or game. python -I -B tests/test_retry_alone.py [--cxx clang++] [--arch x86_64]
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
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    header = (VK / "precompile_handoff.h").read_text(encoding="utf-8")

    def part(marker, text=draw):   # (a piece the source lacks is a failure said, not a stop: a tree from before shows each)
        try:
            return block(text, marker)
        except ValueError:
            fails.append("no " + marker)
            return ""

    # (one bound: one compute_alone_tries, RX_VK_ALONE_TRIES, and one count a program on the board, for both paths)
    if draw.count("unsigned compute_alone_tries() {") != 1 or \
            'precompile_handoff::alone_tries(getenv("RX_VK_ALONE_TRIES"))' not in part("unsigned compute_alone_tries() {"):
        fails.append("vk_draw.cpp: not one compute_alone_tries from RX_VK_ALONE_TRIES")
    if "return compile_board().alone_left(t.key, t.variant, compute_alone_tries());" not in \
            part("unsigned alone_left(const precompile_handoff::Tag& t) {") or \
            "return compile_board().alone_spend(t.key, t.variant);" not in part("unsigned alone_spend(const precompile_handoff::Tag& t) {"):
        fails.append("vk_draw.cpp: alone_left/alone_spend do not count a program's tries on the one board")
    if "if (!compile_board().alone_used_up(t.key, t.variant, compute_alone_tries())) return;" not in part("void alone_used_up("):
        fails.append("vk_draw.cpp: alone_used_up says more than once a program")
    # (the precompile's giant: tries alone while the program has any left, each counted, queued again between, a new cache each)
    run = part("void precompile_run(void (*progress)(size_t done, size_t total)) {")
    alone = part("const auto compute_alone = [&](const VkComputePipelineCreateInfo& ci) -> VkPipeline {", run) if run else ""
    for needle in ("if (!alone_left(t)) {", "const size_t ticket = pre->giants->solo_ask(run_at);", "while (!pre->giants->solo(ticket)) {",
                   "const unsigned k = alone_spend(t);", "compile_retry = precompile_handoff::Retry::Fresh;", "pre->giants->solo_end();",
                   "if (!alone_left(t)) break;", "pre->giants->solo_again(ticket);", 'alone_asked("precompile: ", t,',
                   'alone_tried("precompile: ", t, k,', 'alone_used_up("precompile: ", t,'):
        if needle not in alone:
            fails.append("behind_worker's compute_alone lacks: " + needle)
    if "pre->giants->solo_end();" in alone and "pre->giants->solo_again(ticket);" in alone and \
            alone.index("pre->giants->solo_end();") > alone.index("pre->giants->solo_again(ticket);"):
        fails.append("behind_worker's compute_alone queues its next try before its try alone ends")
    # (play's: as many tries as the program has left, each counted, with a new pipeline cache too, said in the same words)
    one = part("void compute_alone_one(Program& q) {")
    for needle in ("compile_board(), alone_left(t),", "k_had = alone_spend(t);",
                   "compile_retry = precompile_handoff::Retry::Fresh;\n                last = cached_compute(&ci, &pl);\n"
                   "                compile_retry = precompile_handoff::Retry::Now;",
                   'alone_tried("", t, k_had,', 'alone_used_up("", t,'):
        if needle not in one:
            fails.append("compute_alone_one lacks: " + needle)
    if 'alone_asked("", compute_tag(q), (int)first,' not in part("void compute_retry_alone(Program& q, VkResult first) {"):
        fails.append("compute_retry_alone does not say its try alone through alone_asked")
    d = part("void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x, uint32_t y, uint32_t z, uint64_t indirect,\n              const TurfActorSnapshot& turf_actor, const FocalSnapshot& focal_state) {")
    for needle in ("&& beside && r == VK_ERROR_INITIALIZATION_FAILED && alone_left(compile_tag) > 0;",
                   'if (beside && r == VK_ERROR_INITIALIZATION_FAILED) alone_used_up("", compile_tag,'):
        if needle not in d:
            fails.append("dispatch's build lacks: " + needle)
    for line in d.splitlines():   # (the board behind compiler_service: beside is board_on && ...)
        if ("alone_left(" in line or "alone_used_up(" in line) and "beside" not in line:
            fails.append("dispatch: a count of tries alone not behind compiler_service: " + line.strip())
    # (one wording: the try's words only in the three functions)
    for words, fn in (("tried again alone, at most %u more times", "void alone_asked("),
                      ("tried again alone (%u of %u, no other giant compile in flight", "void alone_tried("),
                      ("not made alone either: its %u tries alone are used up", "void alone_used_up(")):
        if draw.count(words) != 1 or words not in part(fn):
            fails.append("vk_draw.cpp: '%s' is said other than once, in %s" % (words, fn))
    if "tried once more alone" in draw or "alone_given_up" in draw:
        fails.append("vk_draw.cpp: a wording of a try alone other than the three functions' is left")
    # (one place: Giants keeps no queue of its own, its solos go to the board it shares, or its own when it shares none)
    giants = part("class Giants {", header)
    if "std::deque<size_t> solo_" in giants or "alone_ = " in giants:
        fails.append("precompile_handoff.h Giants: a queue for tries alone of its own")
    for needle in ("return slot().alone_ask(false);", "slot().alone_go(ticket)", "slot().alone_end();", "slot().alone_cancel(ticket);",
                   "slot().alone_again(ticket, false);", "Board& slot() { return board_ ? *board_ : own_; }"):
        if needle not in giants:
            fails.append("precompile_handoff.h Giants lacks: " + needle)
    solo_ask = part("size_t solo_ask(size_t at) {", giants) if giants else ""
    if "if (board_) board_->giant_end();" not in solo_ask:
        fails.append("precompile_handoff.h Giants::solo_ask: the place given back stays counted on the board")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--arch", help="build for this architecture and run under arch(1): x86_64 runs under Rosetta")
    a = p.parse_args()
    fails = []
    check_source(fails)
    arch = ["-arch", a.arch] if a.arch else []
    run = ["/usr/bin/arch", "-" + a.arch] if a.arch else []
    with tempfile.TemporaryDirectory(prefix="retry-alone-") as tmp:
        exe = Path(tmp) / "retry_alone"
        built = subprocess.run([a.cxx, *arch, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + str(VK),
                                str(ROOT / "tests/retry_alone_test.cpp"), "-o", str(exe)], capture_output=True, text=True)
        if built.returncode:
            fails.append("the retry-alone fixture did not build (gpu/vk/precompile_handoff.h):\n" + (built.stdout + built.stderr)[-3000:])
        else:
            ran = subprocess.run([*run, str(exe)], capture_output=True, text=True, timeout=120)
            print(ran.stdout.strip())
            if ran.returncode:
                fails.append("the retry-alone fixture failed:\n" + (ran.stdout + ran.stderr)[-3000:])
    if fails:
        raise SystemExit("FAIL:\n" + "\n".join(fails))
    print("PASS: a failed compile is tried again alone in one place for the precompile's giants and play's builds: one try alone at "
          "a time, play's first, the hold and play's wants holding only the precompile's, RX_VK_ALONE_TRIES tries alone a program "
          "in all on both paths, used up said once, each try with a new pipeline cache, one wording")


if __name__ == "__main__":
    main()
