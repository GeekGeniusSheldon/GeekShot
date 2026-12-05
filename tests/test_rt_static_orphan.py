"""The ray tracing scene's static shadow map casters do not outlive their area into one that draws no batch of its own.

gpu/vk/vk_rt_scene.cpp keeps the static shadow map's casters until another area's batch. Past a loading screen into an
area that draws none (walking out of the Market, 58 of its casters were kept in the next scene, at the Market's
places), statics_orphaned lets the rest go once one noted before the gap was let go by its streams' writes (another area
loaded) and no batch came in kStaticWait frames. This checks, from the source text:

  - begin_frame marks each gap (gap_at, gap_from) and starts its count of statics let go (gap_stale = 0);
  - the stale-stream guard counts the statics noted before the gap it lets go;
  - the frame's placement asks statics_orphaned before the statics are placed, and lets the set go with let_statics_go;
  - compiled: statics_orphaned over the cases (a pause that wrote nothing, a batch during or after the loading screen,
    the wait not over, an empty set, the Market's walk).

    python -I -B tests/test_rt_static_orphan.py [--cxx CXX]
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
SCENE = ROOT / "gpu" / "vk" / "vk_rt_scene.cpp"

C_COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)


def blank(text):
    return C_COMMENT.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)


def source_problems(scene):
    code = blank(scene)
    bad = []
    m = re.search(r"void begin_frame\(State& S, uint64_t frame\) \{(.*?)\n\}", code, re.S)
    if not m:
        bad.append("begin_frame not found")
    else:
        gap = re.search(r"if \(frame != S\.frame \+ 1\)([^;]*);", m.group(1))
        if not gap or not all(s in gap.group(1) for s in ("S.gap_from = S.scene_frame", "S.gap_at = frame", "S.gap_stale = 0")):
            bad.append("begin_frame does not mark the gap (gap_from, gap_at) and restart gap_stale")
    if not re.search(r"S\.statics_gone\.push_back\([^;]*S\.gap_stale \+= before_gap;", code):
        bad.append("the stale-stream guard does not count the statics noted before the gap it lets go")
    call = code.find("if (statics_orphaned(S.frame, S.gap_at, S.gap_from, S.static_frame, S.gap_stale,")
    erase = code.find("if (!S.statics_gone.empty()) {")
    if call < 0:
        bad.append("the placement does not ask statics_orphaned")
    elif erase < 0 or call > erase or "let_statics_go(S);" not in code[call:erase]:
        bad.append("statics_orphaned is not asked before the statics are placed, or does not let the set go")
    if code.count("let_statics_go(S);") < 2:
        bad.append("the batch's own let-go and the orphaned one no longer share let_statics_go")
    return bad


HELPER = re.compile(r"constexpr uint64_t kStaticWait = \d+;.*?\n\}\n", re.S)

CASES = r"""
#include <cstdint>
#include <cstdio>
using std::uint64_t;
%s
struct Case { const char* name; uint64_t frame, gap_at, gap_from, static_frame, gap_stale, statics; bool go; };
int main() {
    const Case cases[] = {
        // (the Market's walk: the scene before at 7347, play again at 7454, 1528 written, the last batch at 7300)
        {"the Market's walk, the wait over", 7454 + kStaticWait, 7454, 7347, 7300, 1528, 58, true},
        {"the Market's walk, still waiting", 7454 + kStaticWait - 1, 7454, 7347, 7300, 1528, 58, false},
        {"a pause that wrote nothing", 9000, 8000, 7990, 7000, 0, 1586, false},
        {"a batch during the loading screen", 7500, 7400, 7347, 7420, 1528, 1600, false},
        {"a batch after it", 7600, 7454, 7347, 7500, 1528, 1600, false},
        {"nothing left", 7600, 7454, 7347, 7300, 1528, 0, false},
        {"the start", 100, 0, 0, 0, 0, 0, false},
    };
    int failed = 0;
    for (const Case& c : cases)
        if (statics_orphaned(c.frame, c.gap_at, c.gap_from, c.static_frame, c.gap_stale, c.statics) != c.go)
            printf("%%s\n", c.name), failed++;
    if (!failed) printf("ok\n");
    return failed;
}
"""


def compiled_problems(cxx, scene):
    m = HELPER.search(scene)
    if not m:
        return ["kStaticWait and statics_orphaned were not found in vk_rt_scene.cpp"]
    with tempfile.TemporaryDirectory() as tmp:
        cpp, exe = Path(tmp) / "orphan.cpp", Path(tmp) / "orphan.exe"
        cpp.write_text(CASES % m.group(0), encoding="utf-8")
        r = subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)], capture_output=True, text=True)
        if r.returncode:
            return ["statics_orphaned did not compile:\n" + r.stdout + r.stderr]
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode or r.stdout.strip() != "ok":
            return ["statics_orphaned is wrong for: " + r.stdout.strip().replace("\n", ", ")]
    return []


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--cxx", default="g++")
    args = ap.parse_args()
    scene = SCENE.read_text(encoding="utf-8")
    failed = source_problems(scene)
    for name, old, new in [("the gap count not restarted", ", S.gap_stale = 0;", ";"),
                           ("the guard's count taken out", ", S.gap_stale += before_gap;", ";"),
                           ("the placement's ask taken out", "if (statics_orphaned(S.frame,", "if (false && statics_orphaned(S.frame,")]:
        assert old in scene, name
        if not source_problems(scene.replace(old, new, 1)):
            failed.append("the broken variant '%s' was not caught" % name)
    failed += compiled_problems(args.cxx, scene)
    if failed:
        print("FAIL: test_rt_static_orphan\n  " + "\n  ".join(failed))
        return 1
    print("PASS: the static shadow map's casters let go past a loading screen into an area with no batch (and kept over a "
          "pause, a batch during or after the loading screen)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
