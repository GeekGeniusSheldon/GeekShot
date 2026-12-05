"""The lantern lights' highlight on glossy surfaces (gpu/vk/shaders/rt_refl_lookup.frag rt_refl_highlight and rt_refl_lamps, rt_refl_spirv.h, vk_rt_refl.cpp, vk_rt_lights.cpp): the lookup is
compiled in all eight builds and spirv-val'd; then LINKED, as the game's lit programs are patched, into a small module that has the shape of the game's specular lookup (a cube's textureLod
at roughness * the light block's word 388), the result validated again and checked for the lights' grid at binding 8 of the set the patch was given; and, read from the sources, that the frame block
has the lamp words, the set has the ninth binding and the pool the buffer, that the highlight is behind the lantern row and the reflections and its switch, that a gem's lookup has none, and that the
shader's lobe is rt_lights_policy.h's. A link that fails is every program's reflections off, so it is checked here. Needs glslang, spirv-val and a C++ compiler.

python -I -B tests/test_rt_refl_lamps.py --cxx g++ --glslang glslangValidator --spirv-val spirv-val
"""
import argparse
import re
import struct
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--glslang", "{glslang}", "--spirv-val", "{spirv_val}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

LIT = """#version 450
layout(set = 0, binding = 1) uniform samplerCube env;
layout(set = 0, binding = 2, std140) uniform Light { float L[1100]; } lb;
layout(location = 0) in vec3 dir;
layout(location = 1) in float rough;
layout(location = 0) out vec4 outc;
void main() {
    vec4 s = textureLod(env, vec3(dir.x, dir.y, -dir.z), rough * lb.L[388]);
    outc = vec4(s.rgb * pow(s.a, 2.0) * 3.0, 1.0);
}
"""

LINK = """#include <cstdio>
#include <cstdlib>
#include <vector>
#include "rt_refl_spirv.h"
static std::vector<uint32_t> load(const char* p) {
    std::vector<uint32_t> w; FILE* f = fopen(p, "rb"); if (!f) return w;
    uint32_t x; while (fread(&x, 4, 1, f) == 1) w.push_back(x); fclose(f); return w;
}
int main(int argc, char** argv) {
    if (argc < 5) return 2;
    const auto look = load(argv[1]), in = load(argv[2]);
    rt_refl_spirv::Lookup lk(look.data(), look.size(), argc > 5);
    if (!lk.ok) return printf("lookup: %s\\n", lk.why), 1;
    std::vector<uint32_t> out; const char* why = "";
    if (!rt_refl_spirv::patch(in, out, lk, (uint32_t)atoi(argv[4]), &why)) return printf("patch: %s\\n", why), 1;
    FILE* f = fopen(argv[3], "wb"); fwrite(out.data(), 4, out.size(), f); fclose(f);
    printf("ok\\n");
}
"""

# (the builds gpu/vk/shaders/recipes.toml makes of the lookup: its defines)
BUILDS = [("rt_refl_lookup_frag", ("FULL",)), ("rt_refl_lookup_views_frag", ("FULL", "VIEWS")), ("rt_refl_lookup_basic_frag", ()), ("rt_refl_lookup_basic_views_frag", ("VIEWS",)),
          ("rt_refl_lookup_alpha_frag", ("ALPHA",)), ("rt_refl_lookup_alpha_views_frag", ("ALPHA", "VIEWS")), ("rt_refl_lookup_alpha_fetch_frag", ("ALPHA", "FETCH")),
          ("rt_refl_lookup_alpha_fetch_views_frag", ("ALPHA", "FETCH", "VIEWS"))]


