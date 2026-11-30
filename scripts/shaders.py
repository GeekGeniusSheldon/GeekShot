"""Compile Longshot's own shaders: nothing compiled is checked in (.gitignore), every output is made here.

Every path that builds Longshot runs this before it compiles: a developer's build (`mise run shaders`, dev.py's builder),
CI's checks and the release, whose pack carries the outputs to players (build-driver's sources.rs generated_shaders). A
player's PC compiles none of these. The builder refuses a tree whose gen/shaders/STAMP is missing or older than its
sources (build-compile's gen_shaders).

    python -I -B scripts/shaders.py all [--check] [--glslang <exe>] [--spirv-val <exe>]
        every set below, then gen/shaders/STAMP: glslang's version, each input's SHA-256 (`<sha256>  <path>`) and each
        output (`out  <path>`). Nothing is written when STAMP says the outputs are current; an output of the sets'
        folders no set makes any more is removed. --check compiles every set into a scratch folder and writes nothing:
        each shader compiles with the pinned glslang, twice to the same bytes (and passes spirv-val when given)
    python -I -B scripts/shaders.py fsr3|host|builtin|mods [--check] [--glslang <exe>] [--spirv-val <exe>]
        one set (no STAMP):
        fsr3     AMD's FSR 3.1 upscaler, frame interpolation and optical flow passes from third_party/fidelityfx-sdk
                 (frame interpolation's GPU headers patched on a copy: FI_PATCHES): gpu/vk/shaders/fsr3_*_comp_spv.h
        host     the renderer's texture shaders (Eglantine's, nx2): gpu/vk/host_shaders/*_comp_spv.h, each opening with
                 its <name>.notice (the shader's authors and licenses)
        builtin  the renderer's own passes (BUILTIN, from gpu/vk/shaders): gpu/vk/shaders/*_spv.h, whose first line names
                 the source's SHA-256 and glslang's options
        mods     every built-in mod's screen effect (game/mods/<name>/**/*.glsl): gen/shaders/mods/<name>/<rel>.spv, as
                 `Longshot.exe mod shaders` compiles a mod's (a fragment shader for Vulkan 1.0 keeping its source, -g):
                 the files the system mods' trust hash covers (schema::system_mods::shipped)
    python -I scripts/shaders.py spirv-operands <spirv.core.grammar.json> [<out>, default gpu/vk/spirv_operands.h]
        SPIR-V's core grammar (SPIRV-Headers) as a table of each opcode's operands, for code that renames ids in SPIR-V it
        did not write (gpu/vk/fsr4_tune.h)

The pinned glslang is mise.toml's (test-deps: 16.6.0); another version may emit different but equivalent SPIR-V.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # (python -I leaves the script's folder off the path)
import helpers  # noqa: E402

ROOT = Path(helpers.ROOT)


# ---- shared: glslang and its --vn headers ----

def find_glslang(path=None):
    """glslangValidator: path when given (None when it is not an executable), else glslangValidator or glslang on PATH"""
    if path:
        return shutil.which(path)
    return shutil.which("glslangValidator") or shutil.which("glslang")


PINNED = "16.6.0"   # (mise.toml's test-deps)
NO_PINNED = 3       # (--pinned's exit status when there is none: the api crate's build script falls back)


def pinned_glslang():
    """The pinned glslang (PINNED), or None: LONGSHOT_GLSLANG, the development folder's (mise run test-deps), then the
    PATH's, each only when its version is PINNED. LONGSHOT_GLSLANG=none: none (a PC without it, for the checks)"""
    if os.environ.get("LONGSHOT_GLSLANG") == "none":
        return None
    candidates = [os.environ.get("LONGSHOT_GLSLANG")]
    try:
        sys.path.insert(0, str(ROOT / "scripts"))
        from devtools import common   # noqa: PLC0415
        candidates.append(os.path.join(common.dev_path("tools"), f"glslang-{PINNED}", "bin", "glslangValidator"))
    except (ImportError, OSError, SystemExit):
        pass
    candidates += [shutil.which("glslangValidator"), shutil.which("glslang")]
    for c in candidates:
        if not c or not os.path.isfile(c):
            continue
        try:
            r = subprocess.run([c, "--version"], capture_output=True, text=True, timeout=30)
        except (OSError, subprocess.TimeoutExpired):
            continue
        first = r.stdout.splitlines()[0] if r.stdout else ""
        if r.returncode == 0 and first.endswith(f":{PINNED}"):
            return c
    return None


def need_glslang(path=None):
    glslang = find_glslang(path)
    if not glslang:
        raise SystemExit("glslang not found; pass --glslang with its executable path")
    return glslang


def run_glslang(cmd, what):
    """glslang with these arguments; its output is shown only when it fails"""
    helpers.run(cmd, f"{what}: glslang")


def spirv_words(text):
    """The SPIR-V words of a glslang --vn header (its array, after the first brace)"""
    return re.findall(r"0x[0-9a-fA-F]{8}", text[text.index("{"):])


OUT = ROOT / "gen/shaders"
VK = ROOT / "gpu/vk"


class Outputs:
    """What a set made, kept in a scratch folder until every set has compiled (then copied under the out folder, or, with
    check, compiled a second time and compared: two compiles of one source give the same bytes)"""

    def __init__(self, tmp):
        self.tmp = Path(tmp)
        self.made = {}      # rel (from the root) -> scratch file
        self.inputs = set()  # every file the sets read (STAMP)

    def put(self, rel, data):
        f = self.tmp / "made" / rel
        f.parent.mkdir(parents=True, exist_ok=True)
        (f.write_text(data, encoding="utf-8", newline="\n") if isinstance(data, str) else f.write_bytes(data))
        if rel in self.made:
            raise SystemExit(f"shaders.py: {rel} is made twice")
        self.made[rel] = f

    def read(self, *paths):
        self.inputs.update(Path(p).resolve() for p in paths)


