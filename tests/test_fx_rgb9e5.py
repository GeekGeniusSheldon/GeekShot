"""The screen effects before the upscale on the input the game keeps as RGB9E5 bits (gpu/vk/vk_effects.cpp, shaders/fx_load.comp,
shaders/fx_store.comp; docs/modding/gfx.md "Where it runs").

With the Vanilla tone map the game packs its square-root scene into the B10G11R11 image's storage as RGB9E5 bits, and its
upscale network samples them as RGB9E5 (host/scene_format.h). The effects refused that input ("its bits are RGB9E5 at this
Render resolution"), so `beforeUpscale`, and the scene's depth that is offered only there, ran almost nowhere. They now read
it through an RGB9E5 view and pack it again through an R32UI view of the same image, squared into full floats between.

tests/fx_rgb9e5_test.cpp compiles the real functions, cut out here: vk_effects.cpp's not_drawable (which inputs the effects
take), vk_texture.cpp's texture_sampled_moves_rgb (the swizzle texture_view samples with, RX_VK_9E5_SWAP's too: run a
second time with "swap"), and fx_load.comp's to_linear with fx_store.comp's from_linear and pack_rgb9e5 (the whole copy in
and out keeps every code it is given, the darkest too; the packing is the Vulkan specification's, ties included). On main
it runs not_drawable's old form and fails for the refusal. The source checks hold what needs a GPU: the packed input
taken before the upscale only, through the texture's own RGB9E5 view sampled only and R32UI view stored only, its store
made at its first use, and the images before the upscale and their effects' pipelines in full floats where the GPU has them.
python -I -B tests/test_fx_rgb9e5.py [--cxx COMPILER]   (default: $CXX, else g++, else clang++; a command with flags too)
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from compiler_command import compiler_command, parse_compiler  # noqa: E402
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx_command}"]

ROOT = Path(__file__).resolve().parents[1]


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def check_wiring(problems):
    def check(ok, what):
        if not ok:
            problems.append(what)

    fx = read("gpu/vk/vk_effects.cpp")
    if "bool packed_e5(" not in fx:
        problems.append("vk_effects.cpp has no packed_e5: the RGB9E5 input is never read or written back")
        return
    recipes = read("gpu/vk/shaders/recipes.toml")
    check('{ name = "fx_store_e5_comp", source = "fx_store.comp", target = "vulkan1.2", defines = ["FX_RGB9E5"] }' in recipes,
          "recipes.toml does not build fx_store.comp with FX_RGB9E5")
    check('{ name = "fx_load32_comp", source = "fx_load.comp", target = "vulkan1.2", defines = ["FX_LOAD32"] }' in recipes,
          "recipes.toml does not build fx_load.comp with FX_LOAD32 (into full floats)")
    shared = block(fx, "bool make_shared(State& s) {")
    check("FX_STORE_E5_COMP_SPV" not in shared,
          "the RGB9E5 store is made in the shared setup: its failure would stop every screen effect, the output effects too")
    ready = block(fx, "void e5_ready(State& s) {")
    check("make_compute(s, BUILTIN_SPV(FX_STORE_E5_COMP_SPV), true, s.store_e5)" in ready,
          "the RGB9E5 store is not made at its first use with the square root (kRoot): the upscale's input is square-root encoded")
    check("make_compute(s, BUILTIN_SPV(FX_LOAD32_COMP_SPV), true, s.load_square32)" in shared and
          "s.before = VK_FORMAT_R32G32B32A32_SFLOAT;" in shared,
          "the images before the upscale are not taken in full floats where the GPU has them")
    make = block(fx, "bool make_effect(")
    check("ef.e.point == MKWVK_FX_BEFORE_UPSCALE ? s.before : VK_FORMAT_R16G16B16A16_SFLOAT" in make,
          "an effect before the upscale is not drawn in the format of that point's images")
    run = block(fx, "bool run_effects(State& s, VkCommandBuffer cmd, int point, const std::vector<Effect*>& run, Texture* target,\n"
                    "                 VkFormat view_format, bool swizzled) {")
    check("if (point == MKWVK_FX_BEFORE_UPSCALE && packed_e5(target, view_format) && s.before == VK_FORMAT_R32G32B32A32_SFLOAT) e5_ready(s);" in run,
          "run_effects does not make the RGB9E5 store before it judges the input")
    check("const bool e5 = !why && point == MKWVK_FX_BEFORE_UPSCALE && packed_e5(target, view_format);" in run,
          "run_effects takes the packed input at another point than before the upscale")
    check("texture_level0_view(target, VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, VK_IMAGE_USAGE_SAMPLED_BIT)" in run and
          "texture_level0_view(target, VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_STORAGE_BIT)" in run,
          "run_effects does not take the texture's own RGB9E5 view sampled only and R32UI view stored only (retried after a "
          "failed allocation, gone with the texture)")
    check("copy_pass(cmd, s, e5 ? s.store_e5 : s.store[rgba][root], s.img[c][at].view, store_view, w, h);" in run,
          "run_effects does not write the packed input back with the RGB9E5 store")
    check("const VkFormat format = c == 0 ? s.before : VK_FORMAT_R16G16B16A16_SFLOAT;" in run and
          "s.before == VK_FORMAT_R32G32B32A32_SFLOAT ? s.load_square32 : s.load_square" in run,
          "the images before the upscale are not made and loaded in that point's format")
    tex = read("gpu/vk/vk_texture.cpp")
    level0 = block(tex, "VkImageView texture_level0_view(Texture* tex, VkFormat format, VkImageUsageFlags usage) {")
    check("cached_image_view(tex, key," in level0 and "make_view(tex, VK_IMAGE_VIEW_TYPE_2D, format" in level0,
          "texture_level0_view is not the texture's cached view (made again after a failed allocation)")
    view = block(tex, "VkImageView texture_view(Texture* tex, const nvn_tex* t, const nvn_view* v, VkImageViewType type, ViewUse use,")
    check("sampled_swizzle(*tex, nf, t, v, sw, pack_sw);" in view,
          "texture_view does not take its swizzle from sampled_swizzle, the one texture_sampled_moves_rgb asks")
    draw = read("gpu/vk/vk_draw.cpp")
    check("*scene_swizzled = known_view && texture_sampled_moves_rgb(in, &t, hv ? &v : nullptr);" in draw,
          "upscale_picture does not ask texture_view's own swizzle whether the upscale's view moves the channels")
    check("const bool fx_on = fx_any();" in draw and
          "&sharpen_only,\n                                             fx_on ? &scene_swizzled : nullptr);" in draw,
          "the dispatch asks for the swizzle of the upscale's view with no effect on (Sharpness, frame generation, ReShade "
          "and the world layer take the picture without it)")
    check("picture && !sharpen_only && fx_on && fx_run(cmd, MKWVK_FX_BEFORE_UPSCALE, scene_in, scene_format, scene_swizzled)" in draw,
          "the effects before the upscale are not called on the same look at fx_any that asked for the swizzle (an effect "
          "switched on between two looks would be drawn over a moved view as if it kept the channels)")
    check("fx_run(cmd, MKWVK_FX_BEFORE_UPSCALE, scene_in, scene_format, scene_swizzled)" in draw,
          "vk_draw.cpp does not tell fx_run whether the upscale's view of its input moves the channels")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", help="the C++ compiler (a command with flags too); default $CXX, else g++, else clang++")
    a = p.parse_args()
    cxx = parse_compiler(a.cxx) if a.cxx else compiler_command("CXX", "g++", "clang++")
    if not cxx or not cxx[0]:
        raise SystemExit("FAIL: no C++ compiler (--cxx, CXX, g++ or clang++)")
    problems = []
    check_wiring(problems)
    fx = read("gpu/vk/vk_effects.cpp")
    tex = read("gpu/vk/vk_texture.cpp")
    load = read("gpu/vk/shaders/fx_load.comp")
    store = read("gpu/vk/shaders/fx_store.comp")
    old = "const char* not_drawable(const Texture* t, VkFormat view_format) {" in fx
    cut = [block(fx, "const char* not_drawable(")] if old else [block(fx, "bool packed_e5("), block(fx, "const char* not_drawable(")]
    defines = ["-DCUT_OLD"] if old else []
    if "bool texture_sampled_moves_rgb(" in tex:
        cut += [block(tex, "void sampled_swizzle("), block(tex, "bool texture_sampled_moves_rgb(")]
        defines.append("-DHAVE_MOVES")
    glsl = []
    if "uint pack_rgb9e5(vec3 c) {" in store and "vec3 to_linear(vec3 c) {" in load:
        glsl = [block(load, "vec3 to_linear(vec3 c) {"), block(store, "vec3 from_linear(vec3 c) {"),
                block(store, "uint round_half_up(float x) {"), block(store, "uint pack_rgb9e5(vec3 c) {")]
        defines += ["-DHAVE_PACK", "-DFX_RGB9E5"]   # (fx_store.comp's variant for the RGB9E5 input)
    # (NVN's formats and swizzles from gpu/render/nvn_api.h as plain unsigned constants: its enums, mixed with the
    # unsigned swizzles in a conditional, are a -Wextra warning to g++)
    nvn = re.findall(r"^\s*(NVN_(?:FORMAT|TEXTURE_SWIZZLE)_\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)\s*,", read("gpu/render/nvn_api.h"), re.M)
    consts = "".join("constexpr unsigned %s = %s;\n" % (name, value) for name, value in nvn if not name.endswith("_LARGE"))
    with tempfile.TemporaryDirectory(prefix="fx-rgb9e5-") as folder:
        folder = Path(folder)
        (folder / "fx_rgb9e5_nvn.inc").write_text(consts, encoding="utf-8")
        (folder / "fx_rgb9e5_cut.inc").write_text("\n".join(cut) + "\n", encoding="utf-8")
        # (GLSL's literals with a point are floats, C++'s doubles: suffixed with f, so x + 0.5 rounds in floats here as on
        # the GPU)
        text = re.sub(r"(?<![\w.])(\d+\.\d*(?:[eE][-+]?\d+)?)(?![\w.])", r"\1f", "\n".join(glsl))
        (folder / "fx_rgb9e5_glsl.inc").write_text(text + "\n", encoding="utf-8")
        exe = folder / "t"
        r = subprocess.run([*cxx, "-std=c++17", "-O0", "-Wall", "-Wextra", "-Werror", *defines, "-I", str(folder),
                            str(ROOT / "tests" / "fx_rgb9e5_test.cpp"), "-o", str(exe)],
                           capture_output=True, text=True, timeout=120)
        if r.returncode:
            raise SystemExit("FAIL: fx_rgb9e5_test.cpp does not compile\n" + r.stdout + r.stderr)
        runs = [[str(exe)]] + ([[str(exe), "swap"]] if "-DHAVE_MOVES" in defines else [])
        for argv in runs:
            r = subprocess.run(argv, capture_output=True, text=True, timeout=120)
            print(r.stdout, end="")
            if r.returncode:
                problems.append("fx_rgb9e5_test failed" + (" (RX_VK_9E5_SWAP)" if len(argv) > 1 else ""))
    if problems:
        raise SystemExit("FAIL:\n  " + "\n  ".join(problems))
    print("PASS: the effects before the upscale take the input kept as RGB9E5 bits and give it back as it was")


if __name__ == "__main__":
    main()
