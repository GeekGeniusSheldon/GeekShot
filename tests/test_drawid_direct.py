"""Direct draws that read the draw index, on MoltenVK (gpu/vk/drawid_direct.h; reports/2026-11-14-drawid-direct.md). No game or GPU
required.

MoltenVK 1.4.2 zeroes the wrong word of a direct draw's draw-index temporary, so on MoltenVK draw() records such a draw as a
one-record vkCmdDraw(Indexed)Indirect from the recording's stream; tessellated draws, fans and a first instance without
drawIndirectFirstInstance stay direct, counted. Every other driver records the direct draw as before.

Runs tests/drawid_direct_test.cpp with drawid_indirect and draw_drawid_report cut out of vk_draw_quirks.cpp (CUT_DRAWID),
records_into_recording (CUT_RECORDS), the batch's gate mesh_bp_open (CUT_MESH_BP_OPEN) and draw()'s three direct-draw sites
(CUT_SITE_*) out of vk_draw.cpp, on a model of the stream and of MoltenVK's draw index, against the call draw() made before.

python -I -B tests/test_drawid_direct.py --headers <Vulkan-Headers/include> [--cxx c++]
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


def braced(source, start, what):
    """A definition from start to its matching closing brace, on one line or several"""
    at = source.find(start)
    if at < 0:
        raise SystemExit("%s is missing" % what)
    end = source.index("{", at) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[at:end]


def statement(body, start, call, what):
    """From start to the end of the line holding call (the direct call after the record's drawid_indirect)"""
    at = body.find(start)
    if at < 0 or body.find(start, at + 1) >= 0:
        raise SystemExit("draw(): %s is not there exactly once" % what)
    end = body.find(call, at)
    if end < 0:
        raise SystemExit("draw(): %s's direct call does not follow its record" % what)
    return body[at:body.index("\n", end) + 1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--headers", type=Path, required=True)
    args = parser.parse_args()

    draw_src = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    quirks = (VK / "vk_draw_quirks.cpp").read_text(encoding="utf-8")
    start = quirks.find("// ---- (longshot, DrawIdDirect: drawid_direct.h")
    if start < 0:
        raise SystemExit("the DrawIdDirect block (vk_draw_quirks.cpp) is missing")
    report = function(quirks, "void draw_drawid_report(const char* when, double frames) {", "draw_drawid_report (vk_draw_quirks.cpp)")
    cut = quirks[start:quirks.index(report) + len(report)]
    records = function(draw_src, "bool records_into_recording(VkCommandBuffer cmd) {", "records_into_recording (vk_draw.cpp)")
    mesh_open = braced(draw_src, "bool mesh_bp_open() {", "mesh_bp_open (vk_draw.cpp)") + "\n"   # (the batch's gate: mac_paths.h)
    body = function(draw_src, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {", "draw (vk_draw.cpp)")
    sites = {
        "QUADS": statement(body, "const drawid_direct::Record rq = drawid_direct::indexed(quads * 6,",
                           "if (!drawid_indirect(cmd, p, topo, rq)) vkCmdDrawIndexed(", "the quads' draw"),
        "INDEXED": statement(body, "const drawid_direct::Record ri = drawid_direct::indexed((uint32_t)d.count,",
                             "if (!drawid_indirect(cmd, p, topo, ri)) vkCmdDrawIndexed(", "the indexed direct draw"),
        "PLAIN": statement(body, "const drawid_direct::Record rp = drawid_direct::plain((uint32_t)d.count,",
                           "if (!drawid_indirect(cmd, p, topo, rp)) vkCmdDraw(", "the plain direct draw"),
    }

    fixture = (ROOT / "tests" / "drawid_direct_test.cpp").read_text(encoding="utf-8")
    for mark in ["/* CUT_DRAWID */", "/* CUT_RECORDS */", "/* CUT_MESH_BP_OPEN */"] + ["/* CUT_SITE_%s */" % k for k in sites]:
        if mark not in fixture:
            raise SystemExit("drawid_direct_test.cpp: no %s" % mark)
    fixture = fixture.replace("/* CUT_DRAWID */", cut).replace("/* CUT_RECORDS */", records).replace("/* CUT_MESH_BP_OPEN */", mesh_open)
    for k, text in sites.items():
        fixture = fixture.replace("/* CUT_SITE_%s */" % k, text)
    with tempfile.TemporaryDirectory(prefix="drawid-direct-") as temp:
        cpp = Path(temp) / "drawid_direct_test.cpp"
        exe = Path(temp) / "drawid_direct_test"
        cpp.write_text(fixture, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + str(args.headers), "-I" + str(VK),
                        str(cpp), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
        print(r.stdout, end="")
        if r.returncode or "ALL PASS" not in r.stdout:
            raise SystemExit("drawid_direct_test failed (exit %d)" % r.returncode)


if __name__ == "__main__":
    main()
