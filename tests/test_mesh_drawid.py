"""The draw index in the mesh fallback's task and mesh stages (reports/2026-11-14-mesh-gap.md 3.2), through the real back end, without
game files or a GPU.

A fallback task or mesh stage is a GLCompute entry point, where Vulkan has no BuiltIn DrawIndex (it was declared there anyway, which
the specification allows only in vertex, task and mesh stages); a mesh count draw's record i runs it with draw index i
(vk_draw.cpp fallback_record_count). tests/mesh_drawid_ir.cpp emits stages that load DrawID and the same stages without, in a
fallback task stage, a fallback mesh stage after a task, a fallback mesh-only stage, and a vertex stage (alone, and with the render
area's push block). Here:
  - every module passes spirv-val (Vulkan 1.3);
  - the fallback stages that load DrawID read a push member at MESH_DRAW_ID_PUSH_OFFSET (76, in the 4 bytes after a fallback task's
    first) and declare neither BuiltIn DrawIndex nor the DrawParameters capability; the vertex stage keeps the builtin, and reads
    a base pushed in the same 4 bytes (DrawBase, DRAW_BASE_PUSH_OFFSET: a split indirect draw's later calls are pushed their first
    record), in the render area's push block when it has that one;
  - the stages that do not load it have no such member.
--base <tree> builds the fixture against that tree too: every module of a stage that does not load DrawID must be byte for byte the
base's (no other program's SPIR-V changes), and the base's fallback stages that load it declare BuiltIn DrawIndex (fails before).

    python -I -B tests/test_mesh_drawid.py --headers <SPIRV-Headers/include> [--spirv-val spirv-val] [--cxx clang++] [--jobs N]
        [--base <tree>]
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import concurrent.futures
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{spirv_headers}", "--spirv-val", "{spirv_val}"]
RUN_ALL_SKIP = {"windows": "builds the SPIR-V back end with test_seg_shader.py's POSIX compiler flags and needs spirv-val: checked on "
                           "Linux and macOS"}

ROOT = Path(__file__).resolve().parents[1]
SHAPES = ("task_cs", "mesh_cs", "mesh_only_cs", "vertex", "vertex_ra", "vertex_gm")


def build(args, tree, folder):
    """tests/mesh_drawid_ir.cpp with that tree's back end (as test_local_zero.py builds its fixture)"""
    vk = tree / "gpu/vk"
    sources = sorted({p for directory in ("eden/shader_recompiler/backend/spirv", "eden/shader_recompiler/frontend/ir",
                      "eden/shader_recompiler/ir_opt", "sirit/src") for p in (vk / directory).rglob("*.cpp")})
    flags = ["-std=c++20", "-include", str(vk / "compat" / "longshot_env.h"), "-O1", "-w", "-D_CRT_SECURE_NO_WARNINGS",
             "-DVK_NO_PROTOTYPES", "-DMKWVK_INCLUDES=2"]
    for header in ("algorithm", "cstdio", "cstdlib", "cstring", "functional", "string", "vector"):
        flags += ["-include", header]
    flags += ["-I" + str(p) for p in (vk, vk / "compat", tree / "gpu/compat", vk / "eden", tree / "gpu/third_party/suyu",
                                      vk / "sirit/include", vk / "sirit/src", args.headers)]
    # (the fixture and seg_shader_ir.cpp, which it includes, from this checkout; the back end from the tree built)
    all_sources = [ROOT / "tests" / "mesh_drawid_ir.cpp", *sources]
    objs = [folder / ("%03d-%s.o" % (i, s.stem)) for i, s in enumerate(all_sources)]
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        jobs = [pool.submit(subprocess.run, [args.cxx, *flags, "-I" + str(ROOT / "tests"), "-c", str(s), "-o", str(o)],
                            capture_output=True, text=True) for s, o in zip(all_sources, objs)]
        results = [job.result() for job in jobs]
    for source, result in zip(all_sources, results):
        if result.returncode:
            print(result.stdout, result.stderr, end="", flush=True)
            raise SystemExit("%s does not compile against %s" % (source.name, tree))
    exe = folder / "mesh_drawid_ir.exe"
    subprocess.run([args.cxx, *flags, *map(str, objs), "-o", str(exe)], check=True)
    return exe


