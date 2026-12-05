"""A tinted material's record carries its tint: the rupees' green and blue, not their pale gem texture's grey.

gpu/vk/vk_rt_scene.cpp's material records are an albedo texture's mean (shaders/rt_scene_mean.comp), what a reflection's or
GI's hit off the kept picture is lit with. A rupee's lit program (a5ab9e9efb5f0553) takes its albedo as saturate(texture x
c5[32..34]) (its Eden IR); the green and the blue rupee share one model and texture, and only that colour tells them apart.
So material_tint reads the colour for the programs known to multiply by it (kTintProgram, the rupees':
other programs' blocks hold other things there), tinted_material keeps a slot a texture and tint, by geometry and object
block, and scene_tlas places an instance with that slot ahead of its geometry's own. This checks, from the source text:

  - rt_scene_mean.comp multiplies the mean's rgb by its push constants' tint, and the pipeline's range holds it (32 bytes);
  - the dispatch pushes the job's tint;
  - material_tint's program is the rupees', and it refuses parts outside 0 to 1;
  - material_note asks material_tint before the geometry's record and hands a tinted draw to tinted_material;
  - a note keeps its object block's address, and the placement looks the tinted slot up by geometry and that address first.

Each check is run on broken copies too and must catch every one.

    python -I -B tests/test_rt_material_tint.py
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
SCENE = ROOT / "gpu" / "vk" / "vk_rt_scene.cpp"
MEAN = ROOT / "gpu" / "vk" / "shaders" / "rt_scene_mean.comp"


def blank(text):
    return re.sub(r"//[^\n]*|/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)


def problems(scene, mean):
    code, shader = blank(scene), blank(mean)
    bad = []
    if "uniform P { uint slot, pad0, pad1, pad2; vec4 tint; } pc;" not in shader or \
            "materials.m[pc.slot] = vec4(mean.rgb * pc.tint.rgb, mean.a);" not in shader:
        bad.append("rt_scene_mean.comp does not multiply the mean by the pushed tint")
    mm = re.search(r"bool make_mean\(State& S\) \{.*?\n\}", code, re.S)
    if not mm or "const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};" not in mm.group(0):
        bad.append("the mean's pipeline layout does not hold the tint (32 bytes)")
    if not re.search(r"pc\{j\.slot, \{\}, \{j\.tint\[0\], j\.tint\[1\], j\.tint\[2\], tinted \? 2\.0f : 1\.0f\}\};\s*vkCmdPushConstants\(cmd, S\.mean_layout, "
                     r"VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc\);", code):
        bad.append("the mean's dispatch does not push the job's tint")
    # (a tinted record marks its emission record 0 0 0 2, a program that shades itself: the reflections take its colour from the
    # kept picture where it is on it; the mean's descriptor covers both blocks for it)
    if "materials.m[4096u + pc.slot] = vec4(0.0, 0.0, 0.0, 2.0);" not in shader or "pc.tint.w > 1.5" not in shader:
        bad.append("rt_scene_mean.comp does not mark a tinted record's emission record")
    if not re.search(r"const bool tinted = j\.tint\[0\] != 1\.0f \|\| j\.tint\[1\] != 1\.0f \|\| j\.tint\[2\] != 1\.0f;", code):
        bad.append("the mean's dispatch does not tell a tinted job")
    m = re.search(r"bool material_tint\(.*?\n\}", code, re.S)
    if not m:
        bad.append("material_tint not found")
    else:
        body = m.group(0)
        if "constexpr uint64_t kTintProgram = 0xa5ab9e9efb5f0553ull;" not in body or "program != kTintProgram" not in body:
            bad.append("material_tint's program is not the rupees'")
        if "f < 0 || f > 1) return false;" not in body:
            bad.append("material_tint takes parts outside 0 to 1")
    note = re.search(r"void material_note\(State& S.*?\n\}", code, re.S)
    if not note:
        bad.append("material_note not found")
    else:
        body = note.group(0)
        ask = body.find("material_tint(s, *fs, p.key, t)) return tinted_material(S, s, *fs, p, gh, t);")
        own = body.find("if (m.slot) return void(S.st_mat[1]++);")
        if ask < 0 or own < 0 or ask > own:
            bad.append("material_note does not hand a tinted draw to tinted_material before the geometry's record")
    if "n.object = s.ubo[0][1].addr;" not in code:
        bad.append("a note does not keep its object block's address")
    if not re.search(r"S\.object_material\.find\(mix\(GeoHash\{\}\(n\.g\), n\.object\)\)", code) or \
            "in.instanceCustomIndex = tinted != S.object_material.end() ? tinted->second :" not in code:
        bad.append("the placement does not take the tinted slot by geometry and object block first")
    if "S.object_material[okey] = slot" not in code:
        bad.append("tinted_material does not keep its slot by geometry and object block")
    return bad


def main():
    scene = SCENE.read_text(encoding="utf-8")
    mean = MEAN.read_text(encoding="utf-8")
    failed = problems(scene, mean)
    for name, old, new, which in [
        ("the shader's tint dropped", "vec4(mean.rgb * pc.tint.rgb, mean.a)", "mean", "mean"),
        ("the push range back to 4", "VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};   // (the slot", "VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};   // (the slot", "scene"),
        ("every program tinted", "program != kTintProgram", "false", "scene"),
        ("no range check", "f < 0 || f > 1) return false;", "false) return false;", "scene"),
        ("the object's address not kept", "n.object = s.ubo[0][1].addr;", "n.object = 0;", "scene"),
        ("the placement's lookup dropped", "in.instanceCustomIndex = tinted != S.object_material.end() ? tinted->second :",
         "in.instanceCustomIndex = false ? 0u :", "scene"),
    ]:
        src = mean if which == "mean" else scene
        assert old in src, name
        broken = src.replace(old, new, 1)
        if not (problems(scene, broken) if which == "mean" else problems(broken, mean)):
            failed.append("the broken variant '%s' was not caught" % name)
    if failed:
        print("FAIL: test_rt_material_tint\n  " + "\n  ".join(failed))
        return 1
    print("PASS: tinted material records (the rupees' green and blue): the mean times the pushed tint, slots by texture and "
          "tint, placed by geometry and object block; broken variants caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
