"""A material block whose glow words are all their defaults is no light.

gpu/vk/vk_rt_scene.cpp's emission_note writes a glow record for a draw of the lantern family (its fragment stage indexes c5
at run time). Link and the Know-It-All house's trunk are drawn by that family with intensity, power, radius and colour all
exactly 1, and got a grey 0.5 glow (tlase showed them white). emission_note returns for such a block. This checks, from the source text, that the check is there, comes before the record is written,
and that a broken copy is caught.

    python -I -B tests/test_rt_emission_defaults.py
"""
from pathlib import Path
import re
import sys

SCENE = Path(__file__).resolve().parents[1] / "gpu" / "vk" / "vk_rt_scene.cpp"
CHECK = "if (intensity == 1 && power == 1 && w(72) == 1 && c[0] == 1 && c[1] == 1 && c[2] == 1) return;"


def problems(scene):
    m = re.search(r"void emission_note\(State& S.*?\n\}", scene, re.S)
    if not m:
        return ["emission_note not found"]
    body, bad = m.group(0), []
    at, job = body.find(CHECK), body.find("S.emission_jobs.push_back(job);")
    if at < 0 or job < 0 or at > job:
        bad.append("emission_note does not refuse a block of default glow words before writing its record")
    return bad


def main():
    scene = SCENE.read_text(encoding="utf-8")
    failed = problems(scene)
    if not problems(scene.replace(CHECK, "", 1)):
        failed.append("the broken variant 'check dropped' was not caught")
    if failed:
        print("FAIL: test_rt_emission_defaults\n  " + "\n  ".join(failed))
        return 1
    print("PASS: a block of default glow words writes no glow record; broken variant caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
