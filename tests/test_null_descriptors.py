"""The null descriptors' stand-ins as build_descriptors binds them, and the presence bits (design T2, TexelDesc's part; no game, no GPU).

build_descriptors' texel, sampled and storage-image part and its tail are cut from gpu/vk/vk_draw.cpp (tests/null_descriptors_test.cpp)
and run over every failure path of reports/2026-11-14-null-descriptors-design.md section 1 for those kinds: rows T (unbound, no
texture, no view, a zero plan), I (unbound, no texture, a table's depth comparison on a colour texture), Sigma (a real view whose
sampler could not be made) and W (unbound, no view). It checks:
  - with the stand-ins made (Apple, nullDescriptor 0): no VK_NULL_HANDLE view, image view or sampler in any such write, each stand-in
    of the class and format its shader declares, the default sampler for Sigma, a missing stand-in counted and logged;
  - the presence bits exactly at the stand-in elements, one per element in build order (shader_recompiler/backend/bindings.h);
  - with nullDescriptor (no stand-ins) and texel codecs off: every write byte-identical to the B2 cut (--base-tree, an archive of
    08cccafb), and in any case no stand-in and no new sampler;
  - presence-map.json (--json-out): each program of presence-programs.json numbered by the real build: one element at a time made
    absent and its cleared bit read back, so the map is the code's, not a model's. The emitter's map (NullShader) must equal it.

    python -I -B tests/test_null_descriptors.py --cxx clang++ --headers <Vulkan-Headers include> [--base-tree <B2 archive>]
        [--programs <presence-programs.json>] [--json-out DIR] [--arch x86_64]
"""
import argparse
import json
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import texel_desc_cut as cut  # noqa: E402

RUN_ALL_ARGS = ['--cxx', '{cxx}', '--headers', '{vulkan_headers}']

ROOT = Path(__file__).resolve().parents[1]
R32_UINT, R32_SFLOAT, RGB32F, RGB8, BC1 = 98, 100, 106, 23, 133
TEXEL, SAMPLED, STORAGE_IMAGE = (4, 5), 1, 3   # (VkDescriptorType: uniform/storage texel buffer, combined image sampler, storage image)
# (the four programs NullShader and this check number alike: reports/TexelDesc-files/presence-programs.json, built in)
PROGRAMS = {"programs": [
    {"name": "compute", "stages": [{"stage": "compute", "texture_buffers": [1, 1], "image_buffers": [1], "textures": [1, 4], "images": [1]}]},
    {"name": "graphics", "stages": [
        {"stage": "vertex", "texture_buffers": [1], "image_buffers": [], "textures": [2], "images": []},
        {"stage": "fragment", "texture_buffers": [1], "image_buffers": [1, 1], "textures": [1, 3], "images": [1]}]},
    {"name": "mesh-fallback", "stages": [
        {"stage": "task_cs", "texture_buffers": [1], "image_buffers": [], "textures": [1], "images": []},
        {"stage": "mesh_cs", "texture_buffers": [], "image_buffers": [1], "textures": [2], "images": [1]},
        {"stage": "generated_vertex", "texture_buffers": [], "image_buffers": [], "textures": [], "images": []},
        {"stage": "fragment", "texture_buffers": [1], "image_buffers": [], "textures": [1, 2], "images": []}]},
    {"name": "wide", "stages": [{"stage": "compute", "texture_buffers": [1, 1], "image_buffers": [1], "textures": [16, 12], "images": [1, 1]}]},
]}
KINDS = ("texture_buffers", "image_buffers", "textures", "images")
KIND_NAMES = ("texture_buffer", "image_buffer", "texture", "image")
SPEC_KIND = ("tb", "ib", "tex", "img")