def stamp_text(glslang, inputs):
    """STAMP: glslang's version, then `<sha256>  <path from the root>` of each input, sorted"""
    version = helpers.run([glslang, "--version"], "glslang --version").splitlines()[0].strip()
    lines = [f"glslang {version}"]
    for f in sorted(inputs):
        lines.append(f"{helpers.sha256_file(f)}  {f.relative_to(ROOT).as_posix()}")
    return "\n".join(lines) + "\n"


def stamp_current(out):
    """Whether out/STAMP names inputs that all still have its SHA-256 (the same test the builder makes)"""
    stamp = out / "STAMP"
    if not stamp.is_file():
        return False
    for line in stamp.read_text(encoding="utf-8").splitlines()[1:]:
        digest, _, rel = line.partition("  ")
        f = ROOT / rel
        if digest == "out":   # (an output: there, whatever its bytes)
            if not f.is_file():
                return False
            continue
        if not f.is_file() or helpers.sha256_file(f) != digest:
            return False
    return True


# ---- host: gpu/vk/host_shaders/*_comp_spv.h ----

HOST_DIR = VK / "host_shaders"
HOST_SHADERS = ("astc_decoder", "bc7_encoder", "bc_encoder", "block_linear_unswizzle_2d", "turf_population")
HOST_TARGET_ENV = "vulkan1.1"   # (as Eden builds them)


def host(glslang, o):
    for name in HOST_SHADERS:
        comp, notice = HOST_DIR / (name + ".comp"), HOST_DIR / (name + ".notice")
        o.read(comp, notice)
        out = o.tmp / (name + "_comp_spv.h")
        run_glslang([glslang, "-V", "--quiet", "--target-env", HOST_TARGET_ENV, "--vn", name.upper() + "_COMP_SPV",
                     "-o", str(out), str(comp)], comp.name)
        o.put(f"gpu/vk/host_shaders/{name}_comp_spv.h", notice.read_text(encoding="utf-8") + out.read_text(encoding="utf-8"))
    return len(HOST_SHADERS)


# ---- builtin: gpu/vk/shaders/*_spv.h, the renderer's own passes ----
# (header, source in gpu/vk/shaders, glslang's target, defines). The header's array is its name in capitals.

BUILTIN = (
    ("clear_f_frag", "clear_f.frag", "vulkan1.3", ()),
    ("clear_i_frag", "clear_i.frag", "vulkan1.3", ()),
    ("clear_u_frag", "clear_u.frag", "vulkan1.3", ()),
    ("clear_vert", "clear.vert", "vulkan1.3", ()),
    ("dlss_actor_frag", "dlss_actor.frag", "vulkan1.3", ()),
    ("dlss_actor_vert", "dlss_actor.vert", "vulkan1.3", ()),
    ("dlss_out_comp", "dlss_out.comp", "vulkan1.3", ()),
    ("dlss_out_rgba_comp", "dlss_out.comp", "vulkan1.3", ("DLSS_RGBA16F",)),
    ("dlss_nr_composite_comp", "dlss_nr_composite.comp", "vulkan1.3", ()),
    ("dlss_nr_hdr_proxy_comp", "dlss_nr_hdr_proxy.comp", "vulkan1.3", ()),
    ("dlss_nr_inputs_comp", "dlss_nr_inputs.comp", "vulkan1.3", ()),
    ("dlss_prep_comp", "dlss_prep.comp", "vulkan1.3", ()),
    ("dlss_prep_packed_comp", "dlss_prep.comp", "vulkan1.3", ("DLSS_PREP_PACKED=1",)),
    ("fg_copy_comp", "fg_copy.comp", "vulkan1.3", ()),
    ("fg_copy_pq_comp", "fg_copy.comp", "vulkan1.3", ("FG_NATIVE_PQ",)),
    ("fg_flow_comp", "fg_flow.comp", "vulkan1.2", ()),
    ("fg_hud_comp", "fg_hud.comp", "vulkan1.3", ()),
    ("fg_hud_pq_comp", "fg_hud.comp", "vulkan1.3", ("FG_NATIVE_PQ",)),
    ("fg_hud_composite_comp", "fg_hud_composite.comp", "vulkan1.3", ()),
    ("fg_hud_composite_rgba8_comp", "fg_hud_composite.comp", "vulkan1.3", ("FG_HUD_LAYER_RGBA8",)),
    ("fg_hud_layer_comp", "fg_hud_layer.comp", "vulkan1.3", ()),
    ("fg_hud_layer_rgba8_comp", "fg_hud_layer.comp", "vulkan1.3", ("FG_HUD_LAYER_RGBA8",)),
    ("fg_luma_comp", "fg_luma.comp", "vulkan1.3", ()),
    ("fg_median_comp", "fg_median.comp", "vulkan1.3", ()),
    ("fg_scale_comp", "fg_scale.comp", "vulkan1.2", ()),
    ("fg_scale_pq_comp", "fg_scale.comp", "vulkan1.2", ("FG_SCALE_PQ",)),
    ("fg_synth_comp", "fg_synth.comp", "vulkan1.2", ()),
    ("fg_synth_pq_comp", "fg_synth.comp", "vulkan1.2", ("FG_NATIVE_PQ",)),
    ("fsr3_prep_comp", "fsr3_prep.comp", "vulkan1.3", ()),
    ("fx_copy_frag", "fx_copy.frag", "vulkan1.2", ()),
    ("fx_load_comp", "fx_load.comp", "vulkan1.2", ()),
    ("fx_store_comp", "fx_store.comp", "vulkan1.2", ()),
    ("fx_store_rgba_comp", "fx_store.comp", "vulkan1.2", ("FX_RGBA16F",)),
    ("fx_vert", "fx.vert", "vulkan1.2", ()),
    ("hdr_encode_comp", "hdr_encode.comp", "vulkan1.2", ()),
    ("hdr_nits_comp", "hdr_encode.comp", "vulkan1.2", ("HDR_NITS",)),
    ("hdr_nits32_comp", "hdr_encode.comp", "vulkan1.2", ("HDR_NITS", "HDR_NITS32")),
    ("hdr_pq_comp", "hdr_pq.comp", "vulkan1.2", ()),
    ("history_blend_comp", "history_blend.comp", "vulkan1.3", ()),
    ("late_fix_comp", "late_fix.comp", "vulkan1.3", ()),
    ("model_frag", "model.frag", "vulkan1.2", ()),
    ("model_vert", "model.vert", "vulkan1.2", ()),
    ("movie_upscale_comp", "movie_upscale.comp", "vulkan1.3", ()),
    ("paint_frag", "paint.frag", "vulkan1.2", ()),
    ("paint_gradient_frag", "paint_gradient.frag", "vulkan1.2", ()),
    ("paint_vert", "paint.vert", "vulkan1.2", ()),
    ("reactive_mask_comp", "reactive_mask.comp", "vulkan1.3", ()),
    ("taau_upscale_comp", "taau_upscale.comp", "vulkan1.3", ()),
    ("taau_upscale_rgba_comp", "taau_upscale.comp", "vulkan1.3", ("TAAU_RGBA16F",)),
    ("wb_diff_comp", "wb_diff.comp", "vulkan1.3", ()),
    ("world_frag", "world.frag", "vulkan1.2", ()),
    ("world_vert", "world.vert", "vulkan1.2", ()),
)
BUILTIN_DIR = VK / "shaders"


