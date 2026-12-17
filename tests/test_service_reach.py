"""Metal's compiler service out of reach (MtlCrash, reports/2026-11-15-mtlcompiler-crash.md §6-7; gpu/vk/precompile_handoff.h
ServiceReach; vk_draw.cpp create_watched; MoltenVK's compiler_service only).

Run N3 (2026-11-15) never reached the service: every lookup failed ("Unable to reach MTLCompilerService … Connection init failed
at lookup"), every compile failed within milliseconds, LS spent every try alone and gave 7,932 compute pipelines up in two minutes,
and play's builds that failed were failed for the session. It runs:
- tests/service_reach_test.cpp against the real header: fast failures in a row judge the service lost, made or slow compiles never
  do; while lost every compile waits but one probe at a time, backing off 1, 2, 4 … 30 s; a probe made, or a slow failure, says it
  is back; a lost probe is given up; RX_VK_SERVICE_BURST=0 never judges; 16 threads through a loss and a recovery;
- Board::alone_refund gives a try alone back, never below none;
- the source's wiring: create_watched asks service_reach before a compile, waits only where the thread may (service_waits, set on
  behind_worker's and the tries alone's threads, never on the preparation's or the classic workers nor on play's job workers),
  answers kServiceOutOfReach without asking Metal otherwise, notes every result (the probe's as the probe), and tries a failed
  compile once more only while the service can be reached; a try alone that failed while out of reach is given back (the
  precompile's compute_alone, play's compute_alone_one), play's compute build and its retry alone leave the program to be asked for
  again at its next dispatch (compute_state 0, not failed), and a graphics pipeline's full build is built again once the service
  answers (graphics_rebuild, service_defer); the loss and the recovery are said.
No GPU or game. python -I -B tests/test_service_reach.py [--cxx clang++] [--arch x86_64]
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

    def part(marker, text=draw, start=0):   # (a piece the source lacks is a failure said, not a stop)
        try:
            return block(text, marker, start)
        except ValueError:
            fails.append("no " + marker)
            return ""

    refund = part("void alone_refund(uint64_t key, uint64_t variant) {", header)
    if "it->second.had--" not in refund or "it->second.had)" not in refund:
        fails.append("precompile_handoff.h Board::alone_refund: does not give one back, or goes below none")

    watched = part("VkResult create_watched(")
    for needle in ("service_reach().ask(precompile_handoff::clock_ns())", "if (!service_waits || prepare_stopped())",
                   "return kServiceOutOfReach;", "Sleep(100);",
                   "if (service) service_skipped = service_noted(r, precompile_handoff::clock_ns() - t0, ask == Ask::Probe);",
                   "service && !service_skipped && compile_retry == Retry::Now",
                   "service_skipped = service_noted(r, precompile_handoff::clock_ns() - t1, false);"):
        if needle not in watched:
            fails.append("vk_draw.cpp create_watched lacks: " + needle)
    if watched and watched.find("compile_watch_begin()") < watched.find("service_reach().ask("):
        fails.append("vk_draw.cpp create_watched: a compile waiting for the service is timed as a slow compile")

    noted = part("bool service_noted(VkResult r, int64_t took_ns, bool probe) {")
    for needle in ("Change::Lost", "Change::Back", "Metal's compiler service cannot be reached", "answers again", "run.swap(service_deferred);",
                   "for (auto& fn : run) fn();", "return r != VK_SUCCESS && service_reach().lost();"):
        if needle not in noted:
            fails.append("vk_draw.cpp service_noted lacks: " + needle)
    defer = part("void service_defer(std::function<void()> fn) {")
    if "if (service_reach().lost()) return service_deferred.push_back(std::move(fn));" not in defer:
        fails.append("vk_draw.cpp service_defer: not deferred while out of reach under the lock")

    # (behind the game and the tries alone wait; nothing the title waits for, and none of play's job workers, ever does)
    if draw.count("service_waits = true;") != 2:
        fails.append("vk_draw.cpp: service_waits set on %d threads, not behind_worker's and the tries alone's" % draw.count("service_waits = true;"))
    for marker in ("const auto behind_worker = [pre, total, tag_of, behind_done] {", "void compute_retry_alone(Program& q, VkResult first) {"):
        body = part(marker)
        if body and "service_waits = true;" not in body:
            fails.append("vk_draw.cpp: no service_waits in " + marker)
    for marker in ("const auto worker = [pre, total] {", "bool prepare_run(", "bool warm_libraries(", "void precompile_at_create(void (*progress)(size_t done, size_t total)) {",
                   "void state_list_prepare(", "void predict_run("):
        body = part(marker)
        if body and "service_waits" in body:
            fails.append("vk_draw.cpp: the start's compiles wait for the service in " + marker)
    jobs = (VK / "vk_jobs.cpp").read_text(encoding="utf-8")
    if "service_waits" in jobs:
        fails.append("vk_jobs.cpp: play's job workers wait for the service")

    alone = part("const auto compute_alone = [&](const VkComputePipelineCreateInfo& ci) -> VkPipeline {")
    if "if (!made && service_skipped) compile_board().alone_refund(t.key, t.variant);" not in alone:
        fails.append("vk_draw.cpp compute_alone: a try failed while out of reach is not given back")
    one = part("void compute_alone_one(Program& q) {")
    for needle in ("unreached = service_skipped;", "compile_board().alone_refund(t.key, t.variant);",
                   "if (!made && unreached) {   // (MtlCrash: not done: its next dispatch asks for it again)\n"
                   "        q.compute_state.store(0, std::memory_order_release);"):
        if needle not in one:
            fails.append("vk_draw.cpp compute_alone_one lacks: " + needle)
    if one and (one.find("q.failed = true;") < one.find("if (!made && unreached)") or
                one.rfind("q.compute_state.store(0") > one.rfind("q.compute_state.store(2")):
        fails.append("vk_draw.cpp compute_alone_one: failed before the out-of-reach case, or its done store not last")
    build = part("auto build = [job, on_worker, made_how, board_on] {")
    for needle in ("const bool unreached = (r != VK_SUCCESS || !made) && service_skipped;", "const bool retry = !unreached &&",
                   "if (unreached) {   // (MtlCrash: not done: its next dispatch asks for it again)\n"
                   "                    q.compute_state.store(0, std::memory_order_release);\n                    return;"):
        if needle not in build:
            fails.append("vk_draw.cpp play's compute build lacks: " + needle)
    rebuild = part("void graphics_rebuild(PipeEntry* e, const Program* p, NvnState s, Targets at, VkPrimitiveTopology topo) {")
    for needle in ("service_defer(", "jobs_push(", "if (full) e->pipeline = full;", "else if (service_skipped) graphics_rebuild("):
        if needle not in rebuild:
            fails.append("vk_draw.cpp graphics_rebuild lacks: " + needle)
    graphics = part("PipeEntry* graphics_pipeline(")
    if "if (!full && service_skipped) graphics_rebuild(job->e, job->p, job->s, job->at, job->topo);" not in graphics:
        fails.append("vk_draw.cpp graphics_pipeline: a full build skipped while out of reach is not built again")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--arch", help="build for this architecture and run under arch(1): x86_64 runs under Rosetta")
    a = p.parse_args()
    fails = []
    check_source(fails)
    arch = ["-arch", a.arch] if a.arch else []
    run = ["/usr/bin/arch", "-" + a.arch] if a.arch else []
    with tempfile.TemporaryDirectory(prefix="service-reach-") as tmp:
        exe = Path(tmp) / "service_reach"
        built = subprocess.run([a.cxx, *arch, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + str(VK),
                                str(ROOT / "tests/service_reach_test.cpp"), "-o", str(exe)], capture_output=True, text=True)
        if built.returncode:
            fails.append("the service-reach fixture did not build (gpu/vk/precompile_handoff.h):\n" + (built.stdout + built.stderr)[-3000:])
        else:
            ran = subprocess.run([*run, str(exe)], capture_output=True, text=True, timeout=120)
            print(ran.stdout.strip())
            if ran.returncode:
                fails.append("the service-reach fixture failed:\n" + (ran.stdout + ran.stderr)[-3000:])
    if fails:
        raise SystemExit("FAIL:\n" + "\n".join(fails))
    print("PASS: Metal's compiler service out of reach is judged from fast failures in a row; then compiles wait on the background "
          "threads or are not asked on play's, one probe at a time backing off, no try alone counted, play's compute builds asked "
          "for again at their next dispatch and graphics builds once the service answers; made or slow compiles say it is back")


if __name__ == "__main__":
    main()
