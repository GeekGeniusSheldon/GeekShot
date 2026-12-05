"""The ray tracing scene's alpha test in the rays (gpu/vk/rt_hit_math.h, vk_rt_hit.cpp, shaders/rt_alpha.glsl): the barycentric-to-micro-triangle
lookup proven by exhaustion (tests/test_rt_hit.cpp, built and run), the GLSL copy of it against the C++ one (the same constants and lines), the
record's layout, that the ALPHA shaders' bindings agree with the C++ side, that every shader still builds as it was without ALPHA (the
plain macros), that nothing runs without RX_VK_RT_ALPHA, and that the switch is documented. No game, GPU or Vulkan.

python -I -B tests/test_rt_hit.py [--cxx g++]
"""
import argparse
import tomllib
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def need(ok, text):
    if not ok:
        raise SystemExit(text)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()

    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "test_rt_hit.exe"
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O1", str(ROOT / "tests" / "test_rt_hit.cpp"), "-o", str(exe)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "test_rt_hit.cpp did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "test_rt_hit.cpp failed:\n" + r.stderr + r.stdout)
    out = r.stdout
    need("size Rec 16" in out, "the record is not 16 bytes")
    cap = int(re.search(r"cap (\d+)", out).group(1))

    glsl = (VK / "shaders" / "rt_alpha.glsl").read_text(encoding="utf-8")
    math = (VK / "rt_hit_math.h").read_text(encoding="utf-8")
    # the GLSL lookup is the C++ one: the digit table's constants and the lines of the loop
    for const in ("0x800f0205u", "0x5020f008u"):
        need(const in glsl and const in math, "rt_alpha.glsl and rt_hit_math.h do not share the digit table %s" % const)
    for line in ("const uint iw = n - 1u - cx - cy - (up ? 0u : 1u);", "fxh ^= d & 1u;", "fyh ^= (d & ~(d >> 1)) & 1u;",
                 "index |= d << (2 * k);", "cx = min(cx, n - 1u - cy);",
                 "const uint sel = fxh | (fyh << 1) | (((cx >> k) & 1u) << 2) | (((cy >> k) & 1u) << 3) | (((iw >> k) & 1u) << 4);"):
        need(line in glsl, "rt_alpha.glsl: the lookup's line is missing or changed: " + line)
    need(re.search(r"kAlphaCap = %du;" % cap, glsl), "rt_alpha.glsl's candidate cap is not the C++ one (%d)" % cap)
    need("rt_alpha_table.rec.length()" in glsl, "no length check on the table")
    need("rt_alpha_bits.w.length()" in glsl and "prim >= r.z" in glsl, "rt_alpha.glsl does not bound its reads")

    # every ray loop confirms or passes over each candidate, once per Proceed
    need("rayQueryProceedEXT(q);) {" in glsl and "rayQueryConfirmIntersectionEXT(q)" in glsl, "the candidate loop is not a Proceed loop")

    # the shaders: the bindings declared under ALPHA, the plain macros otherwise, no other loop left
    shaders = {"rt_ao_trace.comp": (6, 7), "rt_gi_trace.comp": (9, 10), "rt_scene_debug.comp": (5, 6), "rt_refl_lookup.frag": (6, 7)}
    for name, (table, bits) in shaders.items():
        text = (VK / "shaders" / name).read_text(encoding="utf-8")
        need("binding = %d, std430) readonly buffer AlphaTable { uvec4 rec[]; } rt_alpha_table;" % table in text, name + ": the table's binding")
        need("binding = %d, std430) readonly buffer AlphaBits { uint w[]; } rt_alpha_bits;" % bits in text, name + ": the bits' binding")
        need("#define RT_PROCEED(q) while (rayQueryProceedEXT(q)) {}" in text and "#define RT_FLAGS(flags) (flags)" in text, name + ": the plain macros")
        need("while (rayQueryProceedEXT(" not in text.replace("#define RT_PROCEED(q) while (rayQueryProceedEXT(q)) {}", ""), name + ": a loop that takes no candidate")
    need("set = 7, binding = 6" in (VK / "shaders" / "rt_refl_lookup.frag").read_text(encoding="utf-8"), "the lookup's set")
    need("kBindings = 9;" in (VK / "rt_refl_spirv.h").read_text(encoding="utf-8"), "rt_refl_spirv.h: the lookup's set has 9 bindings")
    # the 10 headers (9 variants and the cards' coordinate hash) are made from gpu/vk/shaders/recipes.toml (its builtin list): nothing is checked in
    builtin = {b["name"]: b for b in tomllib.loads((ROOT / "gpu" / "vk" / "shaders" / "recipes.toml").read_text(encoding="utf-8"))["builtin"]}
    for f in ("rt_ao_trace_rq_alpha_comp", "rt_hit_uvhash_comp", "rt_gi_trace_alpha_comp", "rt_gi_trace_alpha_fetch_comp",
              "rt_scene_debug_alpha_comp", "rt_scene_debug_alpha_fetch_comp", "rt_refl_lookup_alpha_frag",
              "rt_refl_lookup_alpha_views_frag", "rt_refl_lookup_alpha_fetch_frag", "rt_refl_lookup_alpha_fetch_views_frag"):
        need(f in builtin, "gpu/vk/shaders/recipes.toml does not make %s_spv.h" % f)

    # nothing without the switch
    hit = (VK / "vk_rt_hit.cpp").read_text(encoding="utf-8")
    need('env_int("RX_VK_RT_ALPHA", 1, 0, 1)' in hit, "RX_VK_RT_ALPHA is not on by default (it applies only where the device has no opacity micromaps: scene_alpha)")
    scene = (VK / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    need("bool scene_alpha() { return scene_supported() && !omm_ok && dev.null_descriptor && dev.push_descriptor && hit::wanted(); }" in scene,
         "scene_alpha() is not behind the switch and a device with no micromaps")
    need("if (n.mask != kCutout || !scene_alpha()) return {};" in scene, "cut_bits runs without the switch")
    need("if (!n.c.format || n.c.format == kHoles || (n.skinned && !skinned_bits()) || n.terrain) return {};" in scene, "cut_bits: the draws that have no bits")
    # skinned cut-outs: noted and baked behind the switch (default on), their bits placed at the three places a skinned instance is placed at
    need("bool skinned_bits() { return scene_alpha(); }" in scene, "skinned_bits is not behind scene_alpha()")
    need("if (cutout && (!n.skinned || skinned_bits())) cut_note(s, p, n.c);" in scene, "a skinned cut-out is not noted for its bits")
    need(scene.count("cut_bits(") == 5, "cut_bits is called at its definition and four places (static, remembered, skinned, a skinned object kept)")
    need("hit::tally(in.mask, alpha, why);" in scene and scene.count("hit::tally(in.mask, e.alpha, e.alpha_why);") == 2, "the census's tallies")
    need("e.alpha_why = hit::Why::kPooled;" in scene, "the static shadow map's mesh draws are not named in the census")
    need("mb.level = hit::mesh_level()" in scene and "mb.level = mesh_omm_level()" not in scene, "the mesh cards' bits are not baked at their own level")
    need("if (scene_alpha()) hit::begin(frame);" in scene, "begin is not behind scene_alpha()")
    need(scene.count("hit::flush(cmd, count);") == 2 and scene.count("FORCE_NO_OPAQUE_BIT_KHR") == 3 and scene.count("hit::place(") == 3, "the scene's hooks")
    # an instance is not opaque only when place() kept its record: the table never holds fewer records than the instances that have bits
    need(scene.count("(bits ? VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR") == 3 and scene.count("const bool bits = hit::place(static_cast<uint32_t>(instances.size()),") == 3,
         "an instance is made not opaque without place() keeping its record")
    place = re.search(r"bool place\(uint32_t instance, const Region& r\) \{(.*?)\n\}", hit, re.S)
    need(place and "if (!S.ready || (instance >= S.table_capacity && !grow_table(S, instance + 1))) return false;\n    rt_hit::set_record(" in place.group(1),
         "place() keeps a record the instances' table cannot hold")
    need("instances = std::min(instances, S.table_capacity);" in hit, "flush writes records past the instances' table")
    need("if (!S.census.load(std::memory_order_relaxed)) return;" in hit, "tally locks with the census off")
    # the levels and the census: the cut-outs' level 4 (5 for a small draw), the mesh cards' 5, the census only with RX_VK_RT_LOG
    need("constexpr uint32_t kLevel = 4;" in hit and "constexpr uint32_t kMeshLevel = 5;" in hit, "the bits' levels are not 4 and 5")
    need("S.census = log_on();" in hit, "the census is not behind RX_VK_RT_LOG")
    need("if (S.census) S.cls[" in hit, "the census counts without its switch")
    need("pick_level(kLevel, prims," in hit, "the cut-outs' level is not picked by the draw")
    need("j.push.level = e.region.level" in hit, "the bake is not at the range's own level")
    need("mp.header = 8 | m.region.level << 16" in hit, "the mesh bake is not at the range's own level")
    need("while (at == rt_hit::Arena::kNone && made > rt_hit::kMinLevel)" in hit, "a mesh draw's bits do not fall back to a coarser level when the arena is full")
    need("constexpr uint32_t kArenaMb = 128;" in hit, "the arena's size")
    # a mesh draw's bits are kept: the GPU hashes the cards' coordinates and orders the bake (indirect, no groups when they are the same) or none
    uvhash = (VK / "shaders" / "rt_hit_uvhash.comp").read_text(encoding="utf-8")
    need("s.w[8] = 0u, s.w[9] = 1u, s.w[10] = 1u" in uvhash and "s.w[8] = groups" in uvhash, "rt_hit_uvhash.comp: the bake's groups are none when the hashes are the same, all when not")
    need("pc.force == 0u && s.w[3] == 1u && s.w[0] == sum && s.w[1] == x && s.w[2] == n" in uvhash, "rt_hit_uvhash.comp: the comparison (hashes, corner count, forced)")
    need("mix(0x1234567u, t)" in uvhash, "rt_hit_uvhash.comp: the hash does not take the triangle's number")
    need("static_assert(sizeof(HashPush) == 40" in hit and "uint pad;" in uvhash and "uint force;" in uvhash, "the hash's push constants")
    need("vkCmdDispatchIndirect(cmd, S.state, static_cast<uint64_t>(m.slot) * kStateBytes + kStateGroups * 4)" in hit, "the bake is not ordered by the hash's decision")
    need("const bool force = frame >= m.force_at || m.view != b.alpha || m.texture != b.texture || m.pack != b.pack || m.threshold != b.threshold ||\n"
         "                       m.shape != b.shape;" in hit, "what forces a bake whatever the hashes (another texture by creation number, a pack's pixels)")
    need("rt_hit::churning(m.win_baked, m.win_runs)" in hit and "std::min<uint32_t>(b.level, 4)" in hit, "the churning draws' cheaper level")
    includes = re.findall(r'#include "([^"]+)"', hit)
    need(includes[-1] == "vk_work.h", "vk_rt_hit.cpp: vk_work.h is not the last include")

    docs = (ROOT / "docs" / "dev" / "reference" / "ray-tracing.md").read_text(encoding="utf-8")
    for name in ("RX_VK_RT_ALPHA",):
        need("`%s" % name in docs, "docs/dev/reference/ray-tracing.md does not list %s" % name)
    print("PASS rt hit: the bird curve's inverse by exhaustion (levels 3-5), the shader's copy, the record, the bindings, the plain builds, nothing without RX_VK_RT_ALPHA")


if __name__ == "__main__":
    main()