def builtin_command(glslang, name, source, target, defines, out):
    """glslang's command line for one built-in header (its first line says it, as the tests read it)"""
    return [glslang, "-V", "--quiet", "--target-env", target, *(f"-D{d}" for d in defines), "--vn",
            name.upper() + "_SPV", "-o", str(out), str(BUILTIN_DIR / source)]


def builtin(glslang, o):
    for name, source, target, defines in BUILTIN:
        src = BUILTIN_DIR / source
        o.read(src)
        out = o.tmp / f"{name}_spv.h"
        run_glslang(builtin_command(glslang, name, source, target, defines, out), source)
        said = " ".join(["glslangValidator -V --target-env", target, *(f"-D{d}" for d in defines), "--vn",
                         name.upper() + "_SPV"])
        first = f"// {source} sha256 {helpers.sha256_file(src)} (scripts/shaders.py builtin: {said})\n"
        o.put(f"gpu/vk/shaders/{name}_spv.h", first + out.read_text(encoding="utf-8"))
    return len(BUILTIN)


# ---- mods: gen/shaders/mods/<name>/<rel>.spv, the built-in mods' screen effects ----

MODS = ROOT / "game/mods"


def mod_shaders():
    """(mod folder name, path in it, file) of every .glsl of game/mods (outside dot folders, node_modules and dist, as
    `mod shaders` looks), sorted"""
    found = []
    for mod in sorted(p for p in MODS.iterdir() if p.is_dir()):
        for f in sorted(mod.rglob("*.glsl")):
            rel = f.relative_to(mod)
            if any(part.startswith(".") or part in ("node_modules", "dist") for part in rel.parts[:-1]):
                continue
            found.append((mod.name, rel.as_posix(), f))
    return found


def mods(glslang, o):
    shaders = mod_shaders()
    for mod, rel, f in shaders:
        o.read(f)
        out = o.tmp / "mod.spv"
        # (run beside the file, named alone: -g keeps its name and source in the module, never this PC's path)
        helpers.run([glslang, "-V", "--quiet", "-g", "-S", "frag", "--target-env", "vulkan1.0", "-o", str(out), f.name],
                    f"{mod}/{rel}: glslang", cwd=f.parent)
        o.put(f"gen/shaders/mods/{mod}/{rel}.spv", out.read_bytes())
    return len(shaders)


# ---- fsr3: gpu/vk/shaders/fsr3_*_comp_spv.h ----
# The FidelityFX SDK ships each pass as GLSL that includes the SDK's own GPU headers, so the upscaler's eleven variants are
# its eight passes compiled with different options; frame interpolation's ten and optical flow's seven follow.

FFX_SDK = ROOT / "third_party/fidelityfx-sdk"
FFX_GPU = FFX_SDK / "include/FidelityFX/gpu"
FSR3_PASSES = FFX_SDK / "shaders/fsr3upscaler"
FI_PASSES = FFX_SDK / "shaders/frameinterpolation"
OF_PASSES = FFX_SDK / "shaders/opticalflow"
FSR3_TARGET_ENV = "spirv1.3"

# The option set the renderer records these passes under. Each one is a promise about the inputs:
# the colour is HDR, the motion is low-resolution and not jittered, and the depth is reversed. They
# have to match what gpu/vk/vk_fsr3.cpp hands the passes, which is why they live in one place.
FSR3_OPTIONS = [
    "-DFFX_GPU=1",
    "-DFFX_GLSL=1",
    "-DFFX_FSR3UPSCALER_OPTION_UPSAMPLE_USE_LANCZOS_TYPE=2",
    "-DFFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE=0",
    "-DFFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT=1",
    "-DFFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS=1",
    "-DFFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS=0",
    "-DFFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH=1",
]

# name, the pass GLSL it compiles, extra defines. The _nowave variants are for devices without the
# subgroup operations the single-pass downsampler prefers.
FSR3_VARIANTS = [
    ("prepare_inputs", "prepare_inputs", []),
    ("luma_pyramid", "luma_pyramid", []),
    ("luma_pyramid_nowave", "luma_pyramid", ["-DFFX_SPD_NO_WAVE_OPERATIONS=1"]),
    ("shading_change_pyramid", "shading_change_pyramid", []),
    ("shading_change_pyramid_nowave", "shading_change_pyramid", ["-DFFX_SPD_NO_WAVE_OPERATIONS=1"]),
    ("shading_change", "shading_change", []),
    ("prepare_reactivity", "prepare_reactivity", []),
    ("luma_instability", "luma_instability", []),
    ("accumulate", "accumulate", []),
    ("accumulate_sharpen", "accumulate", ["-DFFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING=1"]),
    ("rcas", "rcas", []),
]


