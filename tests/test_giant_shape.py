"""Synthetic programs in the giant mesh fallbacks' shape through the real SPIR-V back end (tests/giant_shape_ir.cpp; GiantCompile2,
reports/2026-11-15-giant-compile-2.md), without game files or a GPU: local memory as load_store_local_shared.cpp translates LDL
and STL (a Private array of struct{uint}, guarded loads at computed offsets, 8/16-bit read-insert-write stores, 64-bit word by
word, the zero loop on MoltenVK), branchy as LS's frontend leaves Maxwell code (ifs with phis), and the diagnostic storage form.
For each: the module passes spirv-val (Vulkan 1.3), and its CPU run (tests/spirv_run.h, undefined Private words a pattern) gives
exactly the out words of the generator's own model of the window. These are the modules probe GC-02 compiles on the Mac.

    python -I -B tests/test_giant_shape.py --headers <SPIRV-Headers/include> [--spirv-val spirv-val] [--cxx clang++] [--jobs N]
"""
import argparse
import concurrent.futures
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{spirv_headers}", "--spirv-val", "{spirv_val}"]
RUN_ALL_SKIP = {"windows": "builds the SPIR-V back end with test_seg_shader.py's POSIX compiler flags and needs spirv-val: checked on "
                           "Linux and macOS"}

ROOT = Path(__file__).resolve().parents[1]
SHAPES = (
    ("straight", ["--steps", "400", "--regs", "16", "--alu", "2"]),
    ("branchy", ["--steps", "400", "--regs", "16", "--alu", "1", "--ifs", "650"]),
    ("dyn300-w1188", ["--steps", "400", "--words", "1188", "--dyn", "300", "--ifs", "300"]),
    ("constant-only", ["--steps", "300", "--dyn", "0", "--ifs", "500"]),
    ("storage", ["--steps", "300", "--ifs", "650", "--storage"]),
    ("bytes-in-last-word", ["--steps", "300", "--words", "100", "--bytes", "398", "--dyn", "200"]),
)


def build(args, folder):
    vk = ROOT / "gpu/vk"
    sources = sorted({p for d in ("eden/shader_recompiler/backend/spirv", "eden/shader_recompiler/frontend/ir",
                                  "eden/shader_recompiler/ir_opt", "sirit/src") for p in (vk / d).rglob("*.cpp")})
    flags = ["-std=c++20", "-include", str(vk / "compat" / "longshot_env.h"), "-O1", "-w", "-D_CRT_SECURE_NO_WARNINGS",
             "-DVK_NO_PROTOTYPES", "-DMKWVK_INCLUDES=2"]
    for header in ("algorithm", "cstdio", "cstdlib", "cstring", "functional", "string", "vector"):
        flags += ["-include", header]
    flags += ["-I" + str(p) for p in (vk, vk / "compat", ROOT / "gpu/compat", vk / "eden", ROOT / "gpu/third_party/suyu",
                                      vk / "sirit/include", vk / "sirit/src", args.headers)]
    all_sources = [ROOT / "tests" / "giant_shape_ir.cpp", *sources]
    objs = [folder / ("%03d-%s.o" % (i, s.stem)) for i, s in enumerate(all_sources)]
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        results = list(pool.map(lambda so: subprocess.run([args.cxx, *flags, "-c", str(so[0]), "-o", str(so[1])],
                                                          capture_output=True, text=True), zip(all_sources, objs)))
    for source, result in zip(all_sources, results):
        if result.returncode:
            print(result.stdout, result.stderr, end="")
            return None, "%s does not compile" % source.name
    exe = folder / "giant_shape_ir.exe"
    linked = subprocess.run([args.cxx, *flags, *map(str, objs), "-o", str(exe)], capture_output=True, text=True)
    if linked.returncode:
        print(linked.stdout, linked.stderr, end="")
        return None, "the fixture does not link"
    return exe, None


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--headers", type=Path, required=True)
    p.add_argument("--spirv-val", default="spirv-val")
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--jobs", type=int, default=3)
    a = p.parse_args()
    fails = []
    with tempfile.TemporaryDirectory(prefix="giant-shape-") as tmp:
        tmp = Path(tmp)
        exe, why = build(a, tmp)
        if exe is None:
            sys.exit("FAIL: " + str(why))
        for name, shape in SHAPES:
            r = subprocess.run([str(exe), str(tmp / name), *shape], capture_output=True, text=True)
            print(r.stdout.strip())
            if r.returncode or "cpu=equal" not in r.stdout or "salt_words=1" not in r.stdout:
                fails.append("%s: %s%s" % (name, r.stdout.strip(), r.stderr.strip()))
                continue
            val = subprocess.run([a.spirv_val, "--target-env", "vulkan1.3", str(tmp / (name + ".spv"))], capture_output=True, text=True)
            if val.returncode:
                fails.append("%s: spirv-val: %s" % (name, (val.stdout + val.stderr).strip()[:500]))
            if "storage" not in name and "local_chains=0" in r.stdout:
                fails.append("%s: no access chain into the local memory array" % name)
    if fails:
        sys.exit("FAIL:\n" + "\n".join(fails))
    print("PASS: %d giant-shaped programs: spirv-val clean, every out word of the CPU run equal to the model's" % len(SHAPES))


if __name__ == "__main__":
    main()
