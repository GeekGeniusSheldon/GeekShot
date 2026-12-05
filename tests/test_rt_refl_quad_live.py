"""The traced reflections share rays only with live neighbours (gpu/vk/shaders/rt_refl_lookup.frag, gpu/vk/rt_refl_spirv.h).

rt_refl_lookup.frag's pixels share one ray a quad through quad swaps. A lane that left the program before the lookup is
inactive in them, and what a swap reads from it is undefined. The game's cut-outs (foliage, bushes, fences) do exactly
that: their alpha test is a demote and a return in main(), before the lighting calls the lookup. Their stale registers
could pass the neighbour tests, and a pixel would take garbage as its neighbour's answer. So a neighbour counts only when
the quad's ballot has its lane, and the linker carries the ballot into the game's modules. This checks:

  - the lookup takes the ballot of the live lanes and gates every neighbour (horizontal ^1, vertical ^2, diagonal ^3) by it;
  - the linker knows the ballot's two instructions and shares a built-in the module already has (its own
    gl_SubgroupInvocationID: an entry point may name one only once), built and run on a small module that, like the
    game's cut-outs, demotes and returns before its lookup; spirv-val checks what it makes;
  - vk_rt_refl.cpp asks the device for ballots in fragment shaders with the quads.

Each source check is run on broken copies too and must catch every one. No game, GPU or Vulkan.

    python -I -B tests/test_rt_refl_quad_live.py [--cxx g++] [--glslang glslangValidator] [--spirv-val spirv-val]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--glslang", "{glslang}", "--spirv-val", "{spirv_val}"]
RUN_ALL_SKIP = {"windows": "needs glslang and spirv-val: checked on Linux"}

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"
FRAG = VK / "shaders" / "rt_refl_lookup.frag"
LINK = VK / "rt_refl_spirv.h"
REFL = VK / "vk_rt_refl.cpp"

# (a lit program in small, as the game's cut-outs are: its alpha test demotes and returns before the specular lookup
# textureLod(cube, (r.x, r.y, -r.z), roughness * L[388]), and it reads gl_SubgroupInvocationID itself)
MODULE = """#version 460
#extension GL_EXT_demote_to_helper_invocation : require
#extension GL_KHR_shader_subgroup_basic : require
layout(set = 0, binding = 0) uniform samplerCube env;
layout(set = 0, binding = 1) uniform sampler2D albedo;
layout(set = 0, binding = 2, std140) uniform Light { float w[400]; } L;
layout(location = 0) in vec3 n_in;
layout(location = 1) in vec2 uv;
layout(location = 2) in float rough;
layout(location = 0) out vec4 color;
void main() {
    const vec4 a = texture(albedo, uv);
    if (a.a < 0.5) {
        demote;
        return;
    }
    color = vec4(float(gl_SubgroupInvocationID));
    const vec3 r = normalize(n_in);
    color += textureLod(env, vec3(r.x, r.y, -r.z), rough * L.w[388]);
}
"""


def blank(text):
    return re.sub(r"//[^\n]*|/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)


def problems(frag, link, refl):
    fc, lc, rc = blank(frag), blank(link), blank(refl)
    bad = []
    if "#extension GL_KHR_shader_subgroup_ballot : require" not in fc:
        bad.append("the lookup does not enable ballots")
    if "const uvec4 live = subgroupBallot(true);" not in fc or "const uint lane = gl_SubgroupInvocationID;" not in fc:
        bad.append("the lookup does not take the quad's live lanes")
    for side, xor in (("h", 1), ("v", 2), ("d", 3)):
        if not re.search(r"live_%s = subgroupBallotBitExtract\(live, lane \^ %du\)" % (side, xor), fc):
            bad.append("the %s neighbour's lane is not the lane ^ %d of the ballot" % (side, xor))
        if not re.search(r"\bok_%s = live_%s && " % (side, side), fc):
            bad.append("the %s neighbour is shared with without the ballot saying it is live" % side)
    swaps = fc.index("subgroupQuadSwapHorizontal(me)") if "subgroupQuadSwapHorizontal(me)" in fc else -1
    if swaps < 0 or "subgroupBallot(true)" not in fc[:swaps]:
        bad.append("the ballot is not taken before the swaps")
    if "op == 339 || op == 341" not in lc:
        bad.append("the linker does not know the ballot's instructions")
    if "if (count_ == 4 && a[2] == kBuiltIn) builtin_of[a[1]] = a[3];" not in lc or "id[a[2]] = mine->second, shared[a[2]] = 1;" not in lc:
        bad.append("the linker does not share a built-in the module has")
    if "VK_SUBGROUP_FEATURE_BALLOT_BIT" not in rc:
        bad.append("vk_rt_refl.cpp does not ask the device for ballots")
    return bad


def broken(frag, link, refl):
    """Copies with one thing undone each: every one must be caught"""
    yield "no ballot extension", frag.replace("#extension GL_KHR_shader_subgroup_ballot : require", ""), link, refl
    yield "no live gate (h)", frag.replace("ok_h = live_h && ", "ok_h = "), link, refl
    yield "no live gate (d)", frag.replace("ok_d = live_d && ", "ok_d = "), link, refl
    yield "a wrong lane", frag.replace("lane ^ 2u", "lane ^ 1u"), link, refl
    yield "the linker without the ballot", frag, link.replace("op == 339 || op == 341", "op == 341"), refl
    yield "the linker without shared built-ins", frag, link.replace("id[a[2]] = mine->second, shared[a[2]] = 1;", ""), refl
    yield "no device check", frag, link, refl.replace("VK_SUBGROUP_FEATURE_BALLOT_BIT", "VK_SUBGROUP_FEATURE_QUAD_BIT")


def need(ok, text):
    if not ok:
        raise SystemExit(text)


def run(cmd):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--glslang", default="glslangValidator")
    parser.add_argument("--spirv-val", default="spirv-val")
    args = parser.parse_args()

    frag, link, refl = (p.read_text(encoding="utf-8") for p in (FRAG, LINK, REFL))
    bad = problems(frag, link, refl)
    need(not bad, "\n".join(bad))
    for what, f, l, r in broken(frag, link, refl):
        need(problems(f, l, r), "a broken copy passed: " + what)

    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        exe = t / "test_rt_refl_quad_live.exe"
        r = run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-O1", str(ROOT / "tests" / "test_rt_refl_quad_live.cpp"), "-o", str(exe)])
        need(not r.returncode, "test_rt_refl_quad_live.cpp did not build:\n" + r.stdout)
        (t / "module.frag").write_text(MODULE, encoding="utf-8")
        r = run([args.glslang, "-V", "--target-env", "vulkan1.3", str(t / "module.frag"), "-o", str(t / "module.spv")])
        need(not r.returncode, "the small module did not compile:\n" + r.stdout)
        # (the lookup's builds as gpu/vk/shaders/recipes.toml makes them: the full one and the ALPHA one)
        for defines in (["-DFULL"], ["-DALPHA"]):
            name = "lookup" + "".join(d[2:].lower() for d in defines)
            r = run([args.glslang, "-V", "--target-env", "vulkan1.3", *defines, str(FRAG), "-o", str(t / (name + ".spv"))])
            need(not r.returncode, "rt_refl_lookup.frag %s did not compile:\n%s" % (" ".join(defines), r.stdout))
            out = t / (name + ".linked.spv")
            r = run([str(exe), str(t / (name + ".spv")), str(t / "module.spv"), str(out)])
            need(not r.returncode and r.stdout.split() == ["ok"], "the linker (%s): %s" % (" ".join(defines), r.stdout))
            r = run([args.spirv_val, "--target-env", "vulkan1.3", "--scalar-block-layout", str(out)])
            need(not r.returncode, "spirv-val on the linked module (%s):\n%s" % (" ".join(defines), r.stdout))
            words = out.read_bytes()
            ops = [int.from_bytes(words[i:i + 4], "little") for i in range(20, len(words), 4)]
            at, seen, builtins = 0, set(), 0
            while at < len(ops):
                count, op = ops[at] >> 16, ops[at] & 0xffff
                need(count, "a broken instruction in the linked module")
                seen.add(op)
                # (OpDecorate <id> BuiltIn SubgroupLocalInvocationId: one variable of it, the module's own)
                if op == 71 and count == 4 and ops[at + 2] == 11 and ops[at + 3] == 41:
                    builtins += 1
                at += count
            need(339 in seen and 341 in seen, "the linked module has no ballot (%s)" % " ".join(defines))
            need(builtins == 1, "the linked module has %d gl_SubgroupInvocationID variables, not 1 (%s)" % (builtins, " ".join(defines)))
    print("ok")


if __name__ == "__main__":
    main()
