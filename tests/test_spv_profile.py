"""RX_VK_SPV_PROFILE (gpu/vk/spirv_profile.h, reports/2026-11-14-spv-size.md): what a big SPIR-V module is made of, for Metal's slow
compiles, without game files or a GPU.

tests/spv_profile_ir.cpp builds tests/seg_shader_ir.cpp's synthetic programs through the real back end with this Mac's translation
(NullShader's guards, TexOrder's stored reads, MslDepth's bound, descriptors in pieces and texel codecs where the program has them),
and once more without each of those features, each from a fresh IR, and writes every module out with spirv_profile::count's counts.
Here:
  - each module's counts (functions, calls, loads, stores, access chains, image ops, atomics, compare-exchanges, branches, blocks,
    loops, selections, switches, phis, barriers, OpArrayLength, Function and Private variables, the largest function and the entry
    point in words, the entry point with every call written out, split by where the words come from, and the heaviest callee) are
    computed again by a walk of this file's own, recursive where the header's is not, and must be the header's;
  - the renderer's path (spirv_profile::emit_measured): off, the plain emission's words and nothing measured or kept; on, the same
    words, and each feature's words and written-out words measured by emitting the same IR again equal to what the fresh emissions with
    and without the feature differ by; each feature this Mac's translation adds to a program it is on for adds words;
  - the line: under 1000 characters (vk_main.cpp vlogf's 1024), the widest one too; the cap: 200 numbered lines, the cap's line once;
A tree without the change (--tree <older checkout>) fails: no spirv_profile.h to build the fixture with.

    python -I -B tests/test_spv_profile.py --headers <SPIRV-Headers/include> [--cxx clang++] [--jobs N] [--arch x86_64]
        [--tree <checkout>] [--keep <folder>]
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{spirv_headers}"]
RUN_ALL_SKIP = {"windows": "builds the SPIR-V back end with test_seg_shader.py's POSIX compiler flags: checked on Linux and macOS"}

ROOT = Path(__file__).resolve().parents[1]
FEATURES = ("nnul", "rord", "msld", "txcd", "seg")
CATEGORIES = ("entry", "null", "seg", "texel", "other")
# (each case's features that must add words: on for it, and the program has what the feature changes)
MUST_ADD = {"storage": ("nnul", "seg"), "global": ("seg",), "texel": ("nnul", "rord", "seg"), "images": ("nnul", "rord"),
            "codec": ("nnul", "rord", "txcd", "seg"), "fragment": ("nnul", "seg"), "plain-storage": ()}
# (the features each case has on: the rest must be off)
ON = {"storage": ("nnul", "rord", "msld", "seg"), "global": ("nnul", "rord", "msld", "seg"), "texel": ("nnul", "rord", "msld", "seg"),
      "images": ("nnul", "rord", "msld"), "codec": ("nnul", "rord", "msld", "txcd", "seg"), "fragment": ("nnul", "rord", "msld", "seg"),
      "plain-storage": ()}


# ---- the walk, this file's own ----

def image_op(op):
    return op == 60 or 86 <= op <= 107 or 305 <= op <= 316 or op == 320


def atomic_op(op):
    return 227 <= op <= 242 or op in (318, 319, 5614, 5615, 6035)


def category(name):
    for prefix, kind in (("null_", "null"), ("seg_", "seg"), ("texel_", "texel")):
        if name.startswith(prefix):
            return kind
    return "other"


def walk(code):
    """The counts of a module, as spirv_profile::count gives them, made another way: the written-out entry point by recursion over
    the calls (each callee's own written-out words), the copies of each function by expanding the entry point's calls.
    -> (counts by name, shares: category -> [functions, calls, words, written-out words])"""
    words = [int.from_bytes(code[i:i + 4], "little") for i in range(0, len(code), 4)]
    c = {k: 0 for k in ("functions", "calls", "loads", "stores", "access_chains", "image_ops", "atomics", "cas", "branches", "labels",
                        "loops", "selections", "switches", "phis", "barriers", "array_lengths", "function_vars", "private_vars")}
    names: dict[int, str] = {}
    starts: dict[int, int] = {}
    sizes: dict[int, int] = {}
    calls: dict[int, list[int]] = {}
    order: list[int] = []
    entry, current = 0, 0
    by_op = {61: "loads", 62: "stores", 65: "access_chains", 66: "access_chains", 67: "access_chains", 70: "access_chains",
             68: "array_lengths", 224: "barriers", 225: "barriers", 230: "cas", 231: "cas", 245: "phis", 246: "loops",
             247: "selections", 248: "labels", 249: "branches", 250: "branches", 251: "branches"}
    at = 5
    while at < len(words):
        count, op = words[at] >> 16, words[at] & 0xFFFF
        w = words[at:at + count]
        if op == 5:
            names[w[1]] = b"".join(x.to_bytes(4, "little") for x in w[2:]).split(b"\0")[0].decode()
        elif op == 15 and not entry:
            entry = w[2]
        elif op == 54:
            current = w[2]
            starts[current], calls[current] = at, []
            order.append(current)
            c["functions"] += 1
        elif op == 56:
            sizes[current] = at + count - starts[current]
        elif op == 57:
            c["calls"] += 1
            calls[current].append(w[3])
        elif op == 59:
            c["function_vars"] += w[3] == 7
            c["private_vars"] += w[3] == 6
        if op in by_op:
            c[by_op[op]] += 1
        c["switches"] += op == 251
        c["image_ops"] += image_op(op)
        c["atomics"] += atomic_op(op)
        at += count
    c["words"] = len(words)
    kind = {f: "entry" if f == entry else category(names.get(f, "")) for f in order}
    largest = max(order, key=lambda f: (sizes[f], -order.index(f)))
    c["largest_words"], c["largest_id"] = sizes[largest], largest
    c["entry_words"], c["entry_id"] = sizes[entry], entry
    inlined: dict[int, int] = {}

    def written_out(f):
        if f not in inlined:
            inlined[f] = sizes[f] + sum(written_out(g) for g in calls[f] if g in sizes)
        return inlined[f]
    c["inlined"] = written_out(entry)
    expanded: dict[int, dict[int, int]] = {}

    def copies_in(f):   # (each function's copies in f written out, f's own included)
        if f not in expanded:
            out = {f: 1}
            for g in calls[f]:
                for h, n in (copies_in(g).items() if g in sizes else ()):
                    out[h] = out.get(h, 0) + n
            expanded[f] = out
        return expanded[f]
    copies = copies_in(entry)
    shares = {k: [0, 0, 0, 0] for k in CATEGORIES}
    for f in order:
        shares[kind[f]][0] += 1
        shares[kind[f]][2] += sizes[f]
        shares[kind[f]][3] += copies.get(f, 0) * sizes[f]
        for g in calls[f]:
            if g in kind:
                shares[kind[g]][1] += 1
    top, weight = 0, 0
    for f in order:
        if kind[f] != "entry" and copies.get(f, 0) * sizes[f] > weight:
            top, weight = f, copies.get(f, 0) * sizes[f]
    c["top_id"] = top
    c["top_copies"] = copies.get(top, 0) if top else 0
    c["top_words"] = sizes[top] if top else 0
    return c, shares


def fields(line):
    return dict(part.split("=", 1) for part in line.split()[1:])


# ---- the sources ----

# ---- the build ----

def build(args, tree, folder):
    vk = tree / "gpu/vk"
    sources = sorted({p for directory in ("eden/shader_recompiler/backend/spirv", "eden/shader_recompiler/frontend/ir",
                      "eden/shader_recompiler/ir_opt", "sirit/src") for p in (vk / directory).rglob("*.cpp")})
    flags = ["-std=c++20", "-include", str(vk / "compat" / "longshot_env.h"), "-O1", "-w", "-D_CRT_SECURE_NO_WARNINGS",
             "-DVK_NO_PROTOTYPES", "-DMKWVK_INCLUDES=2"]
    if args.arch:
        flags += ["-arch", args.arch]
    for header in ("algorithm", "cstdio", "cstdlib", "cstring", "functional", "string", "vector"):
        flags += ["-include", header]
    flags += ["-I" + str(p) for p in (vk, vk / "compat", tree / "gpu/compat", vk / "eden", tree / "gpu/third_party/suyu",
                                      vk / "sirit/include", vk / "sirit/src", args.headers)]
    all_sources = [ROOT / "tests" / "spv_profile_ir.cpp", *sources]
    objs = [folder / ("%03d-%s.o" % (i, s.stem)) for i, s in enumerate(all_sources)]
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        jobs = [pool.submit(subprocess.run, [args.cxx, *flags, "-c", str(s), "-o", str(o)], capture_output=True, text=True)
                for s, o in zip(all_sources, objs)]
        results = [job.result() for job in jobs]
    for source, result in zip(all_sources, results):
        if result.returncode:
            print(result.stdout, result.stderr, end="", flush=True)
            return None, "%s does not compile against %s" % (source.name, tree)
    exe = folder / "spv_profile_ir.exe"
    linked = subprocess.run([args.cxx, *flags, *map(str, objs), "-o", str(exe)], capture_output=True, text=True)
    if linked.returncode:
        print(linked.stdout, linked.stderr, end="", flush=True)
        return None, "the fixture does not link"
    return exe, None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--headers", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    parser.add_argument("--arch", default=None)
    parser.add_argument("--tree", type=Path, default=ROOT)
    parser.add_argument("--keep", type=Path, default=None)
    args = parser.parse_args()
    tree = args.tree.resolve()
    failures = []
    with tempfile.TemporaryDirectory(prefix="spv-profile-") as temp:
        folder = Path(temp).resolve()
        exe, why = build(args, tree, folder)
        if not exe:
            failures.append(why or "the fixture was not built")
        else:
            modules = folder / "modules"
            command = [str(exe), str(modules)]
            if args.arch and sys.platform == "darwin":
                command = ["arch", "-" + args.arch, *command]
            env = {k: v for k, v in os.environ.items() if not k.startswith(("RX_", "EDEN_"))}   # (the translator's switches)
            done = subprocess.run(command, capture_output=True, text=True, env=env)
            print(done.stdout, end="", flush=True)
            print(done.stderr, end="", flush=True)
            if done.returncode or "PASS" not in done.stdout.splitlines():
                failures.append("fixture exit %d" % done.returncode)
            failures += check_output(done.stdout, modules)
            if args.keep:
                shutil.copytree(modules, args.keep, dirs_exist_ok=True)
    print("%s: %d failures" % ("PASS" if not failures else "FAIL", len(failures)), flush=True)
    for f in failures:
        print("  " + f, flush=True)
    return 1 if failures else 0


def check_output(stdout, modules):
    fails = []
    lines = stdout.splitlines()
    counts = {fields(line)["module"]: fields(line) for line in lines if line.startswith("COUNTS ")}
    if len(counts) < 20:
        fails.append("only %d modules counted" % len(counts))
    for module, got in sorted(counts.items()):
        path = modules / (module + ".spv")
        if not path.exists():
            fails.append(module + ": not written")
            continue
        want, shares = walk(path.read_bytes())
        for key, value in want.items():
            if str(value) != got.get(key):
                fails.append("%s: %s %s, the walk's %s" % (module, key, got.get(key), value))
        for k in CATEGORIES:
            mine = ",".join(str(v) for v in shares[k])
            if got.get(k) != mine:
                fails.append("%s: %s share %s, the walk's %s" % (module, k, got.get(k), mine))
        if got.get("ok") != "1":
            fails.append(module + ": not walked")
        print("%s: %s words, %s functions, %s calls, entry %s, written out %s (null %s, seg %s, texel %s, other %s)" % (
            module, want["words"], want["functions"], want["calls"], want["entry_words"], want["inlined"],
            shares["null"][3], shares["seg"][3], shares["texel"][3], shares["other"][3]), flush=True)
    fresh, measured, agains = {}, {}, {}
    for line in lines:
        f = fields(line) if line.startswith(("FRESH ", "MEASURED ")) else None
        if f is None:
            continue
        if line.startswith("FRESH "):
            fresh[(f["case"], f["feature"])] = f
        elif "feature" in f:
            measured[(f["case"], f["feature"])] = f
        else:
            agains[f["case"]] = f
    for case in MUST_ADD:
        if agains.get(case, {}).get("again") != "measured":
            fails.append("%s: the second emission was not measured" % case)
        for feature in FEATURES:
            f, m = fresh.get((case, feature)), measured.get((case, feature))
            if not f or not m:
                fails.append("%s %s: not reported" % (case, feature))
                continue
            want_state = "measured" if feature in ON[case] else "off"
            if f["state"] != want_state or m["state"] != want_state:
                fails.append("%s %s: %s fresh, %s measured, not %s" % (case, feature, f["state"], m["state"], want_state))
                continue
            if want_state == "measured":
                if (f["words"], f["inlined"]) != (m["words"], m["inlined"]):
                    fails.append("%s %s: adds %s/%s measured again, %s/%s between fresh emissions" % (
                        case, feature, m["words"], m["inlined"], f["words"], f["inlined"]))
                if feature in MUST_ADD[case] and int(m["words"]) <= 0:
                    fails.append("%s %s: adds no words (%s)" % (case, feature, m["words"]))
                print("%s %s: adds %s words, %s written out" % (case, feature, m["words"], m["inlined"]), flush=True)
    for line in lines:
        if line.startswith(("LINE ", "WIDE ")):
            text = line.split(" ", 2)[2] if line.startswith("LINE ") else line.split(" ", 1)[1]
            if len(text) >= 1000:
                fails.append("a line of %d characters: %s" % (len(text), text[:80]))
            if line.startswith("LINE ") and not re.match(
                    r"vk: spv profile 1/200: compute 0123456789abcdef variant fedcba9876543210, compute, [0-9]+ SPIR-V words; "
                    r"inlined [0-9]+ = entry [0-9]+ \+ null [0-9]+ \([0-9]+ calls\) \+ seg [0-9]+ \([0-9]+ calls\) \+ texel [0-9]+ "
                    r"\([0-9]+ calls\) \+ other [0-9]+ \([0-9]+ calls\); adds nnul \S+ rord \S+ msld \S+ txcd \S+ seg \S+ \(again "
                    r"[0-9]+\)(; top \S+ x[0-9]+ of [0-9]+)?; largest fn [0-9]+, entry [0-9]+; fn [0-9]+ call [0-9]+ .* var [0-9]+\+[0-9]+$",
                    text):
                fails.append("a line not as the slow compile's: " + text[:120])
    wide = [line for line in lines if line.startswith("WIDE ")]
    if len(wide) != 1:
        fails.append("no widest line")
    else:
        print("widest line: %d characters" % (len(wide[0]) - 5), flush=True)
    cap = [fields(line) for line in lines if line.startswith("CAP ")]
    if cap != [{"numbered": "200", "cap_lines": "1", "last": "200", "left": "0"}]:
        fails.append("the cap: %s" % cap)
    return fails


if __name__ == "__main__":
    sys.exit(main())
