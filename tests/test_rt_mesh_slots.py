"""The ray tracing scene's mesh draws give their count slots back, so capture never stops in a long session.

gpu/vk/vk_rt_scene.cpp captures mesh-shader draws (grass, ferns), the static shadow map's mesh draws and transform-feedback
draws, each into a slot of a counts buffer (kMeshSlots). The slots were only ever handed out: after about a thousand keys
(each area's static shadow map takes new ones) every later capture returned at once and the foliage left the top level for
the rest of the session. MeshSlots now takes a slot let go again once kMeshSlotQuiet frames have passed (the frames that may
still write or read it back). This checks, from the source text:

  - the three captures take their slot from MeshSlots (none counts one up by hand) and drop their entry when none is left;
  - let_mesh_go gives the slot back, and both let-gos (let_statics_go, the idle eviction in scene_present) use it;
  - compiled: MeshSlots over the cases (every slot taken once, a slot given back not reused too soon, then reused, and fifty
    areas of 300 draws each never running out).

    python -I -B tests/test_rt_mesh_slots.py [--cxx CXX]
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import between  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
SCENE = ROOT / "gpu" / "vk" / "vk_rt_scene.cpp"

C_COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)


def blank(text):
    return C_COMMENT.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)


def source_problems(scene):
    code = blank(scene)
    bad = []
    if re.search(r"\+\+\s*[SM]\.mesh_slots|mesh_slots\s*\+\+|mesh_slots \+ 1", code):
        bad.append("a capture counts its slot up by hand instead of taking it from MeshSlots")
    takes = re.findall(r"if \(!e\.slot && !\(e\.slot = ([SM])\.mesh_slots\.take\((?:frame|texture_frame_no\(\))\)\)\) return void\(\1\.meshes\.erase\(key\)\);", code)
    if len(takes) != 3:
        bad.append("not all three captures take their slot from MeshSlots and drop the entry when none is left (%d found)" % len(takes))
    go = re.search(r"void let_mesh_go\(State& S, MeshEntry& e\) \{(.*?)\n\}", code, re.S)
    if not go or "S.mesh_slots.give(e.slot," not in go.group(1) or "e.slot = 0" not in go.group(1):
        bad.append("let_mesh_go does not give the slot back")
    statics = re.search(r"void let_statics_go\(State& S\) \{(.*?)\n\}", code, re.S)
    if not statics or "let_mesh_go(S, it->second);" not in statics.group(1):
        bad.append("let_statics_go does not let its mesh draws go through let_mesh_go")
    if not re.search(r"let_mesh_go\(S, e\);\s*it = S\.meshes\.erase\(it\);", code):
        bad.append("the idle eviction does not let an entry go through let_mesh_go and erase it")
    return bad


CASES = r"""
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>
using std::uint32_t;
using std::uint64_t;
%s
static_assert(kMeshSlotWords > 0);
int main() {
    int failed = 0;
    {   // (every slot taken once: 1 to kMeshSlots - 1, then none)
        MeshSlots m;
        uint32_t last = 0, n = 0;
        while (uint32_t s = m.take(1)) last = s, n++;
        if (n != kMeshSlots - 1 || last != kMeshSlots - 1) printf("every slot once: %%u taken, the last %%u\n", n, last), failed++;
        m.give(7, 100);
        if (m.take(100 + MeshSlots::kMeshSlotQuiet - 1) != 0) printf("a slot given back reused too soon\n"), failed++;
        if (m.take(100 + MeshSlots::kMeshSlotQuiet) != 7) printf("a slot given back not reused once quiet\n"), failed++;
        if (m.take(1000) != 0) printf("a slot given twice\n"), failed++;
        m.give(0, 1);
        if (m.take(1000) != 0) printf("slot 0 (none) given back\n"), failed++;
    }
    {   // (a long session: fifty areas, each taking 300 slots and letting the last area's go when the next loads)
        MeshSlots m;
        std::vector<uint32_t> held;
        uint64_t frame = 0;
        for (int area = 0; area < 50; area++) {
            for (uint32_t s : held) m.give(s, frame);
            held.clear();
            frame += 30;   // (a loading screen)
            for (int i = 0; i < 300; i++) {
                const uint32_t s = m.take(frame);
                if (!s) { printf("area %%d ran out of slots at draw %%d\n", area, i); failed++; break; }
                held.push_back(s);
            }
            frame += 600;
        }
    }
    if (!failed) printf("ok\n");
    return failed;
}
"""


def compiled_problems(cxx, scene):
    piece = between(scene, "constexpr uint32_t kMeshSlots = 1024", "struct State {")
    with tempfile.TemporaryDirectory() as tmp:
        cpp, exe = Path(tmp) / "slots.cpp", Path(tmp) / "slots.exe"
        cpp.write_text(CASES % piece, encoding="utf-8")
        r = subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)], capture_output=True, text=True)
        if r.returncode:
            return ["MeshSlots did not compile:\n" + r.stdout + r.stderr]
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode or r.stdout.strip() != "ok":
            return ["MeshSlots is wrong: " + r.stdout.strip().replace("\n", ", ")]
    return []


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--cxx", default="g++")
    args = ap.parse_args()
    scene = SCENE.read_text(encoding="utf-8")
    failed = source_problems(scene)
    for name, old, new in [("let_mesh_go keeps the slot", "S.mesh_slots.give(e.slot, texture_frame_no()), e.slot = 0;", "e.slot = 0;"),
                           ("the eviction keeps the entry", "let_mesh_go(S, e);\n                it = S.meshes.erase(it);", "++it;"),
                           ("let_statics_go drops the BLAS alone", "let_mesh_go(S, it->second);\n        S.meshes.erase(it);",
                            "drop_blas(S, it->second.b);\n        S.meshes.erase(it);")]:
        assert old in scene, name
        if not source_problems(re.sub(r"\s+".join(re.escape(x) for x in old.split()), new, scene)):
            failed.append("the broken variant '%s' was not caught" % name)
    broken = scene.replace("free[i] = free.back(), free.pop_back();\n                return slot;", "return slot;", 1)
    if broken == scene or not compiled_problems(args.cxx, broken):
        failed.append("the broken variant 'a slot handed out twice' was not caught")
    failed += compiled_problems(args.cxx, scene)
    if failed:
        print("FAIL: test_rt_mesh_slots\n  " + "\n  ".join(failed))
        return 1
    print("PASS: the mesh draws' count slots are given back and taken again once quiet (fifty areas never run out)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
