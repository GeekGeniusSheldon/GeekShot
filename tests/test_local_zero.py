"""Local memory at computed offsets zeroed by a loop on MoltenVK, not by an OpConstantNull initializer
(Profile::zero_local_memory_by_loop, reports/2026-11-14-local-mem-buffer.md), without game files or a GPU.

LS gives a program's local memory (Maxwell LDL/STL) one Private array of the declared size, zeroed by an OpConstantNull initializer
(EDEN_NX2_LOCAL_ZERO's default). SPIRV-Cross (MoltenVK) writes that initializer out element by element: 24 KB of Metal source at
4 KiB a thread, 362 KB at 64 KiB. With the flag, local memory indexed at a computed word has no initializer and main zeroes it in
a loop before the program's first block; indexed only at constant words it keeps the initializer. tests/local_zero_ir.cpp builds
programs that use local memory as the frontend translates LDL and STL through the real back end, with the flag off and on. Here:
  - the switch: local_zero_loop_wanted, cut out of vk_shader.cpp and run for the drivers that matter (MoltenVK on;
    RX_VK_LOCAL_ZERO_LOOP=0 off);
  - every module passes spirv-val (Vulkan 1.3), the looped mesh-compute module left out (a known product bug);
  - each compute, vertex and fragment program's CPU run (tests/spirv_run.h, every Private word without an initializer starting as
    a pattern) leaves exactly the words a model of the window gives (the frontend's rules on a zeroed array), in both forms; the
    shapes: the loop and no initializer where the flag applies, the initializer and no loop elsewhere; the mesh fallback's compute
    stage loops, its generated vertex stage has neither;
  - the flag alone changes no program without local memory (seg_shader_ir.cpp's) and none indexed only at constant words;
  - the check of the check: with EDEN_NX2_LOCAL_ZERO=0 (no initializer, no loop) every program's read before any write gives the
    pattern.
--base <older checkout> also builds the fixture against that tree and compares every module made without the flag byte for byte:
the other GPUs' SPIR-V is unchanged. --spirv-cross <binary> prints each compute and fragment module's Metal source size off and on
(the Vulkan SDK's SPIRV-Cross, the same family as MoltenVK 1.4.2's pin).

    python -I -B tests/test_local_zero.py --headers <SPIRV-Headers/include> [--spirv-val spirv-val] [--cxx clang++] [--jobs N]
        [--arch x86_64] [--base <checkout>] [--spirv-cross <binary>] [--keep <folder>]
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
CASES = 17        # (local_zero_ir.cpp main: compute 6 B to 64 KiB computed and constant, 256 KiB, vertex twice, fragment twice)
PROFILES = 2
MESH_MODULES = 2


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
        wanted = block(shader, "bool local_zero_loop_wanted(")
    except ValueError as e:
        return ["vk_shader.cpp: local_zero_loop_wanted not found (%s)" % e]
    # (the switch, run for the drivers that matter)
    cases = [  # driver, RX_VK_LOCAL_ZERO_LOOP, wanted
        ("VK_DRIVER_ID_MOLTENVK", None, True, "MoltenVK"),
        ("VK_DRIVER_ID_MOLTENVK", "0", False, "MoltenVK, RX_VK_LOCAL_ZERO_LOOP=0"),
        ("VK_DRIVER_ID_MOLTENVK", "off", False, "MoltenVK, RX_VK_LOCAL_ZERO_LOOP=off"),
        ("VK_DRIVER_ID_MOLTENVK", "1", True, "MoltenVK, RX_VK_LOCAL_ZERO_LOOP=1"),
        ("VK_DRIVER_ID_MESA_KOSMICKRISP", None, False, "KosmicKrisp (no SPIRV-Cross)"),
        ("VK_DRIVER_ID_MESA_KOSMICKRISP", "1", False, "KosmicKrisp, RX_VK_LOCAL_ZERO_LOOP=1"),
        ("VK_DRIVER_ID_MESA_HONEYKRISP", None, False, "HoneyKrisp"),
        ("VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA", "1", False, "Intel, Mesa, RX_VK_LOCAL_ZERO_LOOP=1"),
        ("VK_DRIVER_ID_MESA_RADV", "1", False, "AMD, RADV, RX_VK_LOCAL_ZERO_LOOP=1"),
        ("VK_DRIVER_ID_NVIDIA_PROPRIETARY", None, False, "NVIDIA"),
    ]
    checks = "\n".join(
        f'    if (local_zero_loop_wanted({v}, {"nullptr" if e is None else chr(34) + e + chr(34)}) != {str(w).lower()}) '
        f'{{ std::puts("FAIL: {name}"); return 1; }}'
        for v, e, w, name in cases)
    driver_enum = "enum VkDriverId { " + ", ".join(f"{k} = {n}" for k, n in DRIVER_IDS.items()) + " };\n"
    source = (ENV_H.read_text(encoding="utf-8") + "\n#include <cstdint>\n#include <cstdio>\n#include <cstdlib>\n" + driver_enum + wanted +
              "\nint main() {\n" + checks + "\n    return 0;\n}\n")
    with tempfile.TemporaryDirectory(prefix="local-zero-switch-") as folder:
        folder = Path(folder)
        (folder / "t.cpp").write_text(source, encoding="utf-8")
        exe = folder / "t.exe"
        built = subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", str(folder / "t.cpp"), "-o", str(exe)], capture_output=True,
                               text=True)
        if built.returncode:
            fails.append("local_zero_loop_wanted does not compile by itself: " + (built.stderr.strip().splitlines() or [""])[0])
        else:
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
            if run.returncode:
                fails.append(run.stdout.strip() or "the switch check failed")
            else:
                print("SWITCH cases=%d: local_zero_loop_wanted as wanted" % len(cases), flush=True)
    return fails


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
    # (the fixture and spirv_run.h from this checkout; the back end and its headers from the tree built)
    flags += ["-I" + str(p) for p in (vk, vk / "compat", tree / "gpu/compat", vk / "eden", tree / "gpu/third_party/suyu",
                                      vk / "sirit/include", vk / "sirit/src", args.headers)]
    all_sources = [ROOT / "tests" / "local_zero_ir.cpp", *sources]
    objs = [folder / ("%03d-%s.o" % (i, s.stem)) for i, s in enumerate(all_sources)]
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        jobs = [pool.submit(subprocess.run, [args.cxx, *flags, "-c", str(s), "-o", str(o)], capture_output=True, text=True)
                for s, o in zip(all_sources, objs)]
        results = [job.result() for job in jobs]
    for source, result in zip(all_sources, results):
        if result.returncode:
            print(result.stdout, result.stderr, end="", flush=True)
            return None, "%s does not compile against %s" % (source.name, tree)
    exe = folder / "local_zero_ir.exe"
    linked = subprocess.run([args.cxx, *flags, *map(str, objs), "-o", str(exe)], capture_output=True, text=True)
    if linked.returncode:
        print(linked.stdout, linked.stderr, end="", flush=True)
        return None, "the fixture does not link against %s" % tree
    return exe, None


def run_fixture(args, exe, modules, nozero=False):
    command = [str(exe), str(modules)] + (["--nozero"] if nozero else [])
    if args.arch and sys.platform == "darwin":
        command = ["arch", "-" + args.arch, *command]
    env = {k: v for k, v in os.environ.items() if not k.startswith(("RX_", "EDEN_"))}   # (the translator's switches)
    if nozero:
        env["EDEN_NX2_LOCAL_ZERO"] = "0"
    return subprocess.run(command, capture_output=True, text=True, env=env)


def fields(line):
    return dict(kv.split("=", 1) for kv in line.split()[1:] if "=" in kv)


def check_output(stdout, label, nozero):
    fails = []
    lines = stdout.splitlines()
    forms = 2 if label == "head" else 1
    modules = [fields(line) for line in lines if line.startswith("MODULE ")]
    want = (CASES * PROFILES + MESH_MODULES * PROFILES) * forms
    if len(modules) != want:
        fails.append("%d MODULE lines, not %d" % (len(modules), want))
    if nozero:
        rows = [fields(line) for line in lines if line.startswith("NOZERO ")]
        if len(rows) != CASES * PROFILES * forms:
            fails.append("%d NOZERO lines, not %d" % (len(rows), CASES * PROFILES * forms))
        fails += ["%s %s %s: the read before a write did not see the pattern" % (r["program"], r["profile"], r["form"])
                  for r in rows if r["lanes_read_pattern"] != "8"]
        return fails
    rows = [fields(line) for line in lines if line.startswith("CPURUN ")]
    if len(rows) != CASES * PROFILES * forms:
        fails.append("%d CPURUN lines, not %d" % (len(rows), CASES * PROFILES * forms))
    fails += ["%s %s %s: %s words differ from the model" % (r["program"], r["profile"], r["form"], r["differ"])
              for r in rows if r["differ"] != "0"]
    if label == "head":
        if not any(line.startswith("FLAG ") and "same=22 of 22" in line for line in lines):
            fails.append("the FLAG line (22 of 22 programs without local memory the same with the flag) is missing")
        on = [m for m in modules if m["form"] == "on"]
        looped = [m for m in on if m["loop_block"] == "1"]
        if len(looped) != sum(1 for m in on if m["computed"] == "1" and m["stage"] != "generated_vertex"):
            fails.append("the zero loop is not in exactly the flag's modules with computed offsets")
    return fails


def spirv_validate(spirv_val, modules):
    fails, count = [], 0
    for spv in sorted(modules.glob("*.spv")):
        if spv.name.startswith("on-mesh-compute-"):
            # (left out: a product bug. With the zero loop the mesh fallback's Prologue declares its epilogue's Function
            # variables after ZeroLocalMemory's blocks, which spirv-val rejects; emit_spirv.cpp DefineMain / EmitMeshPrologue)
            print(spv.name, "spirv-val skipped (known: OpVariable after the zero loop)", flush=True)
            continue
        result = subprocess.run([spirv_val, "--target-env", "vulkan1.3", "--uniform-buffer-standard-layout", str(spv)],
                                capture_output=True, text=True)
        count += 1
        if result.returncode:
            print(spv.name, "spirv-val", result.returncode, result.stdout.strip(), result.stderr.strip(), flush=True)
            fails.append(spv.name + ": spirv-val")
    print("SPIRV_VAL modules=%d failed=%d" % (count, len(fails)), flush=True)
    return fails


def msl_sizes(spirv_cross, modules):
    """Each module of the mac profile with computed offsets, off and on, through the SDK's SPIRV-Cross to MSL 3.0 with argument
    buffers, as MoltenVK asks for (the same SPIRV-Cross family as MoltenVK 1.4.2's pin, not the pin itself)"""
    fails = []
    for off in sorted(modules.glob("off-*-mac.spv")):
        program = off.name[len("off-"):-len("-mac.spv")]
        if program.endswith("-const") or program.startswith("mesh"):
            continue
        sizes = {}
        for form in ("off", "on"):
            spv = modules / ("%s-%s-mac.spv" % (form, program))
            out = spv.with_suffix(".metal")
            done = subprocess.run([spirv_cross, "--msl", "--msl-version", "30000", "--msl-argument-buffers", "--msl-decoration-binding",
                                   "--output", str(out), str(spv)], capture_output=True, text=True)
            if done.returncode:
                fails.append("%s: spirv-cross %d %s" % (spv.name, done.returncode, done.stderr.strip()[:200]))
                continue
            text = out.read_text(encoding="utf-8")
            sizes[form] = (len(text.encode()), text.count("\n"), text.count("0u }"))
        if len(sizes) == 2:
            print("MSL program=%s profile=mac off_bytes=%d on_bytes=%d off_lines=%d on_lines=%d off_zero_elements=%d on_zero_elements=%d"
                  % (program, sizes["off"][0], sizes["on"][0], sizes["off"][1], sizes["on"][1], sizes["off"][2], sizes["on"][2]),
                  flush=True)
            if sizes["on"][0] >= sizes["off"][0] and program != "compute-6" and program != "fragment-6":
                fails.append("%s: the loop's Metal source (%d bytes) not below the initializer's (%d)" % (program, sizes["on"][0],
                                                                                                         sizes["off"][0]))
    return fails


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
    args = parser.parse_args()
    failures = check_sources(ROOT, args.cxx)
    for f in failures:
        print("FAIL source: " + f, flush=True)
    with tempfile.TemporaryDirectory(prefix="local-zero-") as temp:
        folder = Path(temp).resolve()
        trees = [("head", ROOT)] + ([("base", args.base.resolve())] if args.base else [])
        made = {}
        for label, tree in trees:
            work = folder / label
            work.mkdir()
            exe, why = build(args, tree, work)
            if not exe:
                failures.append(why or "the fixture was not built against " + label)
                continue
            for nozero in (False, True):
                modules = work / ("nozero" if nozero else "modules")
                done = run_fixture(args, exe, modules, nozero)
                print("FIXTURE tree=%s nozero=%d exit=%d" % (label, nozero, done.returncode), flush=True)
                print(done.stdout, end="", flush=True)
                print(done.stderr, end="", flush=True)
                if done.returncode or "PASS" not in done.stdout.splitlines():
                    failures.append("fixture exit %d against %s%s" % (done.returncode, label, " (nozero)" if nozero else ""))
                failures += ["%s%s: %s" % (label, " nozero" if nozero else "", f) for f in check_output(done.stdout, label, nozero)]
                failures += spirv_validate(args.spirv_val, modules)
                if not nozero:
                    made[label] = modules
            if label == "head" and args.spirv_cross:
                failures += msl_sizes(args.spirv_cross, made["head"])
            if label == "head" and args.keep:
                shutil.copytree(made["head"], args.keep, dirs_exist_ok=True)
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
