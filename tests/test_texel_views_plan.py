"""The texel_views lambda's plans, piece views and stand-in formats (TexelDesc; no game, no GPU).

The lambda (gpu/vk/vk_draw.cpp build_descriptors) is cut with the rest of the descriptor build (tests/null_descriptors_test.cpp) and
run with the real texel_plan / texel_plan_native (vk_shader.cpp) over MoltenVK 1.4.2's buffer features (tests/moltenvk_142_formats.txt).
It checks:
  - a count-1 descriptor takes texel_plan, an array texel_plan_native; the native format is the bound one's; declared is d.format
    for a storage texel buffer, Typeless for a uniform one;
  - an absent element's zero view is of the format the variant's texel answer declares: every carrier codec, NativeUint,
    NativeSint, Native and none, at a texture buffer, an untyped image buffer (integer or not) and a typed one;
  - a segmented variant's count-1 descriptor (its SegSig TexBuf / ImgBuf entry) writes P piece views, in order, one presence bit;
  - a piece failure makes the whole descriptor absent: every slot the stand-in, its bit clear (nullDescriptor: every slot
    VK_NULL_HANDLE, never part of an array);
  - with texel codecs off and nullDescriptor, writes byte-identical to the B2 cut (--base-tree);
  - cross-check with TexelCodec's emitted modules (--modules: codec-*.spv, codecseg-*.spv): for each codec, the view this lambda
    binds (format, and its texels' numeric type) matches the module's OpTypeImage at the texture buffer and the image buffers.

    python -I -B tests/test_texel_views_plan.py --cxx clang++ --headers <Vulkan-Headers include> [--base-tree <B2 archive>]
        [--modules reports/TexelCodec-files/commit-arm64/modules] [--arch x86_64]
"""
import argparse
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import texel_desc_cut as cut  # noqa: E402

RUN_ALL_ARGS = ['--cxx', '{cxx}', '--headers', '{vulkan_headers}']

ROOT = Path(__file__).resolve().parents[1]
MODULES = ROOT.parent / "reports/TexelCodec-files/commit-arm64/modules"   # (the lane's receipts, when the tree is a longshot-wt worktree)
R8_UINT, R16_UINT, R32_UINT, R32_SINT, R32_SFLOAT = 13, 74, 98, 99, 100
TYPED = {1: 13, 2: 14, 3: 74, 4: 75, 5: 98, 6: 101, 7: 107}
CARRIER = {3: R32_UINT, 4: R8_UINT, 5: R8_UINT, 6: R8_UINT, 7: R8_UINT, 8: R16_UINT, 9: R16_UINT, 10: R16_UINT, 11: R16_UINT, 12: R16_UINT}
# (TexelCodec names as the modules have them -> the native VkFormat a texture of that codec has)
NATIVE = {"rgb32_float": 106, "rgb8_unorm": 23, "rgb8_snorm": 24, "rgb8_uint": 27, "rgb8_sint": 28, "r5g6b5": 4, "b5g6r5": 5,
          "a1r5g5b5": 8, "b5g5r5a1": 7, "a4b4g4r4": 1000340001, "native_uint": 98, "native_sint": 99}
FORMAT_NAME = {R8_UINT: "R8ui", R16_UINT: "R16ui", R32_UINT: "R32ui"}


def zero_format(storage, answer, declared, integer):
    if storage and declared:
        return TYPED[declared]
    if answer in CARRIER:
        return CARRIER[answer]
    if answer == 1:
        return R32_UINT
    if answer == 2:
        return R32_UINT if storage else R32_SINT
    return (R32_UINT if integer else R32_SFLOAT) if storage else R32_SFLOAT


