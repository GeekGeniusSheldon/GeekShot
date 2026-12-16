"""(TexelDesc) What the texel view, null-descriptor and presence fixtures share: source cuts, the generated headers they compile
against, MoltenVK 1.4.2's format rows (tests/moltenvk_142_formats.txt) and a small SPIR-V reader. Imported by
tests/test_texel_views_plan.py, test_null_dummies.py, test_null_descriptors.py and
test_null_layout_push.py; not a check itself.
"""
from pathlib import Path
import struct

ROOT = Path(__file__).resolve().parents[1]
ROWS = ROOT / "tests" / "moltenvk_142_formats.txt"


def block(text, marker, start=0):
    """From marker to the brace that closes the first one after it"""
    at = text.index(marker, start)
    end = text.index("{", at) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[at:end]


def between(text, first, last):
    """text from first (included) to last (excluded)"""
    a = text.index(first)
    return text[a:text.index(last, a)]


def codec_header(root):
    """gpu/vk/texel_codec.h as a fixture compiles it: Eden's texel codec header, the two Shader enums the plan names
    (TextureType, ImageFormat, cut from shader_info.h), and the renderer's texel_codec namespace, with no Vulkan loader and no
    shader_info.h (boost, the IR)"""
    eden = (root / "gpu/vk/eden/shader_recompiler/texel_codec.h").read_text(encoding="utf-8")
    info = (root / "gpu/vk/eden/shader_recompiler/shader_info.h").read_text(encoding="utf-8")
    renderer = (root / "gpu/vk/texel_codec.h").read_text(encoding="utf-8")
    eden = eden[eden.index("namespace Shader {"):]
    body = block(renderer, "namespace mkwvk::texel_codec {")
    return "\n".join([
        "#pragma once",
        "#include <cstdint>",
        "#include <vulkan/vulkan.h>",
        '#include "common/common_types.h"',
        "namespace Shader {",
        block(info, "enum class TextureType") + ";",
        block(info, "enum class ImageFormat") + ";",
        "}",
        eden,
        body,
        "",
    ])


def write_headers(root, folder):
    """The generated texel_codec.h, and null_dummies.h and span_segments.h as the tree has them, into folder; returns the
    include flags a fixture compiles with (folder first: null_dummies.h's own "texel_codec.h" is the generated one)"""
    folder = Path(folder)
    (folder / "texel_codec.h").write_text(codec_header(root), encoding="utf-8")
    for name in ("null_dummies.h", "span_segments.h"):
        src = root / "gpu/vk" / name
        if src.exists():
            (folder / name).write_text(src.read_text(encoding="utf-8"), encoding="utf-8")
    return ["-I" + str(folder), "-I" + str(root / "gpu/vk/compat")]


def rows(arch, path=ROWS):
    """MoltenVK 1.4.2's rows for one route: {"formats": {name: {field: int}}, "images": {(name, use): {...}}, "limits": {...}}"""
    out = {"formats": {}, "images": {}, "limits": {}}
    section = None
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        if line.startswith("["):
            section = line.strip("[]")
            continue
        if section != arch:
            continue
        head, _, rest = line.partition(" ")
        fields = {}
        for part in rest.split():
            k, _, v = part.partition("=")
            fields[k] = [int(x) for x in v.split(",")] if "," in v else int(v)
        if head.startswith("format."):
            out["formats"][head[len("format."):]] = fields
        elif head.startswith("image2d."):
            _, name, use = head.split(".")
            out["images"][(name, use)] = fields
        else:
            k, _, v = line.partition("=")
            out["limits"][k] = int(v)
    if not out["formats"]:
        raise SystemExit("%s: no rows for %s" % (path, arch))
    return out


def features_cpp(arch):
    """A C++ table of every format's bufferFeatures on that route: {VkFormat value, features}"""
    r = rows(arch)
    return ",\n".join("    {%d, %dull}" % (f["value"], f["buffer"]) for f in r["formats"].values())


# ---- SPIR-V: enough to read the image types at each binding ----
OP_TYPE_INT, OP_TYPE_FLOAT, OP_TYPE_IMAGE, OP_TYPE_ARRAY, OP_TYPE_RUNTIME_ARRAY = 21, 22, 25, 28, 29
OP_TYPE_POINTER, OP_CONSTANT, OP_VARIABLE, OP_DECORATE = 32, 43, 59, 71
DECORATION_BINDING, DECORATION_SET = 33, 34
DIM_BUFFER = 5
IMAGE_FORMATS = {0: "Unknown", 33: "R32ui", 38: "R16ui", 39: "R8ui", 24: "R32i", 41: "R8i", 40: "R16i", 35: "Rg32ui", 30: "Rgba32ui"}