# (longshot) Frame interpolation and the optical flow it runs on, the same arrangement: AMD ships
# each pass as GLSL over the SDK's own GPU headers, and the renderer records them as SPIR-V headers
# beside the upscaler's. The options are the same promises about the same inputs -- the depth is
# reversed and the motion is at the render extent -- because the inputs are the ones the upscaler is
# already given (gpu/vk/vk_fsr3fi.cpp). The names are interpolation's own, not the upscaler's: its
# low-resolution motion option is LOW_RES_, where the upscaler's is LOW_RESOLUTION_. A name the SDK
# does not read is dropped without a word, so tests/test_fsr3_shader_options.py checks each one.
FI_OPTIONS = [
    "-DFFX_GPU=1",
    "-DFFX_GLSL=1",
    "-DFFX_FRAMEINTERPOLATION_OPTION_INVERTED_DEPTH=1",
    "-DFFX_FRAMEINTERPOLATION_OPTION_LOW_RES_MOTION_VECTORS=1",
    "-DFFX_FRAMEINTERPOLATION_OPTION_JITTERED_MOTION_VECTORS=0",
]
OF_OPTIONS = ["-DFFX_GPU=1", "-DFFX_GLSL=1"]

# (longshot) Frame interpolation's GPU headers with two changes of ours, made on a copy at compile time: third_party/
# stays AMD's, byte for byte (scripts/check_third_party.py), and what changes is written here, line by line, each one
# found exactly as many times as it says or the script stops. gpu/vk/vk_fsr3fi.cpp fills what the changes read.
#
#  1. A made frame anywhere between the two game frames, not only the midpoint. AMD's passes fix t at 0.5: the vector
#     fields keep half the motion, put each vector at the pixel's place half way, and look half a motion back into the
#     frame before and half forward into this one. cbFI's padding word (_pad1) carries t instead (0: the frame before, 1:
#     this one), and the fields keep half the motion as before, scaled where it is used: 2t of it back to the frame before,
#     2(1 - t) forward to this one, the vector put at the pixel's place 2(1 - t) of it from this frame's, and the blend's
#     weights t and 1 - t. At t = 0.5 every scale is 1 and the passes are AMD's.
#  2. The HUD kept where it is (dispatchFlags bit 16, set unless RX_VK_FSR_FG_HUD=0). This game draws its HUD into the
#     same picture as the scene and has no HUD-less colour, so AMD's passes moved it with the scene behind it: smeared
#     icons and text, a copy of the HUD trailing the camera. A pixel the same in both frames while the scene there moves
#     is the HUD (or a flat colour, where the frame's own pixel is right too): it is this frame's pixel. A sample of the
#     frame before or this one that lands on such a pixel is the HUD, not the scene behind it, which neither frame shows:
#     where only one of the two samples does, the other is taken.
#  3. The HUD marked, not guessed (dispatchFlags bit 17, vk_fsr3fi.cpp kHudMask): the guess above misses the HUD's
#     see-through parts (the minimap, the button prompts' backing), its soft edges and anything of it that animates, and
#     those still moved with the scene. Where the renderer has it, the colour's alpha says which pixels are
#     the HUD (0: vk_framegen.cpp hud_source, what the game drew over its picture after the upscale), in this frame and,
#     through the previous source's copy, the frame before: those pixels are what 2. calls the same in both frames.
#  4. HUD-less mode's overlay taken whole. AMD lays the presented frame over the made one where it differs from the
#     HUD-less colour, by a factor that grows with the difference, for a HUD-less colour that is only near the presented
#     frame's. The renderer's (vk_framegen.cpp hud_source, shaders/fg_hud.comp) is the presented frame's to the bit
#     wherever nothing was drawn over the picture, so any difference is the HUD or an effect drawn after the upscale (the
#     fairy's glow): AMD's factor took its faint parts (soft edges, a glow's fall-off) at a fraction, the scene behind them
#     shown instead, and the made frames had a cut edge around them. Taken whole, they are this frame's.
FI_T = "InterpolationT()"
FI_PATCHES = {
    "ffx_frameinterpolation_inpainting.h": [
        ("            const FfxFloat32 fStaticFactor = CalculateStaticContentFactor(RawRGBToLinear(fCurrentInterpolationSource), "
         "RawRGBToLinear(fPresentColor));\n",
         "            const FfxFloat32 fStaticFactor = 1.0f;   // (longshot) the presented frame's pixel, whole (FI_PATCHES 4)\n", 1),
    ],
    "ffx_frameinterpolation_callbacks_glsl.h": [
        ("        FfxInt32        _pad1;\n",
         "        FfxFloat32      fInterpolationT;   // (longshot) the made frame's place: 0 the frame before, 1 this one\n", 1),
        ("    FfxFloat32 TanHalfFoV()\n    {\n        return cbFI.fTanHalfFOV;\n    }\n",
         "    FfxFloat32 TanHalfFoV()\n    {\n        return cbFI.fTanHalfFOV;\n    }\n"
         "\n"
         "    // (longshot) the made frame's place between the frame before (0) and this one (1): AMD's passes fix it at 0.5\n"
         "    FfxFloat32 InterpolationT()\n    {\n        return cbFI.fInterpolationT;\n    }\n"
         "    // (the vector fields keep half the motion: the frame before is 2t of it away, this one 2(1 - t))\n"
         "    FfxFloat32 PrevScale()\n    {\n        return 2.0f * cbFI.fInterpolationT;\n    }\n"
         "    FfxFloat32 CurrScale()\n    {\n        return 2.0f * (1.0f - cbFI.fInterpolationT);\n    }\n"
         "    // (longshot) the HUD kept where it is (vk_fsr3fi.cpp kKeepStatic)\n"
         "    FfxBoolean KeepStaticPixels()\n    {\n        return (cbFI.dispatchFlags & (1u << 16)) != 0u;\n    }\n"
         "    // (longshot) the colour's alpha marks the HUD, 0 where it is (vk_fsr3fi.cpp kHudMask)\n"
         "    FfxBoolean HudMaskInAlpha()\n    {\n        return (cbFI.dispatchFlags & (1u << 17)) != 0u;\n    }\n", 1),
        # (each frame's HUD mark, the alpha of the two interpolation sources: KeepStaticPixels' known HUD)
        ("        return texelFetch(r_previous_interpolation_source, iPxPos, 0).rgb;\n    }\n",
         "        return texelFetch(r_previous_interpolation_source, iPxPos, 0).rgb;\n    }\n"
         "    // (longshot) the frame before's HUD mark: 0 the HUD (HudMaskInAlpha)\n"
         "    FfxFloat32 LoadPreviousBackbufferAlpha(FFX_PARAMETER_IN FfxInt32x2 iPxPos)\n    {\n"
         "        return texelFetch(r_previous_interpolation_source, iPxPos, 0).a;\n    }\n", 1),
        ("        return texelFetch(r_current_interpolation_source, iPxPos, 0).rgb;\n    }\n",
         "        return texelFetch(r_current_interpolation_source, iPxPos, 0).rgb;\n    }\n"
         "    // (longshot) this frame's HUD mark: 0 the HUD (HudMaskInAlpha)\n"
         "    FfxFloat32 LoadCurrentBackbufferAlpha(FFX_PARAMETER_IN FfxInt32x2 iPxPos)\n    {\n"
         "        return texelFetch(r_current_interpolation_source, iPxPos, 0).a;\n    }\n", 1),
    ],
    "ffx_frameinterpolation_game_motion_vector_field.h": [
        ("    const FfxFloat32x2 fInterpolatedLocationUv = fUvInScreenSpace + fMotionVectorHalf;\n",
         "    const FfxFloat32x2 fInterpolatedLocationUv = fUvInScreenSpace + fMotionVectorHalf * CurrScale();\n", 1),
        ("        const FfxFloat32 fBreakDist = ffxMin(length(fMotionVectorHalf), length(FfxFloat32x2(0.5f, 0.5f)));\n",
         "        const FfxFloat32 fBreakDist = ffxMin(length(fMotionVectorHalf * CurrScale()), length(FfxFloat32x2(0.5f, 0.5f)));\n", 1),
    ],
    "ffx_frameinterpolation_optical_flow_vector_field.h": [
        ("GetBilinearSamplingData(fUv + fMotionVectorHalf, GetOpticalFlowSize2());\n",
         "GetBilinearSamplingData(fUv + fMotionVectorHalf * CurrScale(), GetOpticalFlowSize2());\n", 1),
    ],
    "ffx_frameinterpolation_reconstruct_previous_depth.h": [
        ("    ReconstructPrevDepth(iPxPos, 1, fDilatedDepth, fMotionVector * 0.5f, RenderSize());\n",
         "    ReconstructPrevDepth(iPxPos, 1, fDilatedDepth, fMotionVector * 0.5f * CurrScale(), RenderSize());\n", 1),
    ],
    "ffx_frameinterpolation_disocclusion_mask.h": [
        ("ComputeDepthClip(0, fDepthUv + gameMv.fMotionVector, fDilatedDepth);\n",
         "ComputeDepthClip(0, fDepthUv + gameMv.fMotionVector * PrevScale(), fDilatedDepth);\n", 1),
        ("ComputeDepthClip(1, fDepthUv - gameMv.fMotionVector, fDilatedDepth);\n",
         "ComputeDepthClip(1, fDepthUv - gameMv.fMotionVector * CurrScale(), fDilatedDepth);\n", 1),
    ],
    "ffx_frameinterpolation_common.h": [
        # (LoadInpaintedGameFieldMv's and SampleOpticalFlowMotionVectorField's: whether each end is inside the frame)
        ("    vfElement.bNegOutside = !IsUvInside(fUv - vfElement.fMotionVector);\n",
         "    vfElement.bNegOutside = !IsUvInside(fUv - vfElement.fMotionVector * CurrScale());\n", 2),
        ("    vfElement.bPosOutside = !IsUvInside(fUv + vfElement.fMotionVector);\n",
         "    vfElement.bPosOutside = !IsUvInside(fUv + vfElement.fMotionVector * PrevScale());\n", 2),
    ],
    "ffx_frameinterpolation.h": [
        ("+gameMv.fMotionVector * fUvLetterBoxScale, DisplaySize());",
         "+gameMv.fMotionVector * PrevScale() * fUvLetterBoxScale, DisplaySize());", 1),
        ("-gameMv.fMotionVector * fUvLetterBoxScale, DisplaySize());",
         "-gameMv.fMotionVector * CurrScale() * fUvLetterBoxScale, DisplaySize());", 1),
        ("+ofMv.fMotionVector * fUvLetterBoxScale, DisplaySize());",
         "+ofMv.fMotionVector * PrevScale() * fUvLetterBoxScale, DisplaySize());", 1),
        ("-ofMv.fMotionVector * fUvLetterBoxScale, DisplaySize());",
         "-ofMv.fMotionVector * CurrScale() * fUvLetterBoxScale, DisplaySize());", 1),
        ("        FfxFloat32 t = 0.5f;\n"
         "        t += 0.5f * (1 - (fDisocclusionFactor.x));\n"
         "        t -= 0.5f * (1 - (fDisocclusionFactor.y));\n",
         f"        FfxFloat32 t = {FI_T};\n"
         f"        t += (1.0f - {FI_T}) * (1 - (fDisocclusionFactor.x));\n"
         f"        t -= {FI_T} * (1 - (fDisocclusionFactor.y));\n", 1),
        ("        fInterpolatedColor = ffxLerp(fPrevColorGame.fRaw, fCurrColorGame.fRaw, ffxSaturate(t));\n",
         "        fInterpolatedColor = ffxLerp(fPrevColorGame.fRaw, fCurrColorGame.fRaw, ffxSaturate(t));\n"
         "        LongshotStaticSamples(fUvInScreenSpace, gameMv.fMotionVector * fUvLetterBoxScale, t, fPrevColorGame.fRaw,\n"
         "                              fCurrColorGame.fRaw, fInterpolatedColor);\n", 1),
        ("        FfxFloat32 ofT = 0.5f;\n", f"        FfxFloat32 ofT = {FI_T};\n", 1),
        ("            ofT = 0.5f;\n", f"            ofT = {FI_T};\n", 1),
        ("        const FfxFloat32x3 ofColor = ffxLerp(fPrevColorOF.fRaw, fCurrColorOF.fRaw, ofT);\n",
         "        FfxFloat32x3 ofColor = ffxLerp(fPrevColorOF.fRaw, fCurrColorOF.fRaw, ofT);\n"
         "        LongshotStaticSamples(fUvInScreenSpace, ofMv.fMotionVector * fUvLetterBoxScale, ofT, fPrevColorOF.fRaw,\n"
         "                              fCurrColorOF.fRaw, ofColor);\n", 1),
        ("        fInterpolatedColor = ffxLerp(ofColor, fInterpolatedColor, ffxSaturate(fGameMvBias));\n    }\n}\n",
         "        fInterpolatedColor = ffxLerp(ofColor, fInterpolatedColor, ffxSaturate(fGameMvBias));\n    }\n"
         "    LongshotStaticPixel(FfxInt32x2(iPxPos), max(gameMv.fVelocity, ofMv.fVelocity), fInterpolatedColor,\n"
         "                        fInPaintingWeight);\n}\n", 1),
        # (the two helpers, ahead of computeInterpolatedColor, which calls them)
        ("void updateInPaintingWeight(inout FfxFloat32 fInPaintingWeight, FfxFloat32 fFactor)\n",
         "// (longshot) The HUD kept where it is: a pixel the same in both frames (to within half an 8-bit step), inside the\n"
         "// frame. KeepStaticPixels says whether to look at all\n"
         "FfxBoolean LongshotSame(FfxInt32x2 iPx)\n"
         "{\n"
         "    if (!IsInRect(iPx, InterpolationRectBase(), InterpolationRectSize())) return false;\n"
         "    const FfxFloat32x3 fDiff = abs(LoadPreviousBackbuffer(iPx) - LoadCurrentBackbuffer(iPx));\n"
         "    return max(fDiff.r, max(fDiff.g, fDiff.b)) <= (0.5f / 255.0f);\n"
         "}\n"
         "\n"
         "// A pixel of the frame before (bCurrent false) or of this one that is the HUD: marked in that frame's alpha where the\n"
         "// renderer knows it (HudMaskInAlpha), else one the same in both frames (LongshotSame)\n"
         "FfxBoolean LongshotHud(FfxInt32x2 iPx, FfxBoolean bCurrent)\n"
         "{\n"
         "    if (!HudMaskInAlpha()) return LongshotSame(iPx);\n"
         "    if (!IsInRect(iPx, InterpolationRectBase(), InterpolationRectSize())) return false;\n"
         "    return (bCurrent ? LoadCurrentBackbufferAlpha(iPx) : LoadPreviousBackbufferAlpha(iPx)) < 0.5f;\n"
         "}\n"
         "\n"
         "// A blend of the two frames' samples (0 < t < 1: both ends seen) where one sample lands on a pixel the same in both\n"
         "// frames and the other does not: that one is the HUD, the scene behind it in neither frame, so the other is taken.\n"
         "// fMv: the vector the samples were taken with, in UV (half the motion, as the fields keep it)\n"
         "void LongshotStaticSamples(FfxFloat32x2 fUv, FfxFloat32x2 fMv, FfxFloat32 t, FfxFloat32x3 fPrev, FfxFloat32x3 fCurr,\n"
         "                           inout FfxFloat32x3 fColor)\n"
         "{\n"
         "    if (!KeepStaticPixels() || t <= 0.0f || t >= 1.0f || length(fMv * DisplaySize()) < 0.5f) return;\n"
         "    const FfxBoolean bPrev = LongshotHud(FfxInt32x2((fUv + fMv * PrevScale()) * DisplaySize()), false);\n"
         "    const FfxBoolean bCurr = LongshotHud(FfxInt32x2((fUv - fMv * CurrScale()) * DisplaySize()), true);\n"
         "    if (bPrev && !bCurr) fColor = fCurr;\n"
         "    else if (bCurr && !bPrev) fColor = fPrev;\n"
         "}\n"
         "\n"
         "// The made pixel itself: this frame's HUD where it is marked; else the same in both frames while the scene there moves\n"
         "// (fVelocity: the larger of the two fields' vectors, in UV) is the HUD, or a flat colour where this frame's pixel is\n"
         "// right too: this frame's pixel\n"
         "void LongshotStaticPixel(FfxInt32x2 iPx, FfxFloat32 fVelocity, inout FfxFloat32x3 fColor, inout FfxFloat32 fInPaintingWeight)\n"
         "{\n"
         "    if (!KeepStaticPixels()) return;\n"
         "    if (HudMaskInAlpha() ? !LongshotHud(iPx, true)\n"
         "                         : fVelocity * length(FfxFloat32x2(DisplaySize())) < 0.5f || !LongshotSame(iPx)) return;\n"
         "    fColor = LoadCurrentBackbuffer(iPx);\n"
         "    fInPaintingWeight = 0.0f;\n"
         "}\n"
         "\n"
         "void updateInPaintingWeight(inout FfxFloat32 fInPaintingWeight, FfxFloat32 fFactor)\n", 1),
    ],
}


