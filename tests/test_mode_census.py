"""Run gpu/vk/mode_census.h's counts on authored draws, and check that vk_draw.cpp, vk_replay.cpp and vk_main.cpp keep and print them.

ModeCensus (log-only, Apple only): the graphics pipelines built and the draws recorded by NVN's polygon mode, with the first LINE
and POINT pipelines and programs named (KosmicKrisp has no fillModeNonSolid, MoltenVK no POINT polygons); and the indexed strip or
fan draws with primitive restart off, whose indices are scanned on the CPU for the index type's all-ones value (Metal restarts there
whatever Vulkan says). tests/mode_census_test.cpp counts on authored index buffers behind a reader shaped as
memory_read_as_submitted: every width, a piece's edges, a draw of 2^20 indices read whole, ranges the CPU cannot read and indirect
draws counted as not scanned, and no read or count at all for any other draw. The source checks hold every place vk_draw.cpp
counts a pipeline or a draw to the census, and the two reports to the frame statistics and the close. Nothing in the shader
translator's stamp may name it. No Vulkan, no GPU, no game.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]
CASES = ["modes", "gate", "scan16", "scan8", "scan32", "large", "unreadable", "pipelines", "threads", "report"]
# (nx2/build.py's shader stamp: what the program caches are good for. A census in any of them would retranslate every program)
STAMPED = ["gpu/vk/vk_shader.cpp", "gpu/vk/vk_bank.cpp", "gpu/vk/vk_state.h", "gpu/vk/vk_api.h"]
STAMPED_TREES = ["gpu/vk/eden", "gpu/vk/sirit", "gpu/vk/compat"]


def function(text, head):
    """The body of the function whose definition starts with head, to its closing brace at column 0"""
    start = text.index(head)
    return text[start:text.index("\n}\n", start) + 3]


def source_checks(src):
    """What vk_draw.cpp, vk_replay.cpp and vk_main.cpp must do with the census; the problems found"""
    bad = []
    draw_cpp = (src / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    if '#include "mode_census.h"' not in draw_cpp:
        bad.append("vk_draw.cpp does not include mode_census.h")
    lines = [line for line in draw_cpp.splitlines() if "st_draws++" in line and not line.lstrip().startswith("//")]
    if len(lines) < 5:
        bad.append("vk_draw.cpp: %d st_draws++ lines, expected the 5 draw sites at least" % len(lines))
    for line in lines:   # (every draw recorded is counted by its polygon mode, where the frame statistics count it)
        if "census_draw(s, p.key)" not in line:
            bad.append("a draw counted without its polygon mode: " + line.strip())
    build = function(draw_cpp, "VkPipeline build_graphics(const Program& p, const NvnState& s, const Targets& at, VkPrimitiveTopology topo, int part, bool* cold) {")
    if not re.search(r"st_pipelines\+\+;\n\s*census_pipeline\(p, s, at, topo\);", build):
        bad.append("build_graphics: the pipeline is not counted by polygon mode where st_pipelines counts it")
    draw = function(draw_cpp, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    calls = [m.start() for m in re.finditer(r"census_restart\(s, d, topo, p\.key\);", draw)]
    indirect = draw.find("vkCmdDrawIndexedIndirectCount(cmd, args.buffer")
    direct = draw.find("vkCmdDrawIndexed(cmd, ri.w[0]")   # (DrawIdDirect: the direct call made from its record's words)
    if len(calls) != 2 or indirect < 0 or direct < 0:
        bad.append("draw(): %d census_restart calls, expected 2 (indexed indirect, indexed direct)" % len(calls))
    else:
        if not (draw.rfind("if (d.indexed) {", 0, indirect) < calls[0] < indirect):
            bad.append("draw(): the indexed indirect draw is not counted before it is recorded")
        if not (indirect < draw.rfind("} else if (d.indexed) {", 0, direct) < calls[1] < direct):
            bad.append("draw(): the indexed direct draw is not scanned before it is recorded")
    helper = function(draw_cpp, "void census_restart(")
    if "memory_read_as_submitted" not in helper or "restart_off_strip(d.indexed, d.mesh, (int)topo, s.restart)" not in helper:
        bad.append("census_restart: not gated by restart_off_strip, or not read through memory_read_as_submitted")
    if "void draw_mode_census_report(const char* when) {" not in draw_cpp:
        bad.append("vk_draw.cpp: no draw_mode_census_report")
    replay = (src / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    stats = function(replay, "void log_frame_stats() {")
    if not re.search(r"draw_skip_report\(120\.0\);\n(.*\n){0,3}\s*draw_mode_census_report\(when\);", stats) or '"at present %lld"' not in stats:
        bad.append("vk_replay.cpp log_frame_stats: the census is not reported with the frame statistics")
    main_cpp = (src / "gpu/vk/vk_main.cpp").read_text(encoding="utf-8")
    close = function(main_cpp, "void mkwvk_close_asked(void) {")
    if 'draw_mode_census_report("at close");' not in close:
        bad.append("vk_main.cpp mkwvk_close_asked: the census is not reported at close")
    stamped = [src / f for f in STAMPED] + [f for d in STAMPED_TREES for f in sorted((src / d).rglob("*")) if f.is_file()]
    for f in stamped:
        if "mode_census" in f.read_bytes().decode("utf-8", "replace"):
            bad.append("%s is in the shader stamp and names the census" % f.relative_to(src))
    return bad


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", type=Path, default=ROOT, help="the tree under test (default: this one)")
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--arch", action="append", choices=("arm64", "x86_64"))
    a = p.parse_args()
    if a.arch and sys.platform != "darwin":
        p.error("--arch is macOS-only")
    src = a.source.resolve()
    if not (src / "gpu/vk/mode_census.h").is_file():
        print("FAIL: %s has no gpu/vk/mode_census.h: no polygon-mode or restart census" % src, flush=True)
        sys.exit(1)
    failed = source_checks(src)
    for problem in failed:
        print("FAIL:", problem, flush=True)
    with tempfile.TemporaryDirectory(prefix="mode-census-") as temp:
        for arch in a.arch or [None]:
            exe = Path(temp) / ("fixture-" + (arch or "native"))
            command = [a.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + str(src / "gpu/vk"),
                       str(ROOT / "tests/mode_census_test.cpp"), "-o", str(exe)]
            if sys.platform == "darwin":
                command += ["-mmacosx-version-min=14.4"] + (["-arch", arch] if arch else [])
            print("COMPILE:", " ".join(command), flush=True)
            subprocess.run(command, check=True)
            for case in CASES:   # (each case in a process of its own: one that fails does not hide the others)
                run = (["arch", "-" + arch] if arch else []) + [str(exe), case]
                print("RUN:", " ".join(run), flush=True)
                if subprocess.run(run, timeout=120).returncode:
                    failed.append((arch or "native") + " " + case)
    if failed:
        print("FAILED:", "; ".join(failed), flush=True)
        sys.exit(1)
    print("PASS: polygon modes and restart-off strips counted, scanned and reported, on", ", ".join(a.arch or ["native"]), flush=True)


if __name__ == "__main__":
    main()
