"""No global of the traced reflection lookup is left undefined in the game's modules (gpu/vk/shaders/rt_refl_lookup.frag,
gpu/vk/rt_refl_spirv.h).

rt_refl_spirv.h links everything of the compiled lookup but its main() into the game's lit fragment modules. glslang puts a
global's initializer in main() (an OpStore at its start), so a global declared with one is never set in the game's module:
`bool rt_refl_gem = false;` was read there undefined, and NVIDIA's optimizer made what it liked of the program around the
call. The cut-outs (foliage, bushes) drew white and the kept picture spread it over the whole lit scene (RX_VK_RT=8 at
castle-gate), even with the lookup returning at once. This checks, built and run with no game or GPU:

  - every build of the lookup that gpu/vk/shaders/recipes.toml makes compiles to a main() that only calls, and links into a
    small lit module (tests/test_rt_refl_quad_live.cpp), which spirv-val accepts;
  - the linker refuses a lookup whose main() does more (the same source with the initializer put back: caught);
  - rt_refl_main sets rt_refl_gem itself.

    python -I -B tests/test_rt_refl_lookup_main.py [--cxx g++] [--glslang glslangValidator] [--spirv-val spirv-val]
"""
import argparse
import subprocess
import tempfile
import tomllib
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--glslang", "{glslang}", "--spirv-val", "{spirv_val}"]
RUN_ALL_SKIP = {"windows": "needs glslang and spirv-val: checked on Linux"}

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "gpu" / "vk" / "shaders"
FRAG = SHADERS / "rt_refl_lookup.frag"
FIXED = "bool rt_refl_gem;"
BROKEN = "bool rt_refl_gem = false;"

# (a lit program in small: the specular lookup textureLod(cube, (r.x, r.y, -r.z), roughness * L[388]))
MODULE = """#version 460
layout(set = 0, binding = 0) uniform samplerCube env;
layout(set = 0, binding = 2, std140) uniform Light { float w[400]; } L;
layout(location = 0) in vec3 n_in;
layout(location = 2) in float rough;
layout(location = 0) out vec4 color;
void main() {
    const vec3 r = normalize(n_in);
    color = textureLod(env, vec3(r.x, r.y, -r.z), rough * L.w[388]);
}
"""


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

    frag = FRAG.read_text(encoding="utf-8")
    need(FIXED in frag and BROKEN not in frag, "rt_refl_lookup.frag: rt_refl_gem has an initializer again (lost in the link)")
    body = frag[frag.index("void rt_refl_main() {"):]
    need("rt_refl_gem = false;" in body[:body.index("}")], "rt_refl_main does not set rt_refl_gem itself")

    recipes = tomllib.loads((SHADERS / "recipes.toml").read_text(encoding="utf-8"))["builtin"]
    builds = [r.get("defines", []) for r in recipes if r.get("source") == "rt_refl_lookup.frag"]
    need(len(builds) >= 8, "recipes.toml: fewer lookup builds than the eight expected")

    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        exe = t / "link.exe"
        r = run([args.cxx, "-std=c++20", "-O1", str(ROOT / "tests" / "test_rt_refl_quad_live.cpp"), "-o", str(exe)])
        need(not r.returncode, "test_rt_refl_quad_live.cpp did not build:\n" + r.stdout)
        (t / "module.frag").write_text(MODULE, encoding="utf-8")
        r = run([args.glslang, "-V", "--target-env", "vulkan1.3", str(t / "module.frag"), "-o", str(t / "module.spv")])
        need(not r.returncode, "the small module did not compile:\n" + r.stdout)

        def link(source, defines, name):
            src = t / (name + ".frag")
            src.write_text(source, encoding="utf-8")
            spv = t / (name + ".spv")
            r = run([args.glslang, "-V", "--target-env", "vulkan1.3", "-I" + str(SHADERS), *("-D" + d for d in defines), str(src), "-o", str(spv)])
            need(not r.returncode, "rt_refl_lookup.frag %s did not compile:\n%s" % (" ".join(defines), r.stdout))
            out = t / (name + ".linked.spv")
            return run([str(exe), str(spv), str(t / "module.spv"), str(out)]), out

        for i, defines in enumerate(builds):
            r, out = link(frag, defines, "lookup%d" % i)
            need(r.stdout.split() == ["ok"], "the lookup (%s) did not link: %s" % (" ".join(defines), r.stdout))
            r = run([args.spirv_val, "--target-env", "vulkan1.3", "--scalar-block-layout", str(out)])
            need(not r.returncode, "spirv-val on the linked module (%s):\n%s" % (" ".join(defines), r.stdout))
        r, _ = link(frag.replace(FIXED, BROKEN), ["FULL"], "broken")
        need(r.returncode and "main() does more than call" in r.stdout,
             "a lookup whose main() sets a global was linked: " + r.stdout)
    print("ok")


if __name__ == "__main__":
    main()