def need(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def run(cmd, what):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    need(not r.returncode, what + ":\n" + r.stdout)
    return r.stdout


def words(path):
    data = Path(path).read_bytes()
    return struct.unpack("<%dI" % (len(data) // 4), data)


def decorations(w, set_number):
    """(set, binding) of every variable decorated in the module, and the ids that have them"""
    sets, bindings = {}, {}
    at = 5
    while at < len(w):
        n, op = w[at] >> 16, w[at] & 0xffff
        if op == 71 and n == 4 and w[at + 2] == 34:
            sets[w[at + 1]] = w[at + 3]
        if op == 71 and n == 4 and w[at + 2] == 33:
            bindings[w[at + 1]] = w[at + 3]
        at += n
    return sorted((sets[i], bindings[i]) for i in sets if i in bindings)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--glslang", default="glslangValidator")
    parser.add_argument("--spirv-val", default="spirv-val")
    args = parser.parse_args()
    frag_dir = VK / "shaders"
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / "lit.frag").write_text(LIT)
        (tmp / "link.cpp").write_text(LINK)
        run([args.glslang, "-V", "--quiet", "--target-env", "vulkan1.3", "-S", "frag", str(tmp / "lit.frag"), "-o", str(tmp / "lit.spv")], "the stand-in lit module did not compile")
        run([args.cxx, "-std=c++20", "-I" + str(VK), str(tmp / "link.cpp"), "-o", str(tmp / "link")], "the link harness did not build")
        for name, defines in BUILDS:
            spv = tmp / (name + ".spv")
            run([args.glslang, "-V", "--quiet", "--target-env", "vulkan1.3", "-S", "frag", "-I" + str(frag_dir), *("-D" + d for d in defines), str(frag_dir / "rt_refl_lookup.frag"), "-o", str(spv)],
                name + " did not compile")
            run([args.spirv_val, "--target-env", "vulkan1.3", str(spv)], name + " does not validate")
            for set_number in (1, 2, 3):   # (the free set of the program: 1, or 2 where global illumination's term took 1)
                out = tmp / ("%s_%d.spv" % (name, set_number))
                said = run([str(tmp / "link"), str(spv), str(tmp / "lit.spv"), str(out), str(set_number)] + (["early"] if "VIEWS" in defines else []), name + " did not link into a lit module")
                need("ok" in said.split(), name + " link: " + said)
                run([args.spirv_val, "--target-env", "vulkan1.3", str(out)], name + " linked into a lit module does not validate")
                found = decorations(words(out), set_number)
                need((set_number, 8) in found, "%s linked at set %d has no binding 8 (the lantern lights' grid): %s" % (name, set_number, found))
                need((set_number, 0) in found and (set_number, 1) in found and (set_number, 4) in found, name + ": the lookup's other bindings are not in the set")
                need(all(b <= 8 for s, b in found if s == set_number), name + ": a binding past the set's ninth")
            # (and the sheen's gem lookup: the frag's own main calls both, so it is in the module; checked by the build above)

    frag = (frag_dir / "rt_refl_lookup.frag").read_text(encoding="utf-8")
    refl = (VK / "vk_rt_refl.cpp").read_text(encoding="utf-8")
    link = (VK / "rt_refl_spirv.h").read_text(encoding="utf-8")
    lights = (VK / "rt_lights_policy.h").read_text(encoding="utf-8")
    cpp_lights = (VK / "vk_rt_lights.cpp").read_text(encoding="utf-8")
    switches = (VK / "switches.def").read_text(encoding="utf-8")

    # 1. the set: nine bindings, the ninth the grid, in the layout, the writes and the pool
    need("kBindings = 9;" in link, "rt_refl_spirv.h: nine bindings")
    need("layout(set = 7, binding = 8" in (frag_dir / "rt_lights.glsl").read_text(encoding="utf-8") or ("#define RT_LIGHTS_SET 7" in frag and "#define RT_GRID_BINDING 8" in frag), "the grid is not at set 7, binding 8")
    need("{8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, f, nullptr}" in refl and "w[8].pBufferInfo = &lights" in refl and "{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * sets}" in refl,
         "vk_rt_refl.cpp: the layout, the write and the pool have no ninth binding")
    need("VkBuffer lights = VK_NULL_HANDLE;" in refl and "n.lights = lamp_grid(cmd);" in refl, "the set's named buffers have no grid")

    # 2. when it is on: the lantern row with global illumination (rt_di::active), the grid has a light, the switch is not 0; the frame says so in lamp[0]
    at = refl.index("VkBuffer lamp_grid(VkCommandBuffer cmd) {")
    body = refl[at:at + 1600]
    need('getenv("RX_VK_RT_LANTERN_SPEC")' in body and "rt_di::active(mode())" in body and "emitters::in_grid() > 0" in body and "lights::grid(cmd)" in body, "lamp_grid: the switch, the row, a light, the grid")
    need("fb.lamp[0] = n.lights ? kLampGain : 0.0f" in refl and "float lamp[4];" in refl and "vec4 lamp;" in frag, "the frame block's lamp words")
    need("RX_VK_RT_LANTERN_SPEC" in switches and "SW(RX_VK_RT_LANTERN_SPEC, kill, bool" in switches, "the switch has no row in switches.def")
    need("constexpr float kLampGain = 1.0f, kLampMost = 64.0f, kLampBlocked = 1.0f;" in refl and "constexpr int kLampRays = 3;" in refl, "the highlight's numbers")
    need("#include \"vk_rt_lights.h\"" in refl and "#include \"vk_rt_emitters.h\"" in refl and "#include \"rt_di_policy.h\"" in refl, "vk_rt_refl.cpp's includes")

    # 3. the shader: off when the frame says so, not for a gem, scaled by the decode, bounded; its lobe is rt_lights_policy.h lobe
    need("if (rf.eye.w == 0.0 || !(rf.lamp.x > 0.0)) return;" in frag, "the highlight runs where the frame says none")
    need("if (!rt_refl_gem) rt_refl_lamps();" in frag and "rt_refl_gem = true;\n    rt_refl_run();\n    rt_refl_gem = false;" in frag, "a gem's lookup gets the highlight")
    need("rt_refl_out.rgb += min(add / scale, vec3(rf.lamp.y));" in frag and "const float scale = s * pow(abs(rt_refl_out.a), rf.decode.y);" in frag, "the addition is not brought to the decode's scale and bounded")
    need("rayQueryInitializeEXT(q, rt_refl_tlas, RAYS | gl_RayFlagsTerminateOnFirstHitEXT, uint(rf.flags.y), p, start, to_light, end);" in frag and "if (rays >= int(rf.lamp.w)) continue;" in frag,
         "the shadow rays")
    for text in ("const float a = max(rough * rough, 0.02);", "const float w = clamp(a + 0.5 * size / max(d, 0.001), a, 1.0);", "const float c2 = clamp(0.5 * (1.0 + rl), 0.0, 1.0), w2 = w * w;",
                 "const float k = c2 * (w2 - 1.0) + 1.0;", "const float lobe = 0.25 * (w2 / (3.14159265 * k * k)) * (a / w) * (a / w);"):
        need(text in frag, "the shader's lobe is not the policy's: " + text)
    need("constexpr float kAlphaMin = 0.02f;" in lights and "0.25f * D * (a / w) * (a / w)" in lights and "const float D = w2 / (3.14159265f * k * k);" in lights, "rt_lights_policy.h lobe")
    need("vec3 radiance = e * (3.14159265 * lobe * smoothstep(-0.05, 0.1, nl));" in frag, "the irradiance is not pi times the colour's attenuation times the lobe")

    # 4. the grid is current for the lookup: the upload is by the layout
    need("rt_grid::kLightWords" in cpp_lights, "the lights' upload does not use the record's size")
    print("PASS rt refl lamps: the lookup compiles and validates in all eight builds, links into a lit module at sets 1 to 3 with the grid at binding 8 and validates, and the frame, the set, the switch and the lobe are as stated")


if __name__ == "__main__":
    main()