def fsr3_patched_fi_headers(tmp):
    """Frame interpolation's GPU headers with FI_PATCHES applied, in tmp/frameinterpolation: the directory that goes
    first on the include path, so "frameinterpolation/..." and the headers' own includes of each other find these."""
    src = FFX_GPU / "frameinterpolation"
    dst = Path(tmp) / "patched-gpu" / "frameinterpolation"
    shutil.copytree(src, dst)
    for name, edits in FI_PATCHES.items():
        path = dst / name
        text = path.read_text(encoding="utf-8")
        for old, new, count in edits:
            found = text.count(old)
            if found != count:
                raise SystemExit(f"shaders.py fsr3: {name}: expected {count} of {old.strip()[:70]!r}, found {found} "
                                 "(the SDK changed: write the patch again)")
            text = text.replace(old, new)
        path.write_text(text, encoding="utf-8")
    return dst


# (name, the pass file, extra defines). The file is named outright rather than composed: AMD's
# optical-flow v5 passes end "_pass_v5.glsl" and the interpolation pass itself is just
# "ffx_frameinterpolation_pass.glsl", so a composed name is wrong for four of the eighteen.
FI_VARIANTS = [
    ("fi_setup", "ffx_frameinterpolation_setup_pass.glsl", []),
    ("fi_reconstruct_previous_depth", "ffx_frameinterpolation_reconstruct_previous_depth_pass.glsl", []),
    ("fi_reconstruct_and_dilate", "ffx_frameinterpolation_reconstruct_and_dilate_pass.glsl", []),
    ("fi_game_motion_vector_field", "ffx_frameinterpolation_game_motion_vector_field_pass.glsl", []),
    ("fi_optical_flow_vector_field", "ffx_frameinterpolation_optical_flow_vector_field_pass.glsl", []),
    ("fi_disocclusion_mask", "ffx_frameinterpolation_disocclusion_mask_pass.glsl", []),
    ("fi_game_vector_field_inpainting_pyramid",
     "ffx_frameinterpolation_compute_game_vector_field_inpainting_pyramid_pass.glsl", []),
    ("fi_inpainting_pyramid", "ffx_frameinterpolation_compute_inpainting_pyramid_pass.glsl", []),
    ("fi_interpolate", "ffx_frameinterpolation_pass.glsl", []),
    ("fi_inpainting", "ffx_frameinterpolation_inpainting_pass.glsl", []),
]
OF_VARIANTS = [
    ("of_prepare_luma", "ffx_opticalflow_prepare_luma_pass.glsl", []),
    ("of_luminance_pyramid", "ffx_opticalflow_compute_luminance_pyramid_pass.glsl", []),
    ("of_generate_scd_histogram", "ffx_opticalflow_generate_scd_histogram_pass.glsl", []),
    ("of_compute_scd_divergence", "ffx_opticalflow_compute_scd_divergence_pass.glsl", []),
    ("of_compute_optical_flow_v5", "ffx_opticalflow_compute_optical_flow_advanced_pass_v5.glsl", []),
    ("of_filter_optical_flow_v5", "ffx_opticalflow_filter_optical_flow_pass_v5.glsl", []),
    ("of_scale_optical_flow_v5", "ffx_opticalflow_scale_optical_flow_advanced_pass_v5.glsl", []),
]


