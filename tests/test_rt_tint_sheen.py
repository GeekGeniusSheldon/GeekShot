"""A tinted program's emission record carries its own light: c5[106] x 30 x its sphere map's mean.

The rupees' lit program (a5ab9e9efb5f0553) adds c5[106] x (30 x a sphere map's colour + a small glow) to its lit sum (its
Eden IR), so an on-screen rupee is far brighter than its albedo lit flat. A reflection's ray that hits it off the screen
reads its emission record (the materials' second block), so gpu/vk/vk_rt_scene.cpp's tinted_sheen gives a tinted slot an
emission job over that texture: shaders/rt_scene_emission.comp in its colour mode (scale.w 2). This checks, from the source:

  - tinted_material asks tinted_sheen for the slot it makes;
  - tinted_sheen scales by 30 x c5[106] (word 106), refuses an intensity outside (0, 10], skips the albedo, and marks the
    job's scale.w 2;
  - rt_scene_emission.comp in that mode averages all three channels and writes the record's w as 2 (the self-lit mark);
  - rt_scene_mean.comp leaves an already marked record, so the order of the two jobs does not matter.

Each check is run on broken copies too and must catch every one.

    python -I -B tests/test_rt_tint_sheen.py
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
SCENE = ROOT / "gpu" / "vk" / "vk_rt_scene.cpp"
MEAN = ROOT / "gpu" / "vk" / "shaders" / "rt_scene_mean.comp"
EMISSION = ROOT / "gpu" / "vk" / "shaders" / "rt_scene_emission.comp"


def blank(text):
    return re.sub(r"//[^\n]*|/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)


def problems(scene, mean, emission):
    code, mean_c, em = blank(scene), blank(mean), blank(emission)
    bad = []
    tm = re.search(r"void tinted_material\(.*?\n\}", code, re.S)
    if not tm or "tinted_sheen(S, s, fs, p, slot, td.cbuf_index, td.cbuf_offset);" not in tm.group(0):
        bad.append("tinted_material does not ask tinted_sheen for its slot")
    ts = re.search(r"void tinted_sheen\(.*?\n\}", code, re.S)
    if not ts:
        bad.append("tinted_sheen not found")
    else:
        body = ts.group(0)
        if "stage_cbuf_word(s, fs, 5, 106 * 4)" not in body:
            bad.append("tinted_sheen does not read c5[106]")
        if "job.scale[i] = 30.0f * intensity;" not in body:
            bad.append("tinted_sheen does not scale by 30 x c5[106]")
        if "intensity <= 0 || intensity > 10) return;" not in body:
            bad.append("tinted_sheen takes an intensity outside (0, 10]")
        if "job.scale[3] = 2.0f;" not in body:
            bad.append("tinted_sheen does not mark its job's colour mode")
        if "td.cbuf_offset == albedo_offset" not in body:
            bad.append("tinted_sheen may take the albedo itself")
        if "S.emission_jobs.push_back(job);" not in body:
            bad.append("tinted_sheen queues no emission job")
    if "const bool colour = pc.scale.w > 1.5;" not in em or "sum += colour ? t : t.xxx;" not in em or \
            "colour ? 2.0 : 1.0)" not in em:
        bad.append("rt_scene_emission.comp has no colour mode writing a marked record")
    if "materials.m[4096u + pc.slot].w < 1.5" not in mean_c:
        bad.append("rt_scene_mean.comp overwrites a record already marked")
    return bad


def main():
    scene = SCENE.read_text(encoding="utf-8")
    mean = MEAN.read_text(encoding="utf-8")
    emission = EMISSION.read_text(encoding="utf-8")
    failed = problems(scene, mean, emission)
    for name, old, new, which in [
        ("not asked", "tinted_sheen(S, s, fs, p, slot, td.cbuf_index, td.cbuf_offset);", ";", "scene"),
        ("scale 1", "job.scale[i] = 30.0f * intensity;", "job.scale[i] = intensity;", "scene"),
        ("no range check", "intensity <= 0 || intensity > 10) return;", "false) return;", "scene"),
        ("no mark", "job.scale[3] = 2.0f;", "job.scale[3] = 0.0f;", "scene"),
        ("red channel only", "sum += colour ? t : t.xxx;", "sum += t.xxx;", "emission"),
        ("record not marked", "colour ? 2.0 : 1.0)", "1.0)", "emission"),
        ("mark overwrites", "materials.m[4096u + pc.slot].w < 1.5", "true", "mean"),
    ]:
        src = {"scene": scene, "mean": mean, "emission": emission}[which]
        assert old in src, name
        broken = src.replace(old, new, 1)
        args = {"scene": scene, "mean": mean, "emission": emission}
        args[which] = broken
        if not problems(args["scene"], args["mean"], args["emission"]):
            failed.append("the broken variant '%s' was not caught" % name)
    if failed:
        print("FAIL: test_rt_tint_sheen\n  " + "\n  ".join(failed))
        return 1
    print("PASS: a tinted program's own light (the rupees' sphere map x 30 x c5[106]) in its emission record, marked, kept by the "
          "mean; broken variants caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
