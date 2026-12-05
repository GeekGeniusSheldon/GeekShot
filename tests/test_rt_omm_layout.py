"""The ray tracing scene's opacity micromaps: their data and triangle arrays start at multiples of 256 bytes
(VUID-vkCmdBuildMicromapsEXT-pInfos-07515), and the code that lays them out cannot drift apart again.

gpu/vk/vk_rt_scene.cpp lays every micromap out with omm_align, omm_states_bytes, omm_triangles_at and omm_bytes; the pooled
static mesh draws are laid out by shaders/rt_scene_mesh.comp's reservation and read back by shaders/rt_scene_omm.comp. A
first try put the triangle array's address in a new MeshDraw field in the middle of the struct, and a positional
brace list put 1 into it: the device was lost at Kokiri. So this checks, from the source text:

  - MeshDraw's members, in order, are the ones the brace lists fill (no field added in their middle);
  - every VkMicromapBuildInfoEXT starts from its sType alone (its fields assigned one by one, never positionally);
  - every micromap build queued (micromaps.push_back(mb)) is preceded, in its block, by omm_build_ok(mb);
  - every triangle array address (mb.triangleArray, a push's triangles) comes from omm_triangles_at (or the build info
    that did), never from a sum written out again;
  - the two shaders' sums are the 256-byte roundings omm_states_bytes and omm_bytes do;
  - compiled: the helpers cut out of vk_rt_scene.cpp place data and triangle array at multiples of 256 that do not overlap,
    and give the pooled layout exactly what the shader's reservation gives (a model of its uint sums), over a grid of
    triangle counts, levels and fills.

Each source check is also run on broken copies of the text (a field added mid-struct, a positional initializer, the guard
taken out, a raw sum, the shader's rounding removed) and must catch every one.

    python -I -B tests/test_rt_omm_layout.py [--cxx CXX]
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
SCENE = ROOT / "gpu" / "vk" / "vk_rt_scene.cpp"
MESH = ROOT / "gpu" / "vk" / "shaders" / "rt_scene_mesh.comp"
OMM = ROOT / "gpu" / "vk" / "shaders" / "rt_scene_omm.comp"

C_COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)

MESH_DRAW_MEMBERS = ["uint64_t key, offset;", "uint32_t cap;", "bool cards;", "uint64_t omm;", "bool kept = false;",
                     "uint64_t vertices = 0, states = 0;"]


def blank(text):
    return C_COMMENT.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)


def mesh_draw_problems(scene):
    m = re.search(r"struct MeshDraw \{(.*?)\n\};", blank(scene), re.S)
    if not m:
        return ["MeshDraw not found"]
    members = [" ".join(l.split()) for l in m.group(1).splitlines() if l.strip()]
    if members != MESH_DRAW_MEMBERS:
        return ["MeshDraw's members changed (its brace lists fill them in order): %s" % members]
    return []


def build_info_problems(scene):
    code = blank(scene)
    bad = []
    for m in re.finditer(r"VkMicromapBuildInfoEXT\s+(\w+)\s*\{([^}]*)\}", code):
        if m.group(2).strip() != "VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT":
            bad.append("line %d: VkMicromapBuildInfoEXT %s made with more than its sType: %r" %
                       (code.count("\n", 0, m.start()) + 1, m.group(1), m.group(2).strip()))
    if not re.search(r"VkMicromapBuildInfoEXT\s+\w+\s*\{", code):
        bad.append("no VkMicromapBuildInfoEXT found (the check needs updating)")
    return bad


def guard_problems(scene):
    code = blank(scene)
    bad = []
    sites = [m.start() for m in re.finditer(r"\bmicromaps\.push_back\(\s*mb\s*\)", code)]
    if len(sites) < 3:
        bad.append("expected the three micromap builds (holes, cuts, mesh draws), found %d" % len(sites))
    for at in sites:
        made = code.rfind("VkMicromapBuildInfoEXT mb{", 0, at)
        if made < 0 or "omm_build_ok(mb)" not in code[made:at]:
            bad.append("line %d: a micromap build queued without omm_build_ok(mb) after its build info is made" %
                       (code.count("\n", 0, at) + 1))
    return bad


def address_problems(scene):
    code = blank(scene)
    bad = []
    for m in re.finditer(r"(mb\.triangleArray\.deviceAddress|\b\w+\.push\.triangles|\bop\.triangles)\s*=\s*([^,;]+)", code):
        rhs = m.group(2).strip()
        ok = rhs.startswith("omm_triangles_at(") or rhs == "mb.triangleArray.deviceAddress" or \
            (m.group(1) == "op.triangles" and rhs == "slot")   # (a pooled draw's: the slot its shader reads the layout from)
        if not ok:
            bad.append("line %d: %s = %s (not from omm_triangles_at)" % (code.count("\n", 0, m.start()) + 1, m.group(1), rhs))
    if "omm_triangles_at(" not in code:
        bad.append("omm_triangles_at not found (the check needs updating)")
    return bad


SHADER_SUMS = [
    (MESH, "const uint states = cards ? (base + vbytes + 255u) & ~255u : base + vbytes;"),
    (MESH, "const uint sbytes = cards ? (tris * (pc.cap - 8u) + 255u) & ~255u : 0u;"),
    (MESH, "const uint end = cards ? (states + sbytes + tris * 8u + 255u) & ~255u : (states + 15u) & ~15u;"),
    (MESH, "k.w[124] = base, k.w[125] = states, k.w[126] = tris;"),
    (OMM, "triangles = data + uint64_t((slot.w[126] * words * 4u + 255u) & ~255u);"),
]


def shader_problems(texts):
    bad = []
    for path, line in SHADER_SUMS:
        if line not in blank(texts[path]):
            bad.append("%s: the sum %r is gone" % (path.name, line))
    return bad


def all_problems(scene, texts):
    return mesh_draw_problems(scene) + build_info_problems(scene) + guard_problems(scene) + address_problems(scene) + \
        shader_problems(texts)


def broken_variants(scene, texts):
    """(name, scene text, shader texts) copies each of which must be caught"""
    out = []
    def sub(name, old, new, which=None):
        if which is None:
            assert old in scene, name
            out.append((name, scene.replace(old, new, 1), texts))
        else:
            assert old in texts[which], name
            t = dict(texts)
            t[which] = texts[which].replace(old, new, 1)
            out.append((name, scene, t))
    sub("a field added mid-MeshDraw", "    uint64_t omm;", "    uint64_t omm;\n    uint64_t omm_triangles = 0;")
    sub("a positional build info", "VkMicromapBuildInfoEXT mb{VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT};",
        "VkMicromapBuildInfoEXT mb{VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT, nullptr, VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT};")
    sub("a guard taken out", "if (!omm_build_ok(mb)) {", "if (false) {")
    sub("a gate taken out", "(!b.cut || omm_build_ok(mb))) {", "true) {")
    sub("a raw sum", "mb.triangleArray.deviceAddress = omm_triangles_at(mb.data.deviceAddress, prims, hole_words);",
        "mb.triangleArray.deviceAddress = mb.data.deviceAddress + (uint64_t)prims * hole_words * 4;")
    sub("the shader's rounding removed", "(slot.w[126] * words * 4u + 255u) & ~255u", "slot.w[126] * words * 4u", OMM)
    sub("the reservation's rounding removed", "(base + vbytes + 255u) & ~255u", "base + vbytes", MESH)
    return out


HELPERS = re.compile(r"constexpr uint64_t kOmmAlign = 256;.*?constexpr uint64_t omm_bytes\([^\n]*\n", re.S)


def compiled_problems(cxx, scene):
    m = HELPERS.search(scene)
    if not m:
        return ["the helpers (kOmmAlign .. omm_bytes) were not found in vk_rt_scene.cpp"]
    code = "#include <cstdint>\n#include <cstdio>\n" + m.group(0) + r"""
