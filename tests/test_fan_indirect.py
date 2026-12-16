"""Indirect triangle fans of more than one record on MoltenVK (gpu/vk/fan_indirect.h; reports/2026-11-14-fan-indirect.md). No game or
GPU required.

MoltenVK 1.4.2 converts all of a fan draw's indirect records into one temporary index buffer, so records closer than 3(n-2) indices
write over each other's. On MoltenVK draw() records such a draw as one vkCmdDraw(Indexed)Indirect a record; a program reading the
draw index keeps its one call, counted. Every other driver, topology and one-record draw is recorded as before.

Runs tests/fan_indirect_test.cpp with the FanIndirect block and program_reads_draw_index cut out of vk_draw_quirks.cpp
(CUT_FAN_INDIRECT, CUT_DRAWINDEX) and draw()'s four sites out of vk_draw.cpp (CUT_SITE_WAY, _GATE, _INDIRECT, _NOTE), on models of
the GPU's memory, CountDraws' rewrite and MoltenVK's indirect fan path, against the base's commands.

python -I -B tests/test_fan_indirect.py --headers <Vulkan-Headers/include> [--cxx c++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def function(source, start, what):
    """A function from start to its closing brace at the start of a line"""
    at = source.find(start)
    if at < 0:
        raise SystemExit("%s is missing" % what)
    body = source[at:]
    return body[:body.index("\n}\n") + 3]


def once(body, text, what):
    at = body.find(text)
    if at < 0 or body.find(text, at + 1) >= 0:
        raise SystemExit("draw(): %s is not there exactly once" % what)
    return at


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--headers", type=Path, required=True)
    args = parser.parse_args()

    draw_src = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    quirks = (VK / "vk_draw_quirks.cpp").read_text(encoding="utf-8")
    start = quirks.find("// ---- (longshot, FanIndirect: fan_indirect.h")
    if start < 0:
        raise SystemExit("the FanIndirect block (vk_draw_quirks.cpp) is missing")
    report = function(quirks, "void draw_fan_indirect_report(const char* when, double frames) {", "draw_fan_indirect_report")
    cut = quirks[start:quirks.index(report) + len(report)]
    reads = function(quirks, "bool program_reads_draw_index(const Program& p) {", "program_reads_draw_index")

    body = function(draw_src, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {", "draw (vk_draw.cpp)")
    way_line = "    const fan_indirect::Way fan_way = fan_indirect_way(p, topo, d);\n"
    once(body, way_line, "the way")
    g_at = once(body, "    BufferRef count_records{};\n", "the count rewrite")
    call = "if (args && cnt && !count_rewrite(cmd, d, args, cnt, topo, count_records)) SKIP_HERE();"
    g_end = body.index("\n    }\n", once(body, call, "the rewrite's call")) + 7
    gate = body[g_at:g_end]
    i_at = once(body, "\n    if (d.indirect) {\n", "the indirect draw") + 1
    i_end = body.index("\n    } else if (", i_at) + 1   # (to draw()'s next branch)
    indirect = body[i_at:i_end] + "    }\n"
    n_line = "    fan_indirect_note(fan_way, p, d, (bool)count_records);   // (FanIndirect's census, MoltenVK: indirect fans and their records)\n"
    once(body, n_line, "the census")

    fixture = (ROOT / "tests" / "fan_indirect_test.cpp").read_text(encoding="utf-8")
    parts = {"/* CUT_FAN_INDIRECT */": cut, "/* CUT_DRAWINDEX */": reads, "/* CUT_SITE_WAY */": way_line, "/* CUT_SITE_GATE */": gate,
             "/* CUT_SITE_INDIRECT */": indirect, "/* CUT_SITE_NOTE */": n_line}
    for mark, text in parts.items():
        if mark not in fixture:
            raise SystemExit("fan_indirect_test.cpp: no %s" % mark)
        fixture = fixture.replace(mark, text)
    with tempfile.TemporaryDirectory(prefix="fan-indirect-") as temp:
        cpp = Path(temp) / "fan_indirect_test.cpp"
        exe = Path(temp) / "fan_indirect_test"
        cpp.write_text(fixture, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + str(args.headers),
                        "-I" + str(VK), str(cpp), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=600)
        print(r.stdout, end="")
        if r.returncode or "ALL PASS" not in r.stdout:
            raise SystemExit("fan_indirect_test failed (exit %d)" % r.returncode)


if __name__ == "__main__":
    main()
