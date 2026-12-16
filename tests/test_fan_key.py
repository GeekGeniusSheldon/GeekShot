"""Fans on MoltenVK (gpu/vk/fan_key.h; reports/2026-11-14-fan-key.md). No game or GPU required.

LS keys a graphics pipeline by its topology's class, builds a class's pipeline with the topology of the draw that first asked for
it, and sets the topology per draw. MoltenVK 1.4.2 converts a fan by the pipeline's static topology (MVKCmdDraw.mm:183, :456,
:731, :1052) and draws a dynamic TRIANGLE_FAN as a triangle list (mvk_datatypes.mm:507): a fan drawn with a pipeline a list or
strip made is drawn as a list, and a list or strip drawn with a pipeline a fan made is converted as a fan. So on MoltenVK a fan has
a key of its own (pipeline_class, fan_key::key_class), and program_cache_stamp takes a word there so that what was kept under the
class key is not used; every other driver keys and stamps as before. The census counts the draws against their pipelines on
MoltenVK, log-only.

Runs tests/fan_key_test.cpp, which cuts topology, topology_class and pipeline_class (CUT_TOPOLOGY), mix, vertex_info and
pipeline_key (CUT_KEY), the census's hooks (CUT_CENSUS) and its report (CUT_REPORT) out of vk_draw.cpp and program_cache_stamp
(CUT_STAMP, its value computed at every call) out of vk_progcache.cpp: the key's class over every topology and driver; the key over
every topology, driver and a grid of states against the key before the fix (byte for byte off MoltenVK and for MoltenVK's other
topologies; a fan's apart); the stamp against the one before the fix; LS's entries over every ordered pair and triple of NVN
primitives on four drivers against a model of MoltenVK 1.4.2's static-topology decision, with the key (every draw as asked) and
with the class key before it (the defect shown), the census counting both; quick pipelines replaced by full builds; handles the
driver reuses; the per-thread answer; eight threads at once; the report's line.

python -I -B tests/test_fan_key.py --headers <Vulkan-Headers/include> [--cxx c++]
"""
import argparse
import re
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--headers", type=Path, required=True)
    args = parser.parse_args()

    draw_src = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    key_src = (VK / "draw_key.h").read_text(encoding="utf-8")
    progcache = (VK / "vk_progcache.cpp").read_text(encoding="utf-8")

    m = re.search(r"constexpr int kFanKeyClass = (\d+);", key_src)
    if not m:
        raise SystemExit("kFanKeyClass (draw_key.h) is missing")
    fan_class = m.group(1)
    # the cuts: NVN's topologies, their classes and the key's; the key; the stamp; the census's hooks; its report
    cut_topology = function(key_src, "inline bool topology(int prim, VkPrimitiveTopology& t) {", "topology (draw_key.h)") + \
        function(key_src, "inline int topology_class(VkPrimitiveTopology t) {", "topology_class (draw_key.h)") + \
        "constexpr int kFanKeyClass = %s;\n" % fan_class + \
        function(key_src, "inline int pipeline_class(VkPrimitiveTopology t) {", "pipeline_class (draw_key.h)").replace(
            "fan_keys_apart", "(dev.driver_id == VK_DRIVER_ID_MOLTENVK)")   # (set from the driver id, vk_main.cpp)
    cut_key = function(key_src, "inline uint64_t mix(uint64_t h, uint64_t v) {", "mix (draw_key.h)") + \
        function(draw_src, "const Shader::Info* vertex_info(const Program& p) {", "vertex_info (vk_draw.cpp)") + \
        key_src[key_src.index("struct KeyInputs {"):key_src.index("\n};\n", key_src.index("struct KeyInputs {")) + 4] + \
        function(key_src, "inline uint64_t pipeline_key(const KeyInputs& k) {", "pipeline_key (draw_key.h)") + \
        function(draw_src, "KeyInputs key_inputs(const Program& p, const NvnState& s, const Targets& at, VkPrimitiveTopology topo) {",
                 "key_inputs (vk_draw.cpp)") + \
        function(draw_src, "uint64_t pipeline_key(const Program& p, const NvnState& s, const Targets& at, VkPrimitiveTopology topo) {",
                 "pipeline_key (vk_draw.cpp)")
    # (the stamp's value made at every call, so the driver can change between checks)
    cut_stamp = re.search(r"\nconstexpr uint32_t kProgramCacheFormat = \d+;\n", progcache).group(0) + \
        function(progcache, "uint32_t program_cache_format() {", "program_cache_format (vk_progcache.cpp)") + \
        function(progcache, "uint64_t program_cache_stamp_of(uint32_t format) {", "program_cache_stamp_of (vk_progcache.cpp)") + \
        "uint64_t program_cache_stamp() { return program_cache_stamp_of(program_cache_format()); }\n"
    start = draw_src.find("// ---- (longshot, FanKey: fan_key.h")
    if start < 0:
        raise SystemExit("the census (vk_draw.cpp) is missing")
    end = draw_src.index('"fan_key.h\'s topologies are VkPrimitiveTopology\'s");\n', start)
    cut_census = draw_src[start:draw_src.index("\n", end) + 1]
    report = function(draw_src, "void draw_fan_census_report(const char* when) {", "draw_fan_census_report (vk_draw.cpp)")

    fixture = (ROOT / "tests" / "fan_key_test.cpp").read_text(encoding="utf-8")
    for mark, text in (("/* CUT_TOPOLOGY */", cut_topology), ("/* CUT_KEY */", cut_key), ("/* CUT_STAMP */", cut_stamp),
                       ("/* CUT_CENSUS */", cut_census), ("/* CUT_REPORT */", report)):
        if mark not in fixture:
            raise SystemExit("fan_key_test.cpp: no %s" % mark)
        fixture = fixture.replace(mark, text)
    with tempfile.TemporaryDirectory(prefix="fan-key-") as temp:
        cpp = Path(temp) / "fan_key_test.cpp"
        exe = Path(temp) / "fan_key_test"
        cpp.write_text(fixture, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + str(args.headers),
                        "-I" + str(VK), str(cpp), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
        print(r.stdout, end="")
        if r.returncode or "ALL PASS" not in r.stdout:
            raise SystemExit("fan_key_test failed (exit %d)" % r.returncode)


if __name__ == "__main__":
    main()