def fsr3_jobs(tmp):
    """(name, pass GLSL, defines, include folders) of every variant: the upscaler's eleven, then frame interpolation's ten
    (its headers patched first: FI_PATCHES, their folder ahead of the SDK's) and optical flow's seven"""
    jobs = []
    for name, pass_name, extra in FSR3_VARIANTS:
        defines = list(FSR3_OPTIONS)
        if not any("APPLY_SHARPENING" in d for d in extra):
            defines.append("-DFFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING=0")
        jobs.append((name, FSR3_PASSES / f"ffx_fsr3upscaler_{pass_name}_pass.glsl", defines + extra,
                     [FFX_GPU, FFX_GPU / "fsr3upscaler"]))
    fi_headers = fsr3_patched_fi_headers(tmp)
    jobs += [(name, FI_PASSES / f, FI_OPTIONS + extra, [fi_headers.parent, FFX_GPU, fi_headers, FFX_GPU / "opticalflow"])
             for name, f, extra in FI_VARIANTS]
    jobs += [(name, OF_PASSES / f, OF_OPTIONS + extra, [FFX_GPU, FFX_GPU / "opticalflow"])
             for name, f, extra in OF_VARIANTS]
    return jobs


def fsr3_compile(glslang, name, source, defines, includes, out, target_env, variable=True):
    """One variant. With `variable`, glslang writes a C header; without it, binary SPIR-V, which is what spirv-val reads."""
    cmd = [glslang, "-V", "--quiet", "-S", "comp", *("-I" + str(d) for d in includes), *defines]
    if variable:
        cmd += ["--variable-name", f"FSR3_{name.upper()}_COMP_SPV"]
    cmd += ["-o", str(out), str(source), "--target-env", target_env]
    run_glslang(cmd, source.name)


