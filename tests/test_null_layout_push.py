"""The presence words pushed at PRESENCE_PUSH_OFFSET (96) (design T3, the push part; TexelDesc; no game, no GPU).

push_constants and push_presence are cut from gpu/vk/vk_draw.cpp with build_descriptors' presence handoff (tests/null_descriptors_test.cpp)
and run over draws and dispatches, the vkCmdPushConstants calls recorded. It checks:
  - a program with presence words pushes them at PRESENCE_PUSH_OFFSET (96), 4 bytes each, beside the 96-byte push, as its build set
    them (words it lacks pushed 0, words past presence_words not pushed);
  - a graphics program's words survive a dispatch between two of its draws (the second draw reuses its descriptors, builds nothing),
    and a build of another graphics program that never pushed (a skipped draw);
  - a mesh fallback draw pushes its program's graphics words both for its compute stages (fallback_record) and for its draw;
  - presence_words 0: exactly one 96-byte push (--base-tree: byte for byte).
--json-out DIR writes null-push.json: for W = 1..4, a draw sequence's pushed words (the GPU probe's TD6 input).

    python -I -B tests/test_null_layout_push.py --cxx clang++ --headers <Vulkan-Headers include> [--base-tree <B2 archive>] [--json-out DIR]
"""
import argparse
import json
from pathlib import Path
import random
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import texel_desc_cut as cut  # noqa: E402

RUN_ALL_ARGS = ['--cxx', '{cxx}', '--headers', '{vulkan_headers}']

ROOT = Path(__file__).resolve().parents[1]
OFF = 96   # (emit_spirv.h PRESENCE_PUSH_OFFSET, MESH_FALLBACK_PUSH_END: the push block's size too)


def words_of(hexbytes):
    raw = bytes.fromhex(hexbytes)
    return [int.from_bytes(raw[i:i + 4], "little") for i in range(0, len(raw), 4)]


def program(name, kind, words, counts):
    """a program of textures of these counts (one stage)"""
    stage = "compute" if kind == "compute" else "fragment"
    lines = ["program %s %s %d" % (name, kind, words), "stage " + stage]
    if kind == "fallback":
        lines = ["program %s fallback %d" % (name, words), "stage task_cs", "stage mesh_cs", "stage generated_vertex", "stage fragment"]
    lines += ["tex %d 2 0 0 0 %d" % (c, int(c > 1)) for c in counts]
    return lines


