"""A dispatch's compute pipeline that Metal's compiler service failed is built, not left out for good (gpu/vk/precompile_handoff.h
Board; vk_draw.cpp dispatch, compute_retry_alone, precompile_run; MoltenVK's compiler_service only), and RX_VK_SKIP_LOG names each
dispatch left out (gpu/vk/skip_log.h).

In starts 17 and 18 (reports/2026-11-14-mac-startup-17.md, -18.md) the precompile went on behind the game with three or four giant
compiles in flight, and the compiler service ended under 13 and 8 compiles. A compute pipeline a dispatch's build could not make
was failed for good: program_pick never gave the program again and every dispatch of it was left out. It runs:
- tests/loading_stall_test.cpp against the real headers: while play wants a compile the precompile starts no giant and the small
  items go on; play's own giant never waits for the precompile's; a compile beside a giant is seen as such; a retry alone waits
  until no giant is in flight, holds the precompile meanwhile, and keeps play's giants (not its small compiles) from beginning
  beside it; the tries are bounded; start 18's shape end to end; RX_VK_SKIP_LOG once per key and reason;
- the source's wiring: the precompile's giants share the board; the dispatch's build wanted from its push, its compile counted
  on the board, one failed beside a giant handed to compute_retry_alone with its compute_state left at 1, the want let go in
  every ending; every board call behind compiler_service; every dispatch left out named through skip_named, and skip_named off
  unless RX_VK_SKIP_LOG is set.
No GPU or game. python -I -B tests/test_loading_stall.py --headers <Vulkan-Headers/include> [--cxx clang++] [--arch x86_64]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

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

    def part(marker, text=draw):
        try:
            return block(text, marker)
        except ValueError:
            fails.append("vk_draw.cpp has no " + marker)
            return ""

    run = part("void precompile_run(void (*progress)(size_t done, size_t total)) {")
    if "pre->giants->share(&compile_board());" not in run:
        fails.append("precompile_run: the giants behind the game do not share the board play's compiles use")
    if "static precompile_handoff::Board board(precompile_handoff::giant_words(getenv(\"RX_VK_GIANT_WORDS\")));" not in \
            part("precompile_handoff::Board& compile_board() {"):
        fails.append("compile_board: not one board with the precompile's giant size")
    d = part("void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x, uint32_t y, uint32_t z, uint64_t indirect) {")
    build = part("auto build = [job, on_worker, made_how, board_on] {", d)   # (main's build: Intel's worker path, #252)
    retry_block = "if (retry) {   // (compute_state stays 1; the want goes when the retry ends)\n" \
                  "                    compute_retry_alone(q, r);\n                    want.on = false;\n                    return;\n"
    if "Program& q = const_cast<Program&>(*job);\n                BuildWant want{board_on, q.key, q.variant};" not in build:
        fails.append("dispatch's build: BuildWant not first, so a return before it keeps play's want")
    for needle in ("BuildWant want{board_on, q.key, q.variant};",
                   "if (board_on) span = compile_board().play_begin(compile_tag.words, heavy_program(q, compile_tag.words));",
                   "const bool beside = board_on && compile_board().overlapped(span);",
                   "if (board_on) compile_board().play_end(span);",
                   "&& beside && r == VK_ERROR_INITIALIZATION_FAILED && alone_left(compile_tag) > 0;",
                   retry_block, "q.compute_state.store(2, std::memory_order_release);"):
        if needle not in build:
            fails.append("dispatch's build lacks: " + needle)
    # (the build's own ending, its last store: main's Intel worker path, on_worker, has its stores above, for its own returns)
    if retry_block in build and "q.compute_state.store(2" in build and build.index(retry_block) > build.rindex("q.compute_state.store(2"):
        fails.append("dispatch's build marks the pipeline done before a retry alone takes it")
    # (the want goes when the build ends, by return or throw, before its failed() runs: test_jobs_failure runs failed() as it is;
    # by its program, as it was asked for)
    if "~BuildWant() {\n        if (on) compile_board().unwant(key, variant);" not in part("struct BuildWant {"):
        fails.append("BuildWant: a build that ends or throws keeps play's want")
    if "auto failed = [job]() noexcept {" not in d:
        fails.append("dispatch: the build's failed() is not the one test_jobs_failure runs")
    push = "if (board_on) compile_board().want(plain.key, plain.variant);\n" \
           "                if (serial) jobs_push_serial(std::move(build), failed, true);\n" \
           "                else jobs_push(std::move(build), true, nullptr, failed);"
    if push not in d or "const bool board_on = compiler_service_on();" not in d:
        fails.append("dispatch: the build not wanted from its push, or the board not behind compiler_service")
    for line in d.splitlines():
        if "compile_board()" in line and "board_on" not in line:
            fails.append("dispatch: a board call not behind compiler_service: " + line.strip())
    one = part("void compute_alone_one(Program& q) {")
    for needle in ("precompile_handoff::retry_alone(\n            compile_board(), alone_left(t),",
                   "q.compute_pipeline = pl;", "if (!made) {", "q.failed = true;",
                   "q.compute_state.store(2, std::memory_order_release);\n    compile_board().unwant(q.key, q.variant);"):
        if needle not in one:
            fails.append("compute_alone_one lacks: " + needle)
    retry = part("void compute_retry_alone(Program& q, VkResult first) {")
    if "alone_queue.push_back(&q);" not in retry or "alone_pending.insert(&q);" not in retry or "compute_state" in retry:
        fails.append("compute_retry_alone: not queued for its thread, or it touches the compute_state (it stays 1 until the retry ends)")
    if "precompile_handoff::alone_tries(getenv(\"RX_VK_ALONE_TRIES\"))" not in part("unsigned compute_alone_tries() {"):
        fails.append("compute_alone_tries: not RX_VK_ALONE_TRIES")
    # (every dispatch this commit leaves out is named: no bare SKIP_HERE in the paths it touches, the still-compiling one
    # named too. Main's SegBind piece path below keeps its own bare SKIP_HEREs, which this commit predates)
    seg_at = d.find("// (longshot, SegBind: after the seam)")
    named = d if seg_at < 0 else d[:seg_at]
    if "SKIP_HERE()" in named:
        fails.append("dispatch: a SKIP_HERE() not named through SKIP_DISPATCH")
    if d.count("SKIP_DISPATCH(") < 13:   # (main's dispatch's eight and the segmented binding's five)
        fails.append("dispatch: %d dispatches left out are named (expected 13 or more)" % d.count("SKIP_DISPATCH("))
    if "if (skip_log_on())\n                skip_named(plain.key, compute_retry_pending(plain) ?" not in d:
        fails.append("dispatch: one left out while its pipeline compiles is not named, or named with the log off")
    # (off, nothing of it is worked out: every skip_named behind skip_log_on(), which is RX_VK_SKIP_LOG)
    if 'static const bool on = env_on("RX_VK_SKIP_LOG");\n    return on;' not in part("bool skip_log_on() {"):
        fails.append("skip_log_on: not RX_VK_SKIP_LOG")
    if "#define SKIP_DISPATCH(key, why) do { if (skip_log_on()) skip_named((key), (why)); SKIP_HERE(); } while (0)" not in draw:
        fails.append("SKIP_DISPATCH: not a SKIP_HERE named only with the log on")
    for line in d.splitlines():
        if "skip_named(" in line and "skip_log_on()" not in line and "compute_retry_pending" not in line:
            fails.append("dispatch: skip_named not behind skip_log_on(): " + line.strip())
    header = (VK / "precompile_handoff.h").read_text(encoding="utf-8")
    giants = block(header, "class Giants {")
    # (the deferred giant's start, a claimed giant's, and a heavy compile's run alone: heavy_ready, GiantCompile2)
    if giants.count("!held_back()") != 3 or "if (board_) board_->giant_end();" not in giants:
        fails.append("precompile_handoff.h Giants: a giant starts while the board holds, or is not counted on it")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--headers", type=Path, required=True)
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--arch", help="build for this architecture and run under arch(1): x86_64 runs under Rosetta")
    a = p.parse_args()
    fails = []
    check_source(fails)
    arch = ["-arch", a.arch] if a.arch else []
    run = ["/usr/bin/arch", "-" + a.arch] if a.arch else []
    with tempfile.TemporaryDirectory(prefix="loading-stall-") as tmp:
        exe = Path(tmp) / "loading_stall"
        built = subprocess.run([a.cxx, *arch, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + str(VK),
                                str(ROOT / "tests/loading_stall_test.cpp"), "-o", str(exe)], capture_output=True, text=True)
        if built.returncode:
            fails.append("the loading-stall fixture did not build (gpu/vk/precompile_handoff.h, skip_log.h):\n" +
                         (built.stdout + built.stderr)[-3000:])
        else:
            ran = subprocess.run([*run, str(exe)], capture_output=True, text=True, timeout=120)
            print(ran.stdout.strip())
            if ran.returncode:
                fails.append("the loading-stall fixture failed:\n" + (ran.stdout + ran.stderr)[-3000:])
    if fails:
        raise SystemExit("FAIL:\n" + "\n".join(fails))
    print("PASS: a dispatch's compute pipeline goes ahead of the precompile's giants; one failed beside a giant is tried again alone, "
          "a bounded number of times, and never left out for good on the first failure; every dispatch left out named with "
          "RX_VK_SKIP_LOG; every other driver as before")


if __name__ == "__main__":
    main()