def fsr3(glslang, o, spirv_val=None, target_env=FSR3_TARGET_ENV):
    jobs = fsr3_jobs(o.tmp)
    for name, source, defines, includes in jobs:
        o.read(source)
        out = o.tmp / f"fsr3_{name}_comp_spv.h"
        fsr3_compile(glslang, name, source, defines, includes, out, target_env)
        if spirv_val:
            spv = o.tmp / f"{name}.spv"
            fsr3_compile(glslang, name, source, defines, includes, spv, target_env, variable=False)
            subprocess.run([spirv_val, str(spv)], check=True)
        o.put(f"gpu/vk/shaders/fsr3_{name}_comp_spv.h", out.read_text(encoding="utf-8"))
    # (the SDK's GPU headers the passes include)
    o.read(*(f for f in FFX_GPU.rglob("*") if f.is_file()))
    return len(jobs)


# ---- spirv-operands: gpu/vk/spirv_operands.h ----
# Letters: T result type, R result, i an id (IdRef, IdScope, IdMemorySemantics), l a literal word, s a literal string,
# c a literal number of the instruction's type (the rest of the words), P / Q / q pairs (id id, literal id, id literal),
# M MemoryAccess, G ImageOperands, L LoopControl (masks whose parameters are read by their bits), e an enum of one word with
# no parameters, X anything else (an instruction with one is not renamed). After a letter: * repeated to the end, ? optional.