# (the failure paths: each descriptor of program "rows", stage 0 (fragment), and how it resolves)
ROWS = """program rows graphics 1
stage fragment
tb 1
tb 1
tb 1
tb 1
tb 1
tb 1
ib 1 5 1
ib 1 0 1
ib 1 0 0
ib 1 0 0
tex 1 2 0 0 0 0
tex 1 2 0 0 0 0
tex 1 2 0 0 0 0
tex 1 2 0 0 0 0
tex 1 2 1 0 0 0
tex 1 5 0 1 0 0
tex 1 2 0 0 1 0
tex 3 2 1 0 0 1
tex 1 4 1 0 0 0
img 1 2 5 1 1
img 1 4 0 1 1
img 1 0 0 0 0
el 0 tb 0 0 unbound
el 0 tb 1 0 unresolved
el 0 tb 2 0 fmt:98:fail
el 0 tb 3 0 fmt:133
el 0 tb 4 0 fmt:106
el 0 tb 5 0 fmt:98
el 0 ib 0 0 unbound
el 0 ib 1 0 unbound
el 0 ib 2 0 fmt:98:fail
el 0 ib 3 0 fmt:23
el 0 tex 0 0 unbound
el 0 tex 1 0 unresolved
el 0 tex 2 0 ok:nosampler
el 0 tex 3 0 ok
el 0 tex 4 0 unbound
el 0 tex 5 0 unbound
el 0 tex 6 0 unbound
el 0 tex 7 1 depthcolor
el 0 tex 8 0 unbound
el 0 img 0 0 unbound
el 0 img 1 0 noview
el 0 img 2 0 ok
"""
# (what each stand-in must be, by (kind, desc, element): its name, built from null_dummies.h's rules by hand)
EXPECT_MADE = {
    ("tb", 0, 0): "zero:100:u", ("tb", 1, 0): "zero:100:u", ("tb", 2, 0): "zero:100:u", ("tb", 3, 0): "zero:100:u",
    ("ib", 0, 0): "zero:98:s", ("ib", 1, 0): "zero:98:s", ("ib", 2, 0): "zero:100:s",
    ("tex", 0, 0): "sampler:null|dummy:sampled:vt1:c0:ms0|1", ("tex", 1, 0): "sampler:null|dummy:sampled:vt1:c0:ms0|1",
    ("tex", 4, 0): "sampler:null_compare|dummy:sampled:vt1:c2:ms0|1", ("tex", 5, 0): "sampler:null|dummy:sampled:vt3:c1:ms0|1",
    ("tex", 6, 0): "sampler:null|dummy:sampled:vt1:c0:ms1|1", ("tex", 7, 1): "sampler:null_compare|dummy:sampled:vt1:c2:ms0|1",
    ("tex", 8, 0): "sampler:null|dummy:sampled:vt2:c0:ms0|1",
    ("img", 0, 0): "null|dummy:storage:vt1:f4|1", ("img", 1, 0): "null|dummy:storage:vt2:f8|1",
}


def items(records):
    """[(write type, kind, desc, element, item)] in build order; kind/desc from the writes' order within the program's stage 0"""
    out, seen = [], {}
    for tag, r in records:
        if tag != "WRITE":
            continue
        t = r["type"]
        kind = "tb" if t == 4 else "ib" if t == 5 else "tex" if t == 1 else "img"
        desc = seen.get(kind, 0)
        seen[kind] = desc + 1
        for k, item in enumerate(r["items"]):
            out.append((t, kind, desc, k, item))
    return out


def presence_of(records):
    for tag, r in records:
        if tag == "PRESENCE":
            return r
    return None