def run(exe, modules):
    out = subprocess.run([str(exe), str(modules)], capture_output=True, text=True, check=True).stdout
    rows = {}
    for line in out.splitlines():
        if line.startswith("MODULE "):
            row = dict(kv.split("=", 1) for kv in line.split()[1:])
            rows[row["name"]] = row
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--headers", type=Path, required=True)
    ap.add_argument("--spirv-val", default="spirv-val")
    ap.add_argument("--cxx", default="clang++")
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--base", type=Path)
    args = ap.parse_args()
    fails = []
    val = shutil.which(args.spirv_val) or args.spirv_val
    with tempfile.TemporaryDirectory(prefix="mesh-drawid-") as tmp:
        tmp = Path(tmp)
        (tmp / "head").mkdir()
        rows = run(build(args, ROOT, tmp / "head"), tmp / "head-modules")
        want = {("drawid-" if d else "plain-") + s for s in SHAPES for d in (False, True)}
        if set(rows) != want:
            fails.append("modules %s, not %s" % (sorted(rows), sorted(want)))
        for name in sorted(rows):
            spv = tmp / "head-modules" / (name + ".spv")
            r = subprocess.run([val, "--target-env", "vulkan1.3", "--uniform-buffer-standard-layout", str(spv)], capture_output=True, text=True)
            print("%s words %s spirv-val %d %s" % (name, rows[name]["words"], r.returncode, (r.stdout + r.stderr).strip()[:300]))
            if r.returncode:
                fails.append("%s: spirv-val failed" % name)
        for s in SHAPES:
            d, p = rows.get("drawid-" + s, {}), rows.get("plain-" + s, {})
            if s.startswith("vertex"):
                if d.get("drawindex_builtin") != "1" or d.get("drawparameters") != "1":
                    fails.append("drawid-%s: a vertex stage's DrawID is no longer BuiltIn DrawIndex with DrawParameters" % s)
                if d.get("draw_id_member") != "1":
                    fails.append("drawid-%s: a vertex stage that loads DrawID has no draw base pushed at 60 (DrawBase)" % s)
            elif d.get("drawindex_builtin") != "0" or d.get("drawparameters") != "0" or d.get("draw_id_member") != "1":
                fails.append("drawid-%s: not the pushed draw index (BuiltIn DrawIndex %s, DrawParameters %s, member at 76 %s)" %
                             (s, d.get("drawindex_builtin"), d.get("drawparameters"), d.get("draw_id_member")))
            if s == "vertex_gm" and (d.get("guest_pages") != "1" or p.get("guest_pages") != "1"):
                fails.append("%s-vertex_gm: a vertex stage that follows a pointer has no page table member in its push block" %
                             ("drawid" if d.get("guest_pages") != "1" else "plain"))
            if p.get("draw_id_member") != "0" or p.get("drawindex_builtin") != "0":
                fails.append("plain-%s: a stage that does not load DrawID has its member or builtin" % s)
        if args.base:
            (tmp / "base").mkdir()
            base_rows = run(build(args, args.base.resolve(), tmp / "base"), tmp / "base-modules")
            for s in SHAPES:
                name = "plain-" + s
                same = (tmp / "head-modules" / (name + ".spv")).read_bytes() == (tmp / "base-modules" / (name + ".spv")).read_bytes()
                print("BASE %s byte for byte %s" % (name, "same" if same else "DIFFERENT"))
                if not same:
                    fails.append("%s: not the base's module byte for byte" % name)
            for s in ("task_cs", "mesh_cs", "mesh_only_cs"):
                print("BASE drawid-%s: BuiltIn DrawIndex %s, DrawParameters %s (the base: declared in a GLCompute stage)" %
                      (s, base_rows["drawid-" + s]["drawindex_builtin"], base_rows["drawid-" + s]["drawparameters"]))
    if fails:
        print("\n".join("FAIL: " + f for f in fails))
        sys.exit(1)
    print("PASS: the mesh fallback's stages read a pushed draw index; others unchanged")


if __name__ == "__main__":
    main()