def spirv_images(data):
    """{binding: [image, ...]} of a module: each variable's image (through arrays), as dicts of dim, sampled ("u32", "s32",
    "f32"), sampled_mode (1 sampled, 2 storage), format name and count (its array's length, 1 for none)"""
    words = list(struct.unpack("<%dI" % (len(data) // 4), data))
    if words[0] != 0x07230203:
        raise SystemExit("not SPIR-V")
    types, consts, binding, variables = {}, {}, {}, []
    i = 5
    while i < len(words):
        n, op = words[i] >> 16, words[i] & 0xffff
        a = list(words[i + 1:i + n])
        if op == OP_TYPE_INT:
            types[a[0]] = ("int", a[1], a[2])
        elif op == OP_TYPE_FLOAT:
            types[a[0]] = ("float", a[1])
        elif op == OP_TYPE_IMAGE:
            types[a[0]] = ("image", a[1], a[2], a[3], a[4], a[5], a[6], a[7])
        elif op in (OP_TYPE_ARRAY, OP_TYPE_RUNTIME_ARRAY):
            types[a[0]] = ("array", a[1], a[2] if op == OP_TYPE_ARRAY else None)
        elif op == OP_TYPE_POINTER:
            types[a[0]] = ("pointer", a[1], a[2])
        elif op == OP_CONSTANT:
            consts[a[1]] = a[2] if len(a) > 2 else 0
        elif op == OP_DECORATE and a[1] == DECORATION_BINDING:
            binding[a[0]] = a[2]
        elif op == OP_VARIABLE:
            variables.append((a[1], a[0]))   # (result id, pointer type)
        i += n
    out = {}
    for var, ptr in variables:
        if var not in binding or types.get(ptr, ("",))[0] != "pointer":
            continue
        t, count = types[ptr][2], 1
        if types.get(t, ("",))[0] == "array":
            count = consts.get(types[t][2], 0) if types[t][2] is not None else 0
            t = types[t][1]
        if types.get(t, ("",))[0] != "image":
            continue
        sampled, dim, mode, fmt = types[t][1], types[t][2], types[t][6], types[t][7]
        st = types[sampled]
        name = ("u32" if st[2] == 0 else "s32") if st[0] == "int" else "f32"
        out.setdefault(binding[var], []).append({"dim": dim, "sampled": name, "sampled_mode": mode,
                                                 "format": IMAGE_FORMATS.get(fmt, str(fmt)), "count": count})
    return out


# ---- the build_descriptors / push_constants cut (tests/null_descriptors_test.cpp) ----
def draw_cuts(tree, base=False):
    """The markers of tests/null_descriptors_test.cpp, cut from tree's sources: base, the B2 tree (no stand-ins, no presence)"""
    draw = (tree / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    build = block(draw, "void build_descriptors(const NvnState& s, const Program& p) {")
    start = build.index("auto texel_views = [&]")
    image_loop = "for (const auto& d : info.image_descriptors) {"
    at = build.index(image_loop)
    loops = build[start:at + len(block(build, image_loop, at))]
    tail = "" if base else build[build.index("    // (TexelDesc) the texel writes' views"):build.rindex("}")]
    if base:
        dummies = block(draw, "struct Dummies {") + " dummies;"
    else:
        d0 = draw.index("NullDummies dummies;")
        dummies = draw[d0:draw.index("VkImageView dummy_storage(", d0)] + block(draw, "VkImageView dummy_storage(")
    out = {
        "/* WRITE */": block(build, "auto write = [&](VkDescriptorType type, uint32_t count) {"),
        "/* LOOPS */": loops,
        "/* TAIL */": tail,
        "/* VIEW TYPE */": block(draw, "VkImageViewType view_type(Shader::TextureType t) {") + "\n" +
                           block(draw, "VkFormat image_format(Shader::ImageFormat f) {"),
        "/* DUMMIES */": dummies,
        "/* DESC WRITER */": block(draw, "struct DescWriter {") + ";",
        "/* PUSH CONSTANTS */": block(draw, "void push_constants(VkCommandBuffer cmd, const Program& p, const Targets* at, uint32_t fallback_first = 0) {"),
    }
    if not base:
        out["/* GFX PRESENCE */"] = block(draw, "struct GfxPresence {") + ";"
        out["/* PUSH PRESENCE */"] = block(draw, "void push_presence(VkCommandBuffer cmd, const Program& p) {")
        out["/* NULL DUMMIES STRUCT */"] = block((tree / "gpu/vk/vk_texture.h").read_text(encoding="utf-8"), "struct NullDummies {") + ";"
    return out


def shared_cuts(tree):
    """The markers both compiles take from the tree under test: the descriptor structs, the push offsets, the plans, features"""
    info = (tree / "gpu/vk/eden/shader_recompiler/shader_info.h").read_text(encoding="utf-8")
    runtime = (tree / "gpu/vk/eden/shader_recompiler/runtime_info.h").read_text(encoding="utf-8")
    emit = (tree / "gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv.h").read_text(encoding="utf-8")
    shader = (tree / "gpu/vk/vk_shader.cpp").read_text(encoding="utf-8")
    offsets = emit[emit.index("constexpr u32 NUM_TEXTURE_SCALING_WORDS"):]
    offsets = offsets[:offsets.index("\n", offsets.index("static_assert(PRESENCE_PUSH_OFFSET")) + 1]
    plans = (block(shader, "texel_codec::Plan texel_plan(VkFormat native, Shader::ImageFormat declared, bool storage) {") + "\n" +
             block(shader, "texel_codec::Plan texel_plan_native(VkFormat native, Shader::ImageFormat declared, bool storage) {"))
    plans = plans.replace("texel_codec::Plan texel_plan(VkFormat", "texel_codec::Plan texel_plan_real(VkFormat", 1)
    plans = plans.replace("texel_codec::Plan texel_plan_native(VkFormat", "texel_codec::Plan texel_plan_native_real(VkFormat", 1)
    return {
        "/* DESCRIPTORS */": "\n".join([block(runtime, "struct SegEntry {") + ";"] +
                                       [block(info, "struct %s {" % n) + ";" for n in ("TextureBufferDescriptor", "ImageBufferDescriptor",
                                                                                     "TextureDescriptor", "ImageDescriptor")]),
        "/* PUSH OFFSETS */": offsets,
        "/* TEXEL PLAN */": plans,
        "/* FEATURES */": features_cpp("arm64"),
    }


def build_fixture(tree, base_tree, cxx, headers, arch, temp):
    """tests/null_descriptors_test.cpp compiled over tree's cut, and with -DBASE over base_tree's (when given): {"new": exe,
    "base": exe or None}"""
    import subprocess
    import sys
    temp = Path(temp)
    inc = write_headers(tree, temp)
    arch_flags = (["-mmacosx-version-min=14.4"] + (["-arch", arch] if arch else [])) if sys.platform == "darwin" else []
    text = (ROOT / "tests/null_descriptors_test.cpp").read_text(encoding="utf-8")
    out = {"new": None, "base": None}
    for which, src, base in (("new", tree, False), ("base", base_tree, True)):
        if src is None:
            continue
        cuts = dict(shared_cuts(tree))
        cuts.update(draw_cuts(src, base))
        fixture = text
        for marker, body in cuts.items():
            fixture = fixture.replace(marker, body)
        cpp, exe = temp / ("fixture-%s.cpp" % which), temp / ("fixture-%s.exe" % which)
        cpp.write_text(fixture, encoding="utf-8")
        command = [cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-Wno-unused-function",
                   "-Wno-unused-variable", "-Wno-unused-parameter", "-Wno-unused-but-set-variable", "-I" + str(headers), *inc,
                   *(["-DBASE"] if base else []), *arch_flags, str(cpp), "-o", str(exe)]
        print("COMPILE:", " ".join(command), flush=True)
        subprocess.run(command, check=True)
        out[which] = exe
    return out


def run_spec(exe, spec, arch=None):
    """the fixture over spec (its stdin): [(tag, record)] in order"""
    import json
    import subprocess
    r = subprocess.run((["arch", "-" + arch] if arch else []) + [str(exe)], input=spec, capture_output=True, text=True, timeout=120,
                       check=True)
    out = []
    for line in r.stdout.splitlines():
        tag, _, body = line.partition(" ")
        out.append((tag, json.loads(body)))
    return out