int main() {
    // (arena: the start rounded, the states, the array after; pooled: the shader's reservation's own sums, mirrored)
    const uint32_t levels[] = {3, 4, 5};
    const uint64_t prims_list[] = {1, 2, 3, 7, 31, 32, 33, 63, 64, 65, 100, 255, 256, 257, 1000, 4097, 65536, 100003};
    const uint64_t fills[] = {0, 16, 24, 100, 255, 256, 257, 4096, 70000, 1234567};
    for (uint32_t level : levels)
        for (uint64_t prims : prims_list)
            for (uint64_t used : fills) {
                const uint32_t words = (1u << (2 * level)) / 32;
                const uint64_t start = omm_align(used), data = 0x10000000ull + start, tri = omm_triangles_at(data, prims, words);
                const uint64_t end = start + omm_bytes(prims, words);
                if (data % 256 || tri % 256 || end % 256 || tri < data + prims * words * 4 || 0x10000000ull + end < tri + prims * 8 ||
                    start < used) {
                    printf("arena %u %llu %llu\n", level, (unsigned long long)prims, (unsigned long long)used);
                    return 1;
                }
                // rt_scene_mesh.comp's reservation (uint arithmetic), pc.cap = words * 4 + 8
                const uint32_t tris = (uint32_t)prims, base = (uint32_t)used, cap = words * 4 + 8, vbytes = tris * 36u;
                const uint32_t states = (base + vbytes + 255u) & ~255u;
                const uint32_t sbytes = (tris * (cap - 8u) + 255u) & ~255u;
                const uint32_t send = (states + sbytes + tris * 8u + 255u) & ~255u;
                // rt_scene_omm.comp's array: data + ((tris * words * 4 + 255) & ~255); the CPU's: omm_triangles_at
                const uint64_t gpu_tri = (uint64_t)states + ((tris * words * 4u + 255u) & ~255u);
                if (omm_triangles_at(states, tris, words) != gpu_tri || states % 256 || gpu_tri % 256 ||
                    (uint64_t)send < gpu_tri + (uint64_t)tris * 8 || states < base + vbytes) {
                    printf("pool %u %llu %llu\n", level, (unsigned long long)prims, (unsigned long long)used);
                    return 1;
                }
            }
    printf("ok\n");
    return 0;
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        cpp, exe = Path(tmp) / "omm.cpp", Path(tmp) / "omm.exe"
        cpp.write_text(code, encoding="utf-8")
        r = subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)], capture_output=True, text=True)
        if r.returncode:
            return ["the helpers did not compile:\n" + r.stdout + r.stderr]
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode or r.stdout.strip() != "ok":
            return ["the layout is wrong for (level, triangles, fill): " + r.stdout.strip()]
    return []


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--cxx", default="g++")
    args = ap.parse_args()
    scene = SCENE.read_text(encoding="utf-8")
    texts = {MESH: MESH.read_text(encoding="utf-8"), OMM: OMM.read_text(encoding="utf-8")}
    failed = all_problems(scene, texts)
    for name, s, t in broken_variants(scene, texts):
        if not all_problems(s, t):
            failed.append("the broken variant '%s' was not caught" % name)
    failed += compiled_problems(args.cxx, scene)
    if failed:
        print("FAIL: test_rt_omm_layout\n  " + "\n  ".join(failed))
        return 1
    print("PASS: opacity micromaps at multiples of 256 (arena, holes, cuts, pooled mesh draws: CPU helpers and both shaders "
          "agree); MeshDraw's members fixed; build infos field by field; every build behind omm_build_ok; broken variants caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
