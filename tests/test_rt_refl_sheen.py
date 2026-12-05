"""A gem's sphere map is traced: the rupees' shine reflects the scene instead of a fixed texture.

The rupees' lit program (a5ab9e9efb5f0553) has no environment lookup to replace for its shine: it adds c5[106] x 30 x a
sphere map (a 2D texture looked up by the view-space normal) to its lit sum. gpu/vk/rt_refl_spirv.h finds that lookup, a
plain 2D sample whose red, green and blue are each multiplied by the float constant 30, and calls rt_refl_sheen()
(shaders/rt_refl_lookup.frag) after it with the texel and the map's mean (a second lookup at level 16, its last). That traces
one mirror ray off the facet and brings the answer to the map's scale; a miss gives the texel back. This checks, from the
source:

  - the linker tells the lookup by the constant 30 (0x41f00000, a float) on all three of its components;
  - it samples the map's last level (16.0, 0x41800000) for its mean, and calls the lookup's rt_refl_sheen after;
  - it hands over the view-space normal the map's coordinate is made from (each fma's first operand), and rt_refl_sheen
    takes it (the facet's normal from the neighbours jumped from quad to quad as a rupee spun: noise);
  - rt_refl_sheen traces with roughness 0, puts the texel in over the same scale it takes the answer out by, and
    falls back to the texel when unusable;
  - the frame block's sheen words are in the shader and filled by vk_rt_refl.cpp (the constants kSheen, kSheenTint, kSheenShare).

Each check is run on broken copies too and must catch every one.

    python -I -B tests/test_rt_refl_sheen.py
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
LINK = ROOT / "gpu" / "vk" / "rt_refl_spirv.h"
FRAG = ROOT / "gpu" / "vk" / "shaders" / "rt_refl_lookup.frag"
REFL = ROOT / "gpu" / "vk" / "vk_rt_refl.cpp"


def blank(text):
    return re.sub(r"//[^\n]*|/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)


def problems(link, frag, refl):
    lc, fc, rc = blank(link), blank(frag), blank(refl)
    bad = []
    if "a[3] == 0x41f00000 && !ints.count(a[1])) thirties.insert(a[2]);" not in lc:
        bad.append("the linker does not know the float constant 30")
    if "if (bits == 7) gems.push_back(samples_2d[sample]);" not in lc:
        bad.append("the linker does not ask for all three components times 30")
    if "Out{globals}.op(OpConstant, {t_rough, last_level, 0x41800000u});" not in lc or \
            "o.op(OpImageSampleExplicitLod, {t_sample, mean, in[at + 3], in[at + 4], kLod, last_level});" not in lc:
        bad.append("the linker does not take the map's mean at its last level")
    if "o.op(OpFunctionCall, {id[lk.t_void], bound++, id[lk.sheen]});" not in lc:
        bad.append("the linker does not call rt_refl_sheen")
    if "o.op(OpCompositeConstruct, {t_sample, normal, nx, ny, zero, one});" not in lc or "o.op(OpStore, {id[lk.in_normal], none});" not in lc:
        bad.append("the linker does not hand over the map's view-space normal (or nothing where it is not found)")
    if 'name_is(a, count_, "rt_refl_sheen(", true)) sheen = a[1];' not in lc:
        bad.append("the lookup does not find rt_refl_sheen by name")
    m = re.search(r"void rt_refl_sheen\(\) \{.*?\n\}", fc, re.S)
    if not m:
        bad.append("rt_refl_sheen not found")
    else:
        body = m.group(0)
        if "rt_refl_in_rough = 0.0;" not in body:
            bad.append("rt_refl_sheen's ray is not a mirror's")
        if "texel.rgb / (unit * s * hue)" not in body or "rt_refl_out.rgb * s * unit;" not in body:
            bad.append("rt_refl_sheen's texel does not go in over the scale the answer comes out by")
        if ": texel;" not in body:
            bad.append("rt_refl_sheen does not fall back to the texel")
        if "rt_refl_in_normal.w > 0.5 && (bits & 4) == 0" not in body or "vec2(2.0, -2.0) * rt_refl_in_normal.xy" not in body:
            bad.append("rt_refl_sheen does not take the map's own normal")
        if "rt_refl_run();" not in body:
            bad.append("rt_refl_sheen does not trace")
    if "vec4 sheen;" not in fc or "float sheen[4];" not in rc:
        bad.append("the frame block has no sheen words")
    if "fb.sheen[0] = kSheen, fb.sheen[1] = kSheenTint, fb.sheen[2] = kSheenShare" not in rc:
        bad.append("vk_rt_refl.cpp does not fill the sheen words")
    if "constexpr float kSheen = 1.0f, kSheenTint = 1.0f, kSheenShare = 1.0f;" not in rc:
        bad.append("the sheen's gain, tint and share are not the constants 1")
    return bad


def main():
    files = {"link": LINK.read_text(encoding="utf-8"), "frag": FRAG.read_text(encoding="utf-8"), "refl": REFL.read_text(encoding="utf-8")}
    failed = problems(**files)
    for name, old, new, which in [
        ("any constant", "a[3] == 0x41f00000 && !ints.count(a[1])) thirties.insert(a[2]);", "true) thirties.insert(a[2]);", "link"),
        ("one component enough", "if (bits == 7) gems", "if (bits) gems", "link"),
        ("no call", "o.op(OpFunctionCall, {id[lk.t_void], bound++, id[lk.sheen]});", ";", "link"),
        ("no normal handed over", "o.op(OpCompositeConstruct, {t_sample, normal, nx, ny, zero, one});", ";", "link"),
        ("the facet's normal always", "rt_refl_in_normal.w > 0.5 && (bits & 4) == 0", "false", "frag"),
        ("rough ray", "rt_refl_in_rough = 0.0;", "rt_refl_in_rough = 0.5;", "frag"),
        ("texel not scaled", "texel.rgb / (unit * s * hue)", "texel.rgb", "frag"),
        ("block not filled", "fb.sheen[0] = kSheen, fb.sheen[1] = kSheenTint, fb.sheen[2] = kSheenShare", "fb.sheen[0] = 0", "refl"),
    ]:
        assert old in files[which], name
        broken = dict(files)
        broken[which] = files[which].replace(old, new, 1)
        if not problems(**broken):
            failed.append("the broken variant '%s' was not caught" % name)
    if failed:
        print("FAIL: test_rt_refl_sheen\n  " + "\n  ".join(failed))
        return 1
    print("PASS: a gem's sphere map (the rupees' shine) traced: found by its x 30, its mean at the last level, one mirror ray, "
          "the texel back on a miss; broken variants caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
