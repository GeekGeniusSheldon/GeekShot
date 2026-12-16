"""The storage buffer tables searched in loops by every global memory fallback on MoltenVK and KosmicKrisp (Profile::
search_tables_in_loops, reports/2026-11-14-gm-loop.md), without game files or a GPU.

SPIRV-Cross's MSL (MoltenVK) and Mesa's NIR (KosmicKrisp) inline every function, so each global access of a program carries its
fallback written out, every table entry's test in it: compute modules of 100k-560k SPIR-V words that Metal's compiler service took
minutes over, or failed in. tests/gm_loop_ir.cpp builds tests/seg_shader_ir.cpp's programs with tables and big synthetic ones (46
global accesses, a 70-entry table and 16 single buffers; two tables) through the real back end in four forms: written out, Intel's
loop (mma_layout.h global_table_loop), the profile's flag, and both. Here:
  - the switch: table_loops_wanted (MoltenVK and KosmicKrisp with dynamic indexing of storage buffer arrays; RX_VK_GM_LOOP=0
    off), cut out of vk_shader.cpp and run for the drivers that matter;
  - every module passes spirv-val (Vulkan 1.3, as CI validates the back end's); the loops are where each form puts them; both
    switches give the flag's module byte for byte; each form's CPU run (tests/spirv_run.h) leaves the written-out form's words;
  - every program without a table is the same with the flag and without;
  - the profile's form writes out fewer words than the written-out one in every program and profile (MEASURE lines: SPIR-V words,
    and the entry point with every call written out, RX_VK_SPV_PROFILE's measure).
--base <older checkout> also builds the fixture against that tree and compares every module made without the flag (the written-out
and Intel forms, in every profile) byte for byte: the other GPUs' SPIR-V is unchanged. --spirv-cross <binary> prints each big
module's MSL size (an illustration: the Vulkan SDK's SPIRV-Cross, not MoltenVK 1.4.2's pin). --gpu <folder> writes GL-01's inputs.

    python -I -B tests/test_gm_loop.py --headers <SPIRV-Headers/include> [--spirv-val spirv-val] [--cxx clang++] [--jobs N]
        [--arch x86_64] [--base <checkout>] [--spirv-cross <binary>] [--keep <folder>] [--gpu <folder>]
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import concurrent.futures
import filecmp
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{spirv_headers}", "--spirv-val", "{spirv_val}"]
RUN_ALL_SKIP = {"windows": "builds the SPIR-V back end with test_seg_shader.py's POSIX compiler flags and needs spirv-val: checked on "
                           "Linux and macOS"}

ROOT = Path(__file__).resolve().parents[1]
ENV_H = ROOT / "gpu/vk/compat/longshot_env.h"   # (env_value_off)
DRIVER_IDS = {"VK_DRIVER_ID_MESA_RADV": 3, "VK_DRIVER_ID_NVIDIA_PROPRIETARY": 4, "VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA": 6,
              "VK_DRIVER_ID_MOLTENVK": 14, "VK_DRIVER_ID_MESA_HONEYKRISP": 26, "VK_DRIVER_ID_MESA_KOSMICKRISP": 28}
FORMS = ("written", "intel", "apple", "both")
PROFILES = ("renderer", "native-fadd", "narrow", "aligned64", "null", "mac")
PROGRAMS = ("table-run", "global", "global-native", "global-seg", "big", "big-seg", "big-two")
RUNS = ("table-run", "global", "global-native", "big", "big-seg", "big-two")


def block(text, marker, start=0):
    start = text.index(marker, start)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def check_sources(tree, cxx):
    fails = []
    shader = (tree / "gpu/vk/vk_shader.cpp").read_text(encoding="utf-8")
    try:
        wanted = block(shader, "bool table_loops_wanted(")
    except ValueError as e:
        return ["vk_shader.cpp: table_loops_wanted not found (%s)" % e]
    # (the switch, run for the drivers that matter)
    cases = [  # driver, dynamic indexing, RX_VK_GM_LOOP, wanted
        ("VK_DRIVER_ID_MOLTENVK", True, None, True, "MoltenVK"),
        ("VK_DRIVER_ID_MOLTENVK", False, None, False, "MoltenVK without dynamic indexing"),
        ("VK_DRIVER_ID_MOLTENVK", True, "0", False, "MoltenVK, RX_VK_GM_LOOP=0"),
        ("VK_DRIVER_ID_MOLTENVK", True, "off", False, "MoltenVK, RX_VK_GM_LOOP=off"),
        ("VK_DRIVER_ID_MOLTENVK", True, "1", True, "MoltenVK, RX_VK_GM_LOOP=1"),
        ("VK_DRIVER_ID_MESA_KOSMICKRISP", True, None, True, "KosmicKrisp"),
        ("VK_DRIVER_ID_MESA_KOSMICKRISP", True, "0", False, "KosmicKrisp, RX_VK_GM_LOOP=0"),
        ("VK_DRIVER_ID_MESA_HONEYKRISP", True, None, False, "HoneyKrisp"),
        ("VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA", True, None, False, "Intel, Mesa (its own switch)"),
        ("VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA", True, "1", False, "Intel, Mesa, RX_VK_GM_LOOP=1 (its own switch)"),
        ("VK_DRIVER_ID_MESA_RADV", True, "1", False, "AMD, RADV, RX_VK_GM_LOOP=1"),
        ("VK_DRIVER_ID_NVIDIA_PROPRIETARY", True, None, False, "NVIDIA"),
    ]
    checks = "\n".join(
        f'    if (table_loops_wanted({v}, {str(d).lower()}, {"nullptr" if e is None else chr(34) + e + chr(34)}) != '
        f'{str(w).lower()}) {{ std::puts("FAIL: {name}"); return 1; }}'
        for v, d, e, w, name in cases)
    driver_enum = "enum VkDriverId { " + ", ".join(f"{k} = {n}" for k, n in DRIVER_IDS.items()) + " };\n"
    source = (ENV_H.read_text(encoding="utf-8") + "\n#include <cstdint>\n#include <cstdio>\n#include <cstdlib>\n" + driver_enum + wanted +
              "\nint main() {\n" + checks + "\n    return 0;\n}\n")
    with tempfile.TemporaryDirectory(prefix="gm-loop-switch-") as folder:
        folder = Path(folder)
        (folder / "t.cpp").write_text(source, encoding="utf-8")
        exe = folder / "t.exe"
        built = subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", str(folder / "t.cpp"), "-o", str(exe)], capture_output=True,
                               text=True)
        if built.returncode:
            fails.append("table_loops_wanted does not compile by itself: " + (built.stderr.strip().splitlines() or [""])[0])
        else:
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
            if run.returncode:
                fails.append(run.stdout.strip() or "the switch check failed")
            else:
                print("SWITCH cases=%d: table_loops_wanted as wanted" % len(cases), flush=True)
    return fails


def build(args, tree, folder, base):
    vk = tree / "gpu/vk"
    sources = sorted({p for directory in ("eden/shader_recompiler/backend/spirv", "eden/shader_recompiler/frontend/ir",
                      "eden/shader_recompiler/ir_opt", "sirit/src") for p in (vk / directory).rglob("*.cpp")})
    flags = ["-std=c++20", "-include", str(vk / "compat" / "longshot_env.h"), "-O1", "-w", "-D_CRT_SECURE_NO_WARNINGS",
             "-DVK_NO_PROTOTYPES", "-DMKWVK_INCLUDES=2"]
    if args.arch:
        flags += ["-arch", args.arch]
    for header in ("algorithm", "cstdio", "cstdlib", "cstring", "functional", "string", "vector"):
        flags += ["-include", header]
    # (the fixture and spirv_run.h from this checkout; the back end, its headers and spirv_profile.h from the tree built)
    flags += ["-I" + str(p) for p in (vk, vk / "compat", tree / "gpu/compat", vk / "eden", tree / "gpu/third_party/suyu",
                                      vk / "sirit/include", vk / "sirit/src", args.headers)]
    all_sources = [ROOT / "tests" / "gm_loop_ir.cpp", *sources]
    objs = [folder / ("%03d-%s.o" % (i, s.stem)) for i, s in enumerate(all_sources)]
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        jobs = [pool.submit(subprocess.run, [args.cxx, *flags, "-c", str(s), "-o", str(o)], capture_output=True, text=True)
                for s, o in zip(all_sources, objs)]
        results = [job.result() for job in jobs]
    for source, result in zip(all_sources, results):
        if result.returncode:
            print(result.stdout, result.stderr, end="", flush=True)
            return None, "%s does not compile against %s" % (source.name, tree)
    exe = folder / "gm_loop_ir.exe"
    linked = subprocess.run([args.cxx, *flags, *map(str, objs), "-o", str(exe)], capture_output=True, text=True)
    if linked.returncode:
        print(linked.stdout, linked.stderr, end="", flush=True)
        return None, "the fixture does not link against %s" % tree
    return exe, None


def run_fixture(args, exe, modules, gpu=None):
    command = [str(exe), str(modules)] + (["--gpu", str(gpu)] if gpu else [])
    if args.arch and sys.platform == "darwin":
        command = ["arch", "-" + args.arch, *command]
    env = {k: v for k, v in os.environ.items() if not k.startswith(("RX_", "EDEN_"))}   # (the translator's switches)
    return subprocess.run(command, capture_output=True, text=True, env=env)


def fields(line):
    return dict(kv.split("=", 1) for kv in line.split()[1:] if "=" in kv)


def check_output(stdout, base_run):
    fails = []
    lines = stdout.splitlines()
    measures = {}
    for line in lines:
        if line.startswith("MEASURE "):
            f = fields(line)
            measures[(f["program"], f["profile"], f["form"])] = f
    forms = FORMS[:2] if base_run else FORMS
    for program in PROGRAMS:
        for profile in PROFILES:
            for form in forms:
                if (program, profile, form) not in measures:
                    fails.append("no MEASURE line for %s %s %s" % (program, profile, form))
    runs = {(fields(l)["program"], fields(l)["profile"]): fields(l) for l in lines if l.startswith("CPURUN ")}
    for program in RUNS:
        for profile in PROFILES:
            r = runs.get((program, profile))
            if not r:
                fails.append("no CPURUN line for %s %s" % (program, profile))
            elif r["same"] != "1" or r["forms"] != str(len(forms)):
                fails.append("CPU runs of %s %s: %s forms, same %s" % (program, profile, r["forms"], r["same"]))
            elif r["writes_past"] != "0":
                fails.append("CPU run of %s %s wrote past a bound range" % (program, profile))
    if base_run:
        return fails, measures
    if not any(l.startswith("FLAG ") and "same=22 of 22" in l for l in lines):
        fails.append("the FLAG line (22 of 22 programs without a table the same with the flag) is missing")
    for program in PROGRAMS:
        for profile in PROFILES:
            m = {form: measures.get((program, profile, form)) for form in FORMS}
            if not all(m.values()):
                continue
            for key in ("words", "inlined"):
                if int(m["apple"][key]) >= int(m["written"][key]):
                    fails.append("%s %s: the flag's %s (%s) not below the written-out form's (%s)" %
                                 (program, profile, key, m["apple"][key], m["written"][key]))
                if int(m["apple"][key]) > int(m["intel"][key]):
                    fails.append("%s %s: the flag's %s (%s) above Intel's form's (%s)" % (program, profile, key, m["apple"][key],
                                                                                         m["intel"][key]))
    return fails, measures


def spirv_validate(spirv_val, modules):
    fails, count = [], 0
    for spv in sorted(modules.glob("*.spv")):
        result = subprocess.run([spirv_val, "--target-env", "vulkan1.3", "--uniform-buffer-standard-layout", str(spv)],
                                capture_output=True, text=True)
        count += 1
        if result.returncode:
            print(spv.name, "spirv-val", result.returncode, result.stdout.strip(), result.stderr.strip(), flush=True)
            fails.append(spv.name + ": spirv-val")
    print("SPIRV_VAL modules=%d failed=%d" % (count, len(fails)), flush=True)
    return fails


def msl_sizes(spirv_cross, modules):
    """Each big module of the mac profile, written out and with the flag, through the SDK's SPIRV-Cross to MSL 3.0 with argument
    buffers, as MoltenVK asks for (an illustration: not MoltenVK 1.4.2's pinned SPIRV-Cross)"""
    fails = []
    for program in ("big", "big-two", "table-run", "global"):
        sizes = {}
        for prefix, form in (("off", "written"), ("off", "intel"), ("on", "apple")):
            spv = modules / ("%s-%s-mac-%s.spv" % (prefix, program, form))
            out = spv.with_suffix(".metal")
            done = subprocess.run([spirv_cross, "--msl", "--msl-version", "30000", "--msl-argument-buffers", "--msl-decoration-binding",
                                   "--output", str(out), str(spv)], capture_output=True, text=True)
            if done.returncode:
                fails.append("%s: spirv-cross %d %s" % (spv.name, done.returncode, done.stderr.strip()[:200]))
                continue
            text = out.read_text(encoding="utf-8")
            sizes[form] = (len(text.encode()), text.count("\n"), text.count("for (") + text.count("while (") + text.count("do\n"))
        print("MSL program=%s profile=mac %s" % (program, " ".join(
            "%s_bytes=%d %s_lines=%d %s_loops=%d" % (f, s[0], f, s[1], f, s[2]) for f, s in sizes.items())), flush=True)
    return fails


def table(measures, base_run):
    print("SUMMARY program profile: words written/intel/apple; inlined written/intel/apple (apple/written)", flush=True)
    for program in PROGRAMS:
        for profile in PROFILES:
            m = {form: measures.get((program, profile, form)) for form in (FORMS[:2] if base_run else FORMS[:3])}
            if not all(m.values()):
                continue
            words = "/".join(m[f]["words"] for f in m)
            inlined = "/".join(m[f]["inlined"] for f in m)
            ratio = "" if base_run else " (%.3f)" % (int(m["apple"]["inlined"]) / int(m["written"]["inlined"]))
            print("SUMMARY %s %s: %s; %s%s" % (program, profile, words, inlined, ratio), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--headers", type=Path, required=True)
    parser.add_argument("--spirv-val", default="spirv-val")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    parser.add_argument("--arch", default=None)
    parser.add_argument("--base", type=Path, default=None)
    parser.add_argument("--spirv-cross", default=None)
    parser.add_argument("--keep", type=Path, default=None)
    parser.add_argument("--gpu", type=Path, default=None)
    args = parser.parse_args()
    failures = check_sources(ROOT, args.cxx)
    for f in failures:
        print("FAIL source: " + f, flush=True)
    with tempfile.TemporaryDirectory(prefix="gm-loop-") as temp:
        folder = Path(temp).resolve()
        trees = [("head", ROOT)] + ([("base", args.base.resolve())] if args.base else [])
        made = {}
        for label, tree in trees:
            work = folder / label
            work.mkdir()
            exe, why = build(args, tree, work, label == "base")
            if not exe:
                failures.append(why or "the fixture was not built against " + label)
                continue
            modules = work / "modules"
            done = run_fixture(args, exe, modules, args.gpu if label == "head" else None)
            print("FIXTURE tree=%s exit=%d" % (label, done.returncode), flush=True)
            print(done.stdout, end="", flush=True)
            print(done.stderr, end="", flush=True)
            if done.returncode or "PASS" not in done.stdout.splitlines():
                failures.append("fixture exit %d against %s" % (done.returncode, label))
            fails, measures = check_output(done.stdout, label == "base")
            failures += ["%s: %s" % (label, f) for f in fails]
            failures += spirv_validate(args.spirv_val, modules)
            table(measures, label == "base")
            made[label] = modules
            if label == "head" and args.spirv_cross:
                failures += msl_sizes(args.spirv_cross, modules)
            if label == "head" and args.keep:
                shutil.copytree(modules, args.keep, dirs_exist_ok=True)
        if "base" in made and "head" in made:
            off = sorted(p.name for p in made["head"].glob("off-*.spv"))
            missing = [n for n in off if not (made["base"] / n).exists()]
            differ = [n for n in off if n not in missing and not filecmp.cmp(made["head"] / n, made["base"] / n, shallow=False)]
            extra = sorted(p.name for p in made["base"].glob("off-*.spv") if not (made["head"] / p.name).exists())
            print("BASE modules=%d same=%d differ=%d missing=%d extra=%d" % (len(off), len(off) - len(differ) - len(missing), len(differ),
                                                                         len(missing), len(extra)), flush=True)
            failures += ["%s differs from the base tree's" % n for n in differ]
            failures += ["%s not made by the base tree" % n for n in missing + extra]
            if not off:
                failures.append("no off-*.spv module to compare")
    print("%s: %d failures" % ("PASS" if not failures else "FAIL", len(failures)), flush=True)
    for f in failures:
        print("  " + f, flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