OPERAND_LETTERS = {"IdResultType": "T", "IdResult": "R", "IdRef": "i", "IdScope": "i", "IdMemorySemantics": "i",
                   "LiteralInteger": "l", "LiteralExtInstInteger": "l", "LiteralSpecConstantOpInteger": "l",
                   "LiteralFloat": "l", "LiteralString": "s", "LiteralContextDependentNumber": "c",
                   "PairIdRefIdRef": "P", "PairLiteralIntegerIdRef": "Q", "PairIdRefLiteralInteger": "q",
                   "MemoryAccess": "M", "ImageOperands": "G", "LoopControl": "L"}


def spirv_operands(grammar_path, out_path):
    grammar = json.loads(Path(grammar_path).read_text(encoding="utf-8"))
    kinds = {k["kind"]: k for k in grammar["operand_kinds"]}

    def letter(kind):
        if kind in OPERAND_LETTERS:
            return OPERAND_LETTERS[kind]
        k = kinds.get(kind)
        if k and k.get("category") in ("ValueEnum", "BitEnum"):
            if not any(e.get("parameters") for e in k.get("enumerants", [])):
                return "e"
        return "X"

    rows = {}
    for ins in grammar["instructions"]:
        s = ""
        for o in ins.get("operands", []):
            s += letter(o["kind"]) + {"*": "*", "?": "?"}.get(o.get("quantifier", ""), "")
        rows[ins["opcode"]] = (ins["opname"], s)

    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        # (under the name scripts/gen_spirv_operands.py, which the checked-in header carries: made again, it is the same bytes)
        f.write("// Generated by scripts/gen_spirv_operands.py from SPIR-V's core grammar (SPIRV-Headers %s.%s, revision %s): do not edit.\n"
                % (grammar.get("major_version"), grammar.get("minor_version"), grammar.get("revision")))
        f.write("// Each opcode's operands, one letter each (the script says what they mean); nullptr: an opcode not in the grammar.\n")
        f.write("#pragma once\n\n#include <cstdint>\n\nnamespace spirv_operands {\n\n")
        f.write("inline const char* of(uint32_t op) {\n    switch (op) {\n")
        for op in sorted(rows):
            name, s = rows[op]
            f.write(f'    case {op}: return "{s}";   // {name}\n')
        f.write("    default: return nullptr;\n    }\n}\n\n} // namespace spirv_operands\n")
    print(len(rows), "opcodes")


SETS = {"fsr3": fsr3, "host": host, "builtin": builtin, "mods": mods}


def compile_sets(names, glslang, spirv_val, tmp):
    o = Outputs(tmp)
    o.read(Path(__file__))   # (the recipes)
    for name in names:
        work = Path(tmp) / name
        work.mkdir(parents=True)
        o.tmp = work
        count = SETS[name](glslang, o, spirv_val) if name == "fsr3" else SETS[name](glslang, o)
        print(f"{name} shaders: {count} compiled")
    return o


# (the folders whose generated files a full run owns: a file of theirs no set makes now is removed)
OWNED = (("gpu/vk/shaders", "*_spv.h"), ("gpu/vk/host_shaders", "*_spv.h"), ("gen/shaders/mods", "*"))


def run_sets(names, glslang_path=None, check=False, spirv_val=None):
    glslang = need_glslang(glslang_path)
    if not check and names == list(SETS) and stamp_current(OUT):
        print("gen/shaders: current (STAMP)")
        return
    with tempfile.TemporaryDirectory(prefix="longshot-shaders-") as tmp:
        o = compile_sets(names, glslang, spirv_val, Path(tmp) / "a")
        if check:
            again = compile_sets(names, glslang, None, Path(tmp) / "b")
            differ = [rel for rel, f in o.made.items() if f.read_bytes() != again.made[rel].read_bytes()]
            if differ:
                raise SystemExit("shaders.py: two compiles differ: " + ", ".join(differ))
            print(f"{len(o.made)} shaders compile, the same bytes twice")
            return
        for rel, f in o.made.items():
            dest = ROOT / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            if not dest.is_file() or dest.read_bytes() != f.read_bytes():
                part = dest.with_name(dest.name + ".part")
                shutil.copyfile(f, part)
                os.replace(part, dest)
        if names == list(SETS):
            for folder, pattern in OWNED:
                for f in [f for f in (ROOT / folder).rglob(pattern) if f.is_file()]:
                    if f.relative_to(ROOT).as_posix() not in o.made:
                        f.unlink()
            OUT.mkdir(parents=True, exist_ok=True)
            outputs = "".join(f"out  {rel}\n" for rel in sorted(o.made))
            (OUT / "STAMP").write_text(stamp_text(glslang, o.inputs) + outputs, encoding="utf-8", newline="\n")
        print(f"wrote {len(o.made)} shaders")


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    for name in ("all", *SETS):
        s = sub.add_parser(name, help="every set" if name == "all" else f"the {name} set")
        s.add_argument("--glslang", help="glslangValidator; found on PATH (glslangValidator, then glslang) by default")
        s.add_argument("--check", action="store_true", help="compile into a scratch folder only, twice, and compare")
        s.add_argument("--pinned", action="store_true",
                       help=f"only with glslang {PINNED} (LONGSHOT_GLSLANG, the development folder's, the PATH's); "
                            f"none: exit status {NO_PINNED}")
        s.add_argument("--spirv-val", help="spirv-val, to validate each FSR 3.1 module")
    s = sub.add_parser("spirv-operands", help="gpu/vk/spirv_operands.h from SPIR-V's core grammar")
    s.add_argument("grammar", help="SPIRV-Headers' spirv.core.grammar.json")
    s.add_argument("out", nargs="?", default=str(ROOT / "gpu/vk/spirv_operands.h"))
    a = p.parse_args(argv)

    if a.cmd == "spirv-operands":
        spirv_operands(a.grammar, a.out)
        return 0
    glslang = a.glslang
    if a.pinned and not glslang:
        glslang = pinned_glslang()
        if not glslang:
            print(f"shaders.py: no glslang {PINNED} (mise install, then mise run test-deps)", file=sys.stderr)
            return NO_PINNED
    run_sets(list(SETS) if a.cmd == "all" else [a.cmd], glslang, a.check, a.spirv_val)
    return 0


if __name__ == "__main__":
    sys.exit(main())