def bit(words, b):
    return words[b // 32] >> (b % 32) & 1


def spec_of_program(p, absent=None):
    kind = {"compute": "compute", "graphics": "graphics", "mesh-fallback": "fallback"}.get(p["name"], "compute")
    if any(s["stage"] in ("task_cs", "mesh_cs") for s in p["stages"]):
        kind = "fallback"
    elif any(s["stage"] in ("vertex", "fragment") for s in p["stages"]):
        kind = "graphics"
    lines = ["program %s %s 1" % (p["name"], kind)]
    for s in p["stages"]:
        lines.append("stage " + s["stage"])
        lines += ["tb %d" % c for c in s["texture_buffers"]]
        lines += ["ib %d 0 0" % c for c in s["image_buffers"]]
        lines += ["tex %d 2 0 0 0 %d" % (c, int(c > 1)) for c in s["textures"]]
        lines += ["img %d 2 0 0 0" % c for c in s["images"]]
    if absent:
        lines.append("el %d %s %d %d unbound" % absent)
    lines.append("build")
    return "\n".join(lines) + "\n"


def elements(p):
    """every element of a program in the numbering rule's order (stages, then tb, ib, tex, img, then descriptors, then elements)"""
    out = []
    for si, s in enumerate(p["stages"]):
        for ki, kind in enumerate(KINDS):
            for d, count in enumerate(s[kind]):
                for k in range(count):
                    out.append((si, ki, d, k))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, default=ROOT)
    ap.add_argument("--base-tree", type=Path)
    ap.add_argument("--headers", type=Path, required=True)
    ap.add_argument("--cxx", default="g++")
    ap.add_argument("--arch", choices=("arm64", "x86_64"))
    ap.add_argument("--programs", type=Path)
    ap.add_argument("--json-out", type=Path)
    a = ap.parse_args()
    failures = []
    programs = json.loads(a.programs.read_text(encoding="utf-8")) if a.programs else PROGRAMS
    with tempfile.TemporaryDirectory(prefix="null-descriptors-") as temp:
        exes = cut.build_fixture(a.source.resolve(), a.base_tree.resolve() if a.base_tree else None, a.cxx, a.headers, a.arch, temp)
        run = lambda which, spec: cut.run_spec(exes[which], spec, a.arch)  # noqa: E731

        # ---- the stand-ins made: no VK_NULL_HANDLE, each the right one, the bits at exactly them ----
        made = run("new", "mode made 1\nmode gate 1\n" + ROWS + "build\n")
        got = items(made)
        absent = set()
        for t, kind, desc, k, item in got:
            parts = item.split("|")
            if t == STORAGE_IMAGE:
                parts = parts[1:]   # (a storage image's sampler is VK_NULL_HANDLE by its type)
            if "null" in parts:
                failures.append("made: %s %d[%d]: a VK_NULL_HANDLE in %s" % (kind, desc, k, item))
            want = EXPECT_MADE.get((kind, desc, k))
            if want is not None:
                absent.add((kind, desc, k))
                if item != want:
                    failures.append("made: %s %d[%d]: %s, not %s" % (kind, desc, k, item, want))
            elif item.startswith(("zero:", "dummy:")) or "dummy:" in item:
                failures.append("made: %s %d[%d]: a stand-in for a real element: %s" % (kind, desc, k, item))
        by = {(kind, d, k): i for _, kind, d, k, i in got}
        if not by[("tex", 2, 0)].startswith("sampler:default|image:sampled:"):
            failures.append("made: Sigma (a real view, no sampler) took %s, not the default sampler" % by[("tex", 2, 0)])
        if not (by[("tb", 4, 0)].startswith("view:") and by[("tb", 4, 0)].endswith(":98:u")):
            failures.append("made: RGB32F's real view %s is not the R32_UINT carrier" % by[("tb", 4, 0)])
        if not (by[("ib", 3, 0)].startswith("view:") and by[("ib", 3, 0)].endswith(":13:s")):
            failures.append("made: RGB8's real storage view %s is not the R8_UINT carrier" % by[("ib", 3, 0)])
        pres = presence_of(made)
        if pres is None or pres["bits"] != len(got):
            failures.append("made: %s presence bits for %d elements" % (pres and pres["bits"], len(got)))
        else:
            for b, (t, kind, desc, k, item) in enumerate(got):
                if bit(pres["words"], b) != int((kind, desc, k) not in absent):
                    failures.append("made: bit %d (%s %d[%d], %s) is %d" % (b, kind, desc, k, item, bit(pres["words"], b)))
        print("made: %d elements, %d stand-ins, presence %s" % (len(got), len(absent), pres))

        # ---- a stand-in the device lacks: VK_NULL_HANDLE, counted and logged ----
        missing = run("new", "mode made 1\nmode gate 1\nmode sampled_missing 1\n" + ROWS + "build\n")
        calls = [r for tag, r in missing if tag == "CALLS"][0]
        lost = [i for t, kind, d, k, i in items(missing) if (kind, d) in (("tex", 0), ("tex", 1))]
        if calls["missing"] < 2 or calls["errors"] < 2 or any("|null|" not in i for i in lost):
            failures.append("missing stand-in: %s, %s" % (calls, lost))

        # ---- nullDescriptor, texel codecs off: as B2, byte for byte ----
        off = run("new", "mode made 0\nmode gate 0\n" + ROWS + "build\n")
        for t, kind, desc, k, item in items(off):
            if "zero:" in item or "dummy:" in item or "sampler:null" in item or "sampler:default" in item:
                failures.append("nullDescriptor: %s %d[%d] took a stand-in: %s" % (kind, desc, k, item))
        if exes["base"]:
            base = run("base", ROWS + "build\n")
            new_writes = [r for tag, r in off if tag == "WRITE"]
            base_writes = [r for tag, r in base if tag == "WRITE"]
            if new_writes != base_writes:
                failures.append("nullDescriptor: the writes differ from the B2 cut's:\n  new  %s\n  base %s" % (new_writes, base_writes))
            print("nullDescriptor, codecs off: %d writes, byte-identical to the B2 cut" % len(new_writes))
        else:
            print("nullDescriptor, codecs off: no --base-tree, compared with the rule only")

        # ---- presence-map.json: each program numbered by the real build ----
        maps = []
        for p in sorted(programs["programs"], key=lambda p: p["name"]):
            els = elements(p)
            whole = presence_of(run("new", "mode made 1\nmode gate 1\n" + spec_of_program(p)))
            if whole is None or whole["bits"] != len(els) or any(bit(whole["words"], b) != 1 for b in range(len(els))):
                failures.append("%s: all real gave %s for %d elements" % (p["name"], whole, len(els)))
                continue
            bits = []
            for (si, ki, d, k) in els:
                r = presence_of(run("new", "mode made 1\nmode gate 1\n" + spec_of_program(p, (si, SPEC_KIND[ki], d, k))))
                clear = [b for b in range(r["bits"]) if not bit(r["words"], b)] if r else []
                if len(clear) != 1:
                    failures.append("%s: element %s cleared bits %s" % (p["name"], (si, ki, d, k), clear))
                    continue
                bits.append([si, KIND_NAMES[ki], d, k, clear[0]])
            bits.sort(key=lambda e: e[4])
            if [e[4] for e in bits] != list(range(len(els))) or [tuple(e[:4]) for e in bits] != [(si, KIND_NAMES[ki], d, k) for si, ki, d, k in els]:
                failures.append("%s: the bits are not C0.8's order: %s" % (p["name"], bits))
            maps.append({"name": p["name"], "stages": [s["stage"] for s in p["stages"]], "bits": bits, "total": len(els),
                         "words": (len(els) + 31) // 32})
            print("%s: %d elements, %d words, numbered as C0.8 says" % (p["name"], len(els), (len(els) + 31) // 32))
    if failures:
        print("\n".join("FAIL: " + f for f in failures))
        sys.exit(1)
    if a.json_out:
        a.json_out.mkdir(parents=True, exist_ok=True)
        (a.json_out / "presence-map.json").write_text(json.dumps({"programs": maps}, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        print("wrote", a.json_out / "presence-map.json")
    print("PASS: no VK_NULL_HANDLE where the stand-ins are made, each the declared class and format, the presence bits exactly at "
          "them in C0.8's order; with nullDescriptor and codecs off the writes are B2's")


if __name__ == "__main__":
    main()