def absent(name_stage, elements):
    return ["el %d tex %d %d unbound" % (name_stage, d, k) for d, k in elements]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, default=ROOT)
    ap.add_argument("--base-tree", type=Path)
    ap.add_argument("--headers", type=Path, required=True)
    ap.add_argument("--cxx", default="g++")
    ap.add_argument("--arch", choices=("arm64", "x86_64"))
    ap.add_argument("--json-out", type=Path)
    a = ap.parse_args()
    failures = []
    with tempfile.TemporaryDirectory(prefix="null-layout-push-") as temp:
        exes = cut.build_fixture(a.source.resolve(), a.base_tree.resolve() if a.base_tree else None, a.cxx, a.headers, a.arch, temp)
        run = lambda which, spec: cut.run_spec(exes[which], spec, a.arch)  # noqa: E731

        def pushes(out):
            """each push call's records, in order: [(kind, [push, ...])]"""
            got, cur = [], []
            for tag, r in out:
                if tag == "PUSH":
                    cur.append(r)
                elif tag == "PUSHED":
                    got.append((r["kind"], sorted(cur, key=lambda c: c["offset"])))   # (the block, then the words)
                    cur = []
            return got

        # ---- the words at 96; a dispatch between; a skipped draw between; the fallback; padding and truncation ----
        spec = ["mode made 1", "mode gate 1"]
        spec += program("A", "graphics", 1, [3, 2]) + absent(0, [(0, 1)]) + ["build", "push draw"]
        spec += ["clear"] + program("C", "compute", 1, [2]) + absent(0, [(0, 0)]) + ["build", "push dispatch"]
        spec += ["select A", "push draw"]
        spec += ["clear"] + program("B", "graphics", 1, [2]) + absent(0, [(0, 0), (0, 1)]) + ["build"]
        spec += ["select A", "push draw"]
        spec += ["clear"] + program("F", "fallback", 1, [1, 2]) + ["el 3 tex 1 0 unbound", "build", "push fallback", "push draw"]
        spec += ["clear"] + program("P", "graphics", 3, [33]) + absent(0, [(0, 32)]) + ["build", "push draw"]
        spec += ["clear"] + program("T", "graphics", 1, [40]) + absent(0, [(0, 3), (0, 35)]) + ["build", "push draw"]
        got = pushes(run("new", "\n".join(spec) + "\n"))
        want = [("draw", [0b11101]), ("dispatch", [0b10]), ("draw", [0b11101]), ("draw", [0b11101]), ("fallback", [0b101]),
                ("draw", [0b101]), ("draw", [0xFFFFFFFF, 0, 0]), ("draw", [0xFFFFFFF7])]
        if len(got) != len(want):
            failures.append("%d push calls, not %d" % (len(got), len(want)))
        for i, ((kind, calls), (wkind, wwords)) in enumerate(zip(got, want)):
            if kind != wkind or len(calls) != 2:
                failures.append("push %d (%s): %d calls" % (i, kind, len(calls)))
                continue
            head, tail = calls
            if (head["offset"], head["size"]) != (0, OFF) or (tail["offset"], tail["size"]) != (OFF, 4 * len(wwords)):
                failures.append("push %d: %s then %s" % (i, (head["offset"], head["size"]), (tail["offset"], tail["size"])))
            if words_of(tail["bytes"]) != wwords:
                failures.append("push %d (%s): words %s, not %s" % (i, kind, [hex(w) for w in words_of(tail["bytes"])], [hex(w) for w in wwords]))
            if head["stages"] != tail["stages"] or head["layout"] != tail["layout"]:
                failures.append("push %d: the words pushed with other stages or another layout" % i)
        print("pushes: %d calls checked (96 bytes, and the words at 96)" % len(got))

        # ---- presence_words 0: B2's push ----
        spec0 = program("Z", "graphics", 0, [2]) + absent(0, [(0, 1)]) + ["build", "push draw", "push dispatch", "push fallback"]
        new0 = pushes(run("new", "mode made 1\nmode gate 1\n" + "\n".join(spec0) + "\n"))
        if any(len(calls) != 1 or (calls[0]["offset"], calls[0]["size"]) != (0, OFF) for _, calls in new0):
            failures.append("presence_words 0: %s" % new0)
        if exes["base"]:
            base0 = pushes(run("base", "\n".join(spec0) + "\n"))
            if new0 != base0:
                failures.append("presence_words 0: the pushes differ from B2's:\n  new  %s\n  base %s" % (new0, base0))
            print("presence_words 0: one 96-byte push each, byte-identical to B2's")
        else:
            print("presence_words 0: one 96-byte push each (no --base-tree: not compared with B2)")

        # ---- null-push.json: W = 1..4, eight draws each with their own absent elements, a dispatch and a reuse among them ----
        rng = random.Random(0x7e7d)
        cases = []
        for W in range(1, 5):
            n = 32 * (W - 1) + 5
            spec = ["mode made 1", "mode gate 1"] + program("C", "compute", 1, [1]) + ["el 0 tex 0 0 unbound"]
            kinds = []
            for i in range(8):
                if i == 3:
                    spec += ["select C", "build", "push dispatch"]
                    kinds.append("dispatch")
                    continue
                if i == 5:
                    spec += ["select G", "push draw"]   # (a reuse: no build)
                    kinds.append("draw")
                    continue
                gone = rng.sample(range(n), rng.randint(0, min(n, 9)))
                spec += ["clear"] + program("G", "graphics", W, [n]) + absent(0, [(0, k) for k in gone]) + ["build", "push draw"]
                kinds.append("draw")
            calls = pushes(run("new", "\n".join(spec) + "\n"))
            if [k for k, _ in calls] != kinds:
                failures.append("null-push W %d: calls %s" % (W, [k for k, _ in calls]))
                continue
            rows = []
            for i, (kind, c) in enumerate(calls):
                if len(c) != 2 or c[1]["offset"] != OFF:
                    failures.append("null-push W %d push %d: %s" % (W, i, c))
                    continue
                rows.append({"index": i, "kind": kind, "offset": OFF, "size": c[1]["size"], "words": words_of(c[1]["bytes"])})
            if any(r["size"] != 4 * (W if r["kind"] == "draw" else 1) for r in rows):
                failures.append("null-push W %d: sizes %s" % (W, [r["size"] for r in rows]))
            if rows[5]["words"] != rows[4]["words"]:
                failures.append("null-push W %d: the reused draw pushed %s, not its build's %s" % (W, rows[5]["words"], rows[4]["words"]))
            cases.append({"name": "w%d" % W, "presence_words": W, "pushes": rows})
        print("null-push: %d cases" % len(cases))
    if failures:
        print("\n".join("FAIL: " + f for f in failures))
        sys.exit(1)
    if a.json_out:
        a.json_out.mkdir(parents=True, exist_ok=True)
        (a.json_out / "null-push.json").write_text(json.dumps({"offset": OFF, "cases": cases}, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        print("wrote", a.json_out / "null-push.json")
    print("PASS: the presence words at 96 as built, kept across a dispatch and a skipped build, the fallback's, and B2's push without them")


if __name__ == "__main__":
    main()