def records(out, tag):
    return [r for t, r in out if t == tag]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, default=ROOT)
    ap.add_argument("--base-tree", type=Path)
    ap.add_argument("--headers", type=Path, required=True)
    ap.add_argument("--cxx", default="g++")
    ap.add_argument("--arch", choices=("arm64", "x86_64"))
    ap.add_argument("--modules", type=Path, default=MODULES if MODULES.is_dir() else None)
    a = ap.parse_args()
    failures = []
    with tempfile.TemporaryDirectory(prefix="texel-views-plan-") as temp:
        exes = cut.build_fixture(a.source.resolve(), a.base_tree.resolve() if a.base_tree else None, a.cxx, a.headers, a.arch, temp)
        run = lambda which, spec: cut.run_spec(exes[which], spec, a.arch)  # noqa: E731

        # ---- which plan, with what ----
        out = run("new", "mode made 1\nmode gate 1\nprogram plans compute 1\nstage compute\ntb 1\ntb 2\nib 1 5 1\nib 1 0 0\n"
                         "el 0 tb 0 0 fmt:106\nel 0 tb 1 0 fmt:106\nel 0 tb 1 1 fmt:98\nel 0 ib 0 0 fmt:106\nel 0 ib 1 0 fmt:23\nbuild\n")
        plans = records(out, "CALLS")[0]["plans"]
        want = ["plan 106 0 0 -> 98 3", "native 106 0 0 -> 100 0", "native 98 0 0 -> 98 0", "plan 106 5 1 -> 98 0", "plan 23 0 1 -> 13 4"]
        if plans != want:
            failures.append("plans %s, not %s" % (plans, want))
        writes = records(out, "WRITE")
        array = writes[1]["items"]
        if array[0] != "zero:100:u" or not array[1].endswith(":98:u"):
            failures.append("the array's elements %s: an RGB32F element has no codec (zero view), an R32_UINT one its own view" % array)
        pres = records(out, "PRESENCE")[0]
        if pres["words"][0] != 0b11101:
            failures.append("plans: presence %s (the array's RGB32F element absent)" % pres)
        print("plans: %s" % plans)

        # ---- the zero view's format from the variant's answer, every row ----
        lines = ["mode made 1", "mode gate 1", "program zeros compute 1", "stage compute"]
        cases = []   # (kind, desc, answer, declared, integer)
        tb = ib = 0
        for answer in list(range(13)) + [None]:
            lines.append("tb 1")
            cases.append(("tb", tb, answer, 0, 0))
            tb += 1
            for integer in (0, 1):
                lines.append("ib 1 0 %d" % integer)
                cases.append(("ib", ib, answer, 0, integer))
                ib += 1
        for declared in range(1, 8):
            lines.append("ib 1 %d 1" % declared)
            cases.append(("ib", ib, 0, declared, 1))
            ib += 1
        for kind, desc, answer, declared, integer in cases:
            lines.append("el 0 %s %d 0 unbound" % (kind, desc))
            if answer is not None:
                lines.append("answer 0 %s %d %d" % (kind, desc, answer))
        lines.append("build")
        out = run("new", "\n".join(lines) + "\n")
        writes = records(out, "WRITE")
        texbufs = [w for w in writes if w["type"] == 4]
        imgbufs = [w for w in writes if w["type"] == 5]
        for kind, desc, answer, declared, integer in cases:
            w = (texbufs if kind == "tb" else imgbufs)[desc]
            want = "zero:%d:%s" % (zero_format(kind == "ib", 0xFF if answer is None else answer, declared, integer), "s" if kind == "ib" else "u")
            if w["items"] != [want]:
                failures.append("zero view %s %d (answer %s, declared %d, integer %d): %s, not %s" % (kind, desc, answer, declared, integer,
                                                                                                 w["items"], want))
        print("zero views: %d rows" % len(cases))

        # ---- piece views in order; a failed piece makes the descriptor absent ----
        spec = ("program pieces compute 1\nstage compute\ntb 1\nib 1 0 0\ntb 1\nseg 0 tb 0 3\nseg 0 ib 0 2\nseg 0 tb 1 3\n"
                "answer 0 tb 1 3\nel 0 tb 0 0 fmt:106\nel 0 ib 0 0 fmt:23\nel 0 tb 1 0 fmt:106:pieces-fail\nbuild\n")
        for made in (1, 0):
            out = run("new", "mode made %d\nmode gate 1\n" % made + spec)
            writes = records(out, "WRITE")
            calls = records(out, "CALLS")[0]
            if [w["count"] for w in writes] != [3, 3, 2]:
                failures.append("made %d: descriptor counts %s, not the entries' pieces" % (made, [w["count"] for w in writes]))
                continue
            first, failed, storage = writes[0]["items"], writes[1]["items"], writes[2]["items"]
            if [x.split(":")[2] for x in first] != ["0/3", "1/3", "2/3"] or any(not x.endswith(":98:u") for x in first):
                failures.append("made %d: the texture buffer's pieces %s" % (made, first))
            if [x.split(":")[2] for x in storage] != ["0/2", "1/2"] or any(not x.endswith(":13:s") for x in storage):
                failures.append("made %d: the image buffer's pieces %s" % (made, storage))
            if failed != (["zero:98:u"] * 3 if made else ["null"] * 3):
                failures.append("made %d: a failed piece array %s (never part of one)" % (made, failed))
            if len(calls["pieces"]) != 3:
                failures.append("made %d: texel_piece_views asked %s" % (made, calls["pieces"]))
            if made and records(out, "PRESENCE")[0] != {"bits": 3, "words": [0b101]}:
                failures.append("pieces: presence %s: one bit a descriptor (texture buffers, then image buffers), the failed one clear" % records(out, "PRESENCE")[0])
        print("pieces: in order, one bit each, a failure absent whole")

        # ---- texel codecs off, nullDescriptor: B2's writes ----
        if exes["base"]:
            spec = ("program b2 graphics 1\nstage vertex\ntb 1\ntb 3\nib 1 5 1\nib 1 0 0\nstage fragment\ntb 1\nib 2 0 1\n"
                    "el 0 tb 0 0 fmt:106\nel 0 tb 1 1 unbound\nel 0 tb 1 2 fmt:98:fail\nel 0 ib 1 0 fmt:23\nel 1 tb 0 0 unresolved\n"
                    "el 1 ib 0 1 fmt:133\nbuild\n")
            new = records(run("new", "mode made 0\nmode gate 0\n" + spec), "WRITE")
            base = records(run("base", spec), "WRITE")
            if new != base:
                failures.append("codecs off, nullDescriptor: writes differ from B2's:\n  new  %s\n  base %s" % (new, base))
            print("codecs off, nullDescriptor: %d writes byte-identical to the B2 cut" % len(new))
        else:
            print("codecs off, nullDescriptor: no --base-tree given, not compared")

        # ---- the emitted modules' image types against the views bound ----
        if a.modules:
            n = 0
            for name, native in sorted(NATIVE.items()):
                out = run("new", "mode made 1\nmode gate 1\nprogram m compute 1\nstage compute\ntb 1\nib 1 0 0\nib 1 0 0\n"
                                 "el 0 tb 0 0 fmt:%d\nel 0 ib 0 0 fmt:%d\nel 0 ib 1 0 fmt:%d\nbuild\n" % (native, native, native))
                plans = [p.split(" -> ")[1].split() for p in records(out, "CALLS")[0]["plans"]]
                (tview, tcodec), (iview, icodec) = (int(plans[0][0]), int(plans[0][1])), (int(plans[1][0]), int(plans[1][1]))
                carrier = tcodec >= 3
                for module, counts in (("codec-%s.spv" % name, (1, 1, 1)), ("codecseg-%s.spv" % name, (3, 2, 4))):
                    images = cut.spirv_images((a.modules / module).read_bytes())
                    tex = images[2][0]
                    want_t = {"dim": cut.DIM_BUFFER, "sampled": "s32" if tcodec == 2 else "u32", "sampled_mode": 1, "format": "Unknown",
                              "count": counts[0]}
                    if tex != want_t:
                        failures.append("%s: texture buffer %s, not %s (the view bound: format %d, codec %d)" % (module, tex, want_t, tview, tcodec))
                    want_view = {3: 98, 4: 13, 5: 13, 6: 13, 7: 13}.get(tcodec, 74 if carrier else native)
                    if tview != want_view:
                        failures.append("%s: the lambda binds format %d at the texture buffer, the module reads %d's" % (module, tview, want_view))
                    if carrier:
                        for b, count in ((3, counts[1]), (4, counts[2])):
                            img = images[b][0]
                            want_i = {"dim": cut.DIM_BUFFER, "sampled": "u32", "sampled_mode": 2, "format": FORMAT_NAME[iview], "count": count}
                            if img != want_i or icodec != tcodec:
                                failures.append("%s: image buffer %d %s, not %s (the view bound: format %d)" % (module, b, img, want_i, iview))
                    n += 1
            print("modules: %d (%s) matched the views bound" % (n, a.modules))
        else:
            print("modules: no --modules folder: the cross-check with TexelCodec's emitted modules not run")
    if failures:
        print("\n".join("FAIL: " + f for f in failures))
        sys.exit(1)
    print("PASS: the lambda's plans, stand-in formats and piece views are as specified, and B2's writes with codecs off")


if __name__ == "__main__":
    main()
