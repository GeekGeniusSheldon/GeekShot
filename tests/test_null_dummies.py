"""The null descriptors' stand-ins (gpu/vk/null_dummies.h, vk_texture.cpp null_dummies_make; no game, no GPU).

Two parts, each against this check's own model of the rules (reports/2026-11-14-null-descriptors-design.md 3.1, the texel-codec
report's consumer item 2) and MoltenVK 1.4.2's format rows (tests/moltenvk_142_formats.txt, both routes):
  - tables: null_dummies.h compiled and run over every input: each texture descriptor (type x depth x integer x multisample) to
    its sampled stand-in, each storage image declaration to its format, each texel descriptor (uniform/storage x the variant's
    answer x declared format x integer) to its zero view's format, the image kinds, layers and the gate. Every format chosen
    has the feature its use needs on both routes, and a texel zero view's numeric type is the one the shader declares;
  - make: null_dummies_make cut from vk_texture.cpp and run over a recording Vulkan stand-in: every slot the tables say exists
    has a view of the right image, type, format and layers, every image is 1x1 and cleared once in GENERAL after its
    transition, one submit waited for, the texel zero buffer zeroed with both texel usages and a 16-byte view of each format at
    offsets 0 and 256, the four samplers' parameters; a combination the device refuses is logged naming it and its slot left
    empty; nothing is made off Apple or with nullDescriptor; and a clear not seen done in its 5 s wait (make-slow-clear) is
    waited for, without a limit, before its fence and pool are destroyed (the GPU may still be clearing).
--json-out DIR writes null-dummies.json there (the stand-ins as null_dummies_make made them: the GPU probe's input).

    python -I -B tests/test_null_dummies.py --cxx clang++ --headers <Vulkan-Headers include> [--source <tree>] [--arch x86_64]
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import texel_desc_cut as cut  # noqa: E402

RUN_ALL_ARGS = ['--cxx', '{cxx}', '--headers', '{vulkan_headers}']

ROOT = Path(__file__).resolve().parents[1]

# VkImageViewType of each Shader::TextureType (Color1D .. Color2DRect); Buffer has none (2D, never asked)
VIEW_TYPE = {0: 0, 1: 4, 2: 1, 3: 5, 4: 2, 5: 3, 6: 6, 7: 1, 8: 1}
CLASSES = ("float", "uint", "depth")
KINDS = ("line", "square6", "square", "square_ms", "volume")
SHAPE = {"line": (0, 1, 1, False), "square6": (1, 6, 1, True), "square": (1, 1, 1, False), "square_ms": (1, 1, 4, False),
         "volume": (2, 1, 1, False)}   # (VkImageType, layers, samples, cube compatible)
TYPED = {1: "R8_UINT", 2: "R8_SINT", 3: "R16_UINT", 4: "R16_SINT", 5: "R32_UINT", 6: "R32G32_UINT", 7: "R32G32B32A32_UINT"}
STORAGE_LIST = ("R8_UINT", "R8_SINT", "R16_UINT", "R16_SINT", "R32_UINT", "R32G32_UINT", "R32G32B32A32_UINT", "R32G32B32A32_SFLOAT",
                "R32G32B32A32_UINT")
TEXEL_ZERO = ("R8_UINT", "R16_UINT", "R32_UINT", "R32_SINT", "R32_SFLOAT", "R8_SINT", "R16_SINT", "R32G32_UINT", "R32G32B32A32_UINT")
CARRIER_BYTES = {3: 4, 4: 1, 5: 1, 6: 1, 7: 1, 8: 2, 9: 2, 10: 2, 11: 2, 12: 2}   # (TexelCodec Rgb32Float .. A4B4G4R4)
NO_ANSWER = 0xFF


def model_sampled(t, depth, integer, ms):
    vt = VIEW_TYPE[t]
    cls = 2 if depth and t != 4 else (1 if integer else 0)
    m = bool(ms) and t in (2, 3, 8)
    return vt, cls, m


def model_exists(vt, cls, ms):
    if vt >= 7 or (ms and vt not in (1, 5)):
        return False
    return not (cls == 2 and vt == 2)


def model_kind(vt, ms):
    return "line" if vt in (0, 4) else "volume" if vt == 2 else "square_ms" if ms else "square6"


def model_layers(vt, kind):
    return (1 if vt == 1 else 6) if kind == "square6" else 1


def model_storage_format(declared, integer):
    if declared:
        return TYPED.get(declared)
    return "R32G32B32A32_UINT" if integer else "R32G32B32A32_SFLOAT"


def model_storage_index(declared, integer):
    return (8 if integer else 7) if declared == 0 else (declared - 1 if declared <= 7 else 9)


def model_storage_kind(vt):
    return "line" if vt in (0, 4) else "volume" if vt == 2 else "square"


def model_texel_zero(storage, answer, declared, integer):
    """the zero view's format: what the variant's shader declares for the descriptor"""
    if storage and declared:
        return TYPED.get(declared)
    if answer in CARRIER_BYTES:
        return {1: "R8_UINT", 2: "R16_UINT", 4: "R32_UINT"}[CARRIER_BYTES[answer]]
    if answer == 1:
        return "R32_UINT"
    if answer == 2:
        return "R32_UINT" if storage else "R32_SINT"
    if not storage:
        return "R32_SFLOAT"
    return "R32_UINT" if integer else "R32_SFLOAT"


def shader_numeric(storage, answer, declared, integer):
    """an independent statement of the texel type the emitter declares (spirv_emit_context.cpp DefineTextureBuffers /
    DefineImageBuffers with texel codecs): F32, U32 or S32"""
    if storage and declared:
        return "sint" if TYPED[declared].endswith("SINT") else "uint"
    if answer in CARRIER_BYTES or answer == 1:
        return "uint"
    if answer == 2:
        return "uint" if storage else "sint"
    return ("uint" if integer else "float") if storage else "float"


def numeric(name):
    return "uint" if name.endswith("UINT") else "sint" if name.endswith("SINT") else "float"


def run_fixture(a, cases):
    src = a.source
    if not (src / "gpu/vk/null_dummies.h").exists():
        raise SystemExit("FAIL: %s has no gpu/vk/null_dummies.h (the null descriptors' stand-ins)" % src)
    texture = (src / "gpu/vk/vk_texture.cpp").read_text(encoding="utf-8")
    header = (src / "gpu/vk/vk_texture.h").read_text(encoding="utf-8")
    for marker in ("bool null_dummies_make(NullDummies* out) {", "VkBufferView texel_zero_view(", "bool null_dummies_on() {",
                   "struct NullDummies {"):
        if marker not in texture + header:
            raise SystemExit("FAIL: no %r in the tree" % marker)
    actual = "\n".join([
        cut.block(header, "struct NullDummies {") + ";",
        "namespace {",
        cut.between(texture, "using TexelViewKey =", "} // namespace"),
        "} // namespace",
        cut.block(texture, "bool stand_ins_on() {"),
        cut.block(texture, "bool null_dummies_on() {"),
        cut.block(texture, "VkBufferView texel_zero_view("),
        cut.block(texture, "bool null_dummies_make(NullDummies* out) {"),
    ])
    arch_flags = (["-mmacosx-version-min=14.4"] + (["-arch", a.arch] if a.arch else [])) if sys.platform == "darwin" else []
    run_prefix = ["arch", "-" + a.arch] if a.arch else []
    out = {}
    with tempfile.TemporaryDirectory(prefix="null-dummies-") as temp:
        inc = cut.write_headers(src, temp)
        fixture = (ROOT / "tests/null_dummies_test.cpp").read_text(encoding="utf-8")
        fixture = fixture.replace("/* FEATURES */", cut.features_cpp("arm64")).replace("/* ACTUAL */", actual)
        cpp, exe = Path(temp) / "fixture.cpp", Path(temp) / "fixture.exe"
        cpp.write_text(fixture, encoding="utf-8")
        command = [a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-Wno-unused-function",
                   "-Wno-unused-parameter", "-I" + str(a.headers), *inc, *arch_flags, str(cpp), "-o", str(exe)]
        print("COMPILE:", " ".join(command), flush=True)
        subprocess.run(command, check=True)
        for case in cases:
            command = run_prefix + [str(exe), case]
            print("RUN:", " ".join(command), flush=True)
            r = subprocess.run(command, check=True, timeout=60, capture_output=True, text=True)
            out[case] = r.stdout.splitlines()
    return out


def records(lines, tag):
    return [json.loads(line[len(tag) + 1:]) for line in lines if line.startswith(tag + " ")]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", type=Path, default=ROOT)
    p.add_argument("--headers", type=Path, required=True)
    p.add_argument("--cxx", default="g++")
    p.add_argument("--arch", choices=("arm64", "x86_64"))
    p.add_argument("--json-out", type=Path)
    a = p.parse_args()
    if a.arch and sys.platform != "darwin":
        p.error("--arch is macOS-only")
    a.source = a.source.resolve()
    routes = {arch: cut.rows(arch) for arch in ("arm64", "x86_64")}
    vk = {name[len("VK_FORMAT_"):]: f["value"] for name, f in routes["arm64"]["formats"].items()}
    vk.update({"R16_UNORM": 70})
    name_of = {v: k for k, v in vk.items()}
    failures = []
    out = run_fixture(a, ["tables", "make", "make-missing", "make-off-apple", "make-off-null", "make-slow-clear"])
    t = out["tables"]

    # ---- tables against the model ----
    n = 0
    for r in records(t, "SAMPLED_DESC"):
        vt, cls, ms = model_sampled(r["type"], r["depth"], r["integer"], r["ms"])
        want = (vt, cls, int(ms), int(model_exists(vt, cls, ms)), vk[("R8G8B8A8_UNORM", "R8G8B8A8_UINT", "D32_SFLOAT")[cls]])
        got = (r["view_type"], r["class"], r["multisample"], r["exists"], r["format"])
        n += 1
        if got != want:
            failures.append("sampled descriptor %s: %s, not %s" % (r, got, want))
        if r["type"] != 7 and not r["exists"]:
            failures.append("sampled descriptor %s has no stand-in" % r)
    for r in records(t, "SAMPLED_SLOT"):
        kind = model_kind(r["view_type"], r["ms"])
        want = (int(model_exists(r["view_type"], r["class"], r["ms"])), KINDS.index(kind), model_layers(r["view_type"], kind),
                *SHAPE[kind])
        got = (r["exists"], r["kind"], r["layers"], r["type"], r["image_layers"], r["samples"], bool(r["cube"]))
        n += 1
        if r["view_type"] < 7 and got != want:
            failures.append("sampled slot %s: %s, not %s" % (r, got, want))
        if r["view_type"] == 7 and r["exists"]:
            failures.append("a view type past CUBE_ARRAY exists: %s" % r)
    for r in records(t, "STORAGE_DESC"):
        f = model_storage_format(r["format"], r["integer"])
        want = (vk[f] if f else 0, model_storage_index(r["format"], r["integer"]))
        n += 1
        if (r["vk"], r["index"]) != want:
            failures.append("storage descriptor %s: not %s" % (r, want))
    for r in records(t, "STORAGE_SLOT"):
        kind = model_storage_kind(r["view_type"])
        want = (int(r["view_type"] in (0, 1, 2, 4, 5)), KINDS.index(kind), 1)
        n += 1
        if (r["exists"], r["kind"], r["layers"]) != want:
            failures.append("storage slot %s: not %s" % (r, want))
    if [r["vk"] for r in records(t, "STORAGE_LIST")] != [vk[s] for s in STORAGE_LIST]:
        failures.append("the storage stand-ins' format list differs from the model")
    zero_list = [r["vk"] for r in records(t, "TEXEL_LIST")]
    if zero_list != [vk[s] for s in TEXEL_ZERO] or any(r["found"] != r["index"] for r in records(t, "TEXEL_LIST")):
        failures.append("the texel zero formats' list or its index differ from the model")
    if records(t, "TEXEL_LIST_MISS")[0]["found"] != len(TEXEL_ZERO):
        failures.append("texel_zero_index finds a format not in the list")
    for r in records(t, "TEXEL_ZERO"):
        f = model_texel_zero(r["storage"], r["answer"], r["declared"], r["integer"])
        n += 1
        if r["vk"] != vk[f]:
            failures.append("texel zero %s: %s, not %s" % (r, name_of.get(r["vk"], r["vk"]), f))
            continue
        if r["vk"] not in zero_list:
            failures.append("texel zero %s: %s has no startup view (not in kTexelZeroFormatList)" % (r, f))
        if numeric(f) != shader_numeric(r["storage"], r["answer"], r["declared"], r["integer"]):
            failures.append("texel zero %s: %s is not the shader's %s texels" % (r, f, shader_numeric(r["storage"], r["answer"], r["declared"], r["integer"])))
    for r in records(t, "WANTED"):
        if r["on"] != int(r["apple"] and not r["null_descriptor"]):
            failures.append("wanted %s" % r)
    for r in records(t, "WORDS"):
        if r["words"] != (r["bits"] + 31) // 32:
            failures.append("presence_words %s" % r)
    const = records(t, "CONST")[0]
    if (const["zero_bytes"], const["storage_offset"], const["buffer_bytes"], const["ms_samples"]) != (16, 256, 512, 4):
        failures.append("constants %s" % const)
    print("tables: %d inputs against the model" % n)

    # ---- every chosen format on both routes ----
    sampled_formats = {"R8G8B8A8_UNORM", "R8G8B8A8_UINT", "D32_SFLOAT"}
    for arch, r in routes.items():
        fmt = {k[len("VK_FORMAT_"):]: v for k, v in r["formats"].items()}
        img = {(k[0][len("VK_FORMAT_"):], k[1]): v for k, v in r["images"].items()}
        for f in sampled_formats:
            if not fmt[f]["sampled"]:
                failures.append("%s: %s is not sampled" % (arch, f))
            use = "depth" if f == "D32_SFLOAT" else "sample"
            if img[(f, "sample")]["result"] != 0 or not img[(f, "sample")]["sampleCounts"] & 4:
                failures.append("%s: %s has no 4-sample sampled 2D image" % (arch, f))
            if use == "depth" and not fmt[f]["optimal"] >> 33 & 1:
                failures.append("%s: D32_SFLOAT has no depth comparison" % arch)
        for f in set(STORAGE_LIST):
            if not fmt[f]["storage"] or img[(f, "storage")]["result"] != 0:
                failures.append("%s: %s is not a storage image" % (arch, f))
        for f in ("R32G32B32A32_UINT", "R32G32B32A32_SFLOAT"):
            if not (fmt[f]["readWithoutFormat"] and fmt[f]["writeWithoutFormat"]):
                failures.append("%s: %s is not read and written without a format (an untyped stand-in)" % (arch, f))
        for f in TEXEL_ZERO:
            if not (fmt[f]["uniformTexel"] and fmt[f]["storageTexel"]) or fmt[f]["buffer"] & 0x18 != 0x18:
                failures.append("%s: %s lacks a texel buffer use (a zero view carries both)" % (arch, f))
        if r["limits"]["VkPhysicalDeviceRobustness2FeaturesEXT.nullDescriptor"] != 0:
            failures.append("%s: the rows say nullDescriptor: the stand-ins would be off" % arch)
        if r["limits"]["VkPhysicalDeviceFeatures.imageCubeArray"] != 1:
            failures.append("%s: no imageCubeArray: CUBE_ARRAY stand-ins could not be made" % arch)
    print("formats: %d sampled, %d storage, %d texel zero formats checked on arm64 and x86_64" %
          (len(sampled_formats), len(set(STORAGE_LIST)), len(TEXEL_ZERO)))

    # ---- what null_dummies_make made ----
    def check_make(case, missing):
        lines = out[case]
        made = records(lines, "MADE")[0]
        images, views = records(lines, "IMAGE"), records(lines, "VIEW")
        errors = [line for line in lines if line.startswith("ERROR ")]
        if (made["made"], made["again"], made["flag"], made["submits"], made["waits"], made["pools"], made["pools_destroyed"],
                made["zero_clear"]) != (1, 1, 1, 1, 1, 1, 1, 1):
            failures.append("%s: %s" % (case, made))
        if len(errors) != (1 if missing else 0):
            failures.append("%s: %d error lines: %s" % (case, len(errors), errors))
        if missing and not any("sampled image kind 0 format %d: not supported" % vk["D32_SFLOAT"] in e for e in errors):
            failures.append("%s: the refused combination is not named: %s" % (case, errors))
        bufs = records(lines, "BUFFER")
        if [(b["size"], b["usage"], b["host"]) for b in bufs] != [(512, 0x4 | 0x8, 1)]:
            failures.append("%s: the texel zero buffer %s" % (case, bufs))
        zero = bufs[0]["handle"] if bufs else -1
        bv = sorted((b["format"], b["offset"], b["range"], b["buffer"]) for b in records(lines, "BUFFER_VIEW"))
        if bv != sorted((vk[f], off, 16, zero) for f in TEXEL_ZERO for off in (0, 256)):
            failures.append("%s: the texel zero views %s" % (case, bv))
        seen = set()
        for m in images:
            key = (m["type"], m["format"], m["layers"], m["samples"], m["flags"], m["usage"])
            if key in seen:
                failures.append("%s: two images %s" % (case, key))
            seen.add(key)
            if (m["extent"], m["levels"], m["tiling"], m["initial"], m["cleared"], m["clear_layers"], m["clear_layout"],
                    m["transitioned"]) != ([1, 1, 1], 1, 0, 0, 1, m["layers"], 1, 1):
                failures.append("%s: image %s" % (case, m))
            if m["depth_clear"] != int(m["format"] == vk["D32_SFLOAT"]):
                failures.append("%s: image %s cleared as the wrong aspect" % (case, m))
        def view_ok(slot, vi, vt, f, kind, layers, storage):
            v = views[vi]
            m = images[v["image"]]
            typ, il, samples, cube = SHAPE[kind]
            want_v = (vt, vk[f], 2 if f == "D32_SFLOAT" else 1, 0, layers, 1)
            got_v = (v["view_type"], v["format"], v["aspect"], v["base_layer"], v["layers"], v["levels"])
            want_i = (typ, vk[f], il, samples, 0x10 if cube else 0, (0x8 if storage else 0x4) | 0x2)
            got_i = (m["type"], m["format"], m["layers"], m["samples"], m["flags"], m["usage"])
            if got_v != want_v or got_i != want_i:
                failures.append("%s: %s view %s image %s, not %s %s" % (case, slot, got_v, got_i, want_v, want_i))
        dummies: dict = {"sampled": [], "storage": []}
        for s in records(lines, "SLOT_SAMPLED"):
            vt, c, ms = s["view_type"], s["class"], s["ms"]
            exists = model_exists(vt, c, ms) and not (missing and vt in (0, 4) and c == 2 and not ms)
            if (s["view"] >= 0) != exists:
                failures.append("%s: sampled slot %s: %s" % (case, s, "missing" if exists else "made"))
                continue
            if exists:
                kind = model_kind(vt, ms)
                f = ("R8G8B8A8_UNORM", "R8G8B8A8_UINT", "D32_SFLOAT")[c]
                view_ok(s, s["view"], vt, f, kind, model_layers(vt, kind), False)
                typ, il, samples, cube = SHAPE[kind]
                dummies["sampled"].append({"view_type": vt, "class": CLASSES[c], "multisample": bool(ms), "format": vk[f],
                                           "image": {"kind": kind, "type": typ, "layers": il, "samples": samples, "cube": cube},
                                           "view_layers": model_layers(vt, kind)})
        storage = {(s["view_type"], s["index"]): s["view"] for s in records(lines, "SLOT_STORAGE")}
        for (vt, i), vi in sorted(storage.items()):
            exists = vt in (0, 1, 2, 4, 5)
            if (vi >= 0) != exists:
                failures.append("%s: storage slot %s %s: %s" % (case, vt, i, "missing" if exists else "made"))
                continue
            if exists:
                kind = model_storage_kind(vt)
                view_ok((vt, i), vi, vt, STORAGE_LIST[i], kind, 1, True)
                if i == 8 and vi != storage[(vt, 6)]:
                    failures.append("%s: storage slot %s 8 (untyped integer) is not the declared RGBA32 UINT's view" % (case, vt))
                typ, il, samples, cube = SHAPE[kind]
                dummies["storage"].append({"view_type": vt, "index": i, "format": vk[STORAGE_LIST[i]],
                                           "image": {"kind": kind, "type": typ, "layers": il, "samples": samples, "cube": cube},
                                           "view_layers": 1})
        want_samplers = {
            "null": dict(mag=0, min=0, mipmap=0, address=[2, 2, 2], min_lod=0, max_lod=0, lod_clamp_none=0, compare_enable=0, border=0),
            "null_compare": dict(mag=0, min=0, mipmap=0, address=[2, 2, 2], min_lod=0, max_lod=0, lod_clamp_none=0, compare_enable=1,
                                 compare_op=0, border=0),
            "default": dict(mag=1, min=1, mipmap=1, address=[0, 0, 0], min_lod=0, lod_clamp_none=1, compare_enable=0),
            "default_compare": dict(mag=1, min=1, mipmap=1, address=[0, 0, 0], min_lod=0, lod_clamp_none=1, compare_enable=1,
                                    compare_op=3),
        }
        samplers = {}
        for s in records(lines, "SAMPLER"):
            w = want_samplers[s["name"]]
            bad = {k: s.get(k) for k, v in w.items() if s.get(k) != v}
            if not s["made"] or bad or s["anisotropy"] or s["unnormalized"] or s["bias"]:
                failures.append("%s: sampler %s: %s" % (case, s["name"], bad or s))
            samplers[s["name"]] = {k: s[k] for k in ("mag", "min", "mipmap", "address", "min_lod", "compare_enable", "compare_op", "border")}
            samplers[s["name"]]["max_lod"] = "VK_LOD_CLAMP_NONE" if s["lod_clamp_none"] else s["max_lod"]
        dummies["texel_zero"] = {"buffer_bytes": 512, "range": 16, "uniform_offset": 0, "storage_offset": 256,
                                 "formats": [vk[f] for f in TEXEL_ZERO]}
        dummies["samplers"] = samplers
        print("%s: %d images, %d views, %d texel zero views, %d samplers, %d errors" %
              (case, len(images), len(views), len(bv), len(samplers), len(errors)))
        return dummies

    dummies = check_make("make", False)
    check_make("make-missing", True)
    for case in ("make-off-apple", "make-off-null"):
        made = records(out[case], "MADE")[0]
        if (made["made"], made["flag"], made["images"], made["views"], made["buffer_views"], made["samplers"], made["submits"]) != (0,) * 7:
            failures.append("%s: something was made: %s" % (case, made))
    # ---- the stand-in images' clear not seen done in 5 s: its fence and pool stay until it is (the GPU may still run it) ----
    slow = records(out["make-slow-clear"], "SLOW")[0]
    if (slow["waits"], slow["timeouts"], slow["unbounded_before_fence"], slow["unbounded_before_pool"]) != (
            2, [5000000000, 2 ** 64 - 1], 1, 1):
        failures.append("make-slow-clear: the clear not done in 5 s is not waited for, without a limit, before its fence and "
                        "pool are destroyed: %s" % slow)
    else:
        print("make-slow-clear: waited for without a limit after its 5 s wait, before its fence and pool were destroyed")
    if failures:
        print("\n".join("FAIL: " + f for f in failures))
        sys.exit(1)
    if a.json_out:
        a.json_out.mkdir(parents=True, exist_ok=True)
        (a.json_out / "null-dummies.json").write_text(json.dumps(dummies, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        print("wrote", a.json_out / "null-dummies.json")
    print("PASS: null_dummies.h's tables equal the model on every input, every format has its feature on both routes, and "
          "null_dummies_make makes exactly the stand-ins they name (and nothing off Apple or with nullDescriptor)")


if __name__ == "__main__":
    main()
