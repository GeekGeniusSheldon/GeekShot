"""Game-free: the host's C (host/, game/, host/posix/ or the Windows files), and with --dirs the renderer's (gpu/),
compiled for a system with the exact commands a player's build gives it, so the other system's branches are compiled on
every change. CI runs it for Windows with llvm-mingw on its Linux runner (.forgejo/workflows/ci.yml, windows-compile,
with --dirs host,game,gpu); nothing is linked and no game file is read. The tree's generated shaders must be there
(scripts/ci_shaders.sh): the plan checks gen/shaders/STAMP. Python's standard library only.

    RX_TARGET=windows LONGSHOT_MINGW=<llvm-mingw> LONGSHOT_HEADERS=<folder> LONGSHOT_FFMPEG=<folder> \\
        python -I scripts/check_host_compile.py --work <scratch folder> [--cargo cargo] [--jobs N] [--dirs host,game,gpu]

The commands are build-compile's (its `plan` example, `--mode dry-run --json`: every unit, its source and its
command's arguments one by one, so a checkout path with spaces stays one argument; nothing compiled), in a work folder whose gen/ holds only the lift's runtime, builder/rt/ (its a64_config.h the lift ABI's fixed
choices, as every lift writes it).
Each host unit is then compiled with -fsyntax-only, as many at once as --jobs.
"""
import argparse
import concurrent.futures
import json
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # (python -I leaves the script's folder off the path)
from helpers import ROOT  # noqa: E402


def synthetic_gen(work):
    rt = os.path.join(work, "gen", "rt")
    shutil.rmtree(os.path.join(work, "gen"), ignore_errors=True)
    os.makedirs(rt)
    for f in os.listdir(os.path.join(ROOT, "builder", "rt")):
        shutil.copy2(os.path.join(ROOT, "builder", "rt", f), rt)


DIRS = ("host", "game")


def plain(text):
    """text with every Windows extended-length prefix taken off: \\\\?\\UNC\\server\\share becomes the ordinary UNC
    \\\\server\\share, \\\\?\\C:\\ becomes C:\\ (the prefix's case as Windows takes it, any)"""
    out, i, low = [], 0, text.lower()
    while True:
        j = low.find("\\\\?\\", i)
        if j < 0:
            return "".join(out) + text[i:]
        out.append(text[i:j])
        if low.startswith("unc\\", j + 4):
            out.append("\\\\")
            i = j + 8
        else:
            i = j + 4


def norm(path):
    """The path normalised as the plan's sources are compared: without an extended-length prefix (plain), and on
    Windows its case"""
    return os.path.normcase(os.path.normpath(plain(path)))


def host_commands(plan_json, dirs=DIRS, root=ROOT):
    """[(source, argv)] of the plan's units (its --json lines) whose source is in one of dirs under root (by default
    the host's C and the game's, game/: its C and C++; gpu/ adds the renderer's own files, not its third-party parts)"""
    out = []
    dirs = tuple(os.path.join(norm(os.path.join(root, d)), "") for d in dirs)
    for line in plan_json.splitlines():
        if not line.strip():
            continue
        unit = json.loads(line)
        src = unit["source"]
        if src.endswith((".c", ".cpp")) and norm(src).startswith(dirs):
            out.append((src, list(unit["argv"])))
    return out


def syntax_only(cmd):
    """The command compiling nothing: no object, no depfile, -fsyntax-only"""
    out, skip = [], False
    for a in cmd:
        if skip:
            skip = False
        elif a in ("-o", "-MF", "-MT", "-MQ"):
            skip = True
        elif a not in ("-MD", "-MMD", "-c"):
            # (a \\?\ path on Windows, a source or in an -I: clang finds no header beside or under one named so)
            out.append(plain(a))
    return out + ["-fsyntax-only"]


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--work", required=True, help="a scratch folder (its gen/ and build/ are made again)")
    p.add_argument("--cargo", default="cargo")
    p.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    p.add_argument("--dirs", default=",".join(DIRS),
                   help="the top folders whose units are compiled, comma-separated (default host,game; CI: host,game,gpu)")
    p.add_argument("--launcher", help="a program each compile runs under, e.g. ccache (CI: ccache, with CCACHE_BASEDIR "
                                      "the checkout and --work in it, so the commands are the same every run)")
    a = p.parse_args(argv)
    work = os.path.abspath(a.work)
    synthetic_gen(work)
    plan = subprocess.run([a.cargo, "run", "--quiet", "--locked", "-p", "build-compile", "--example", "plan", "--",
                           "--work", work, "--root", ROOT, "--mode", "dry-run", "--json"],
                          cwd=os.path.join(ROOT, "builder"), stdout=subprocess.PIPE, text=True)
    if plan.returncode:
        print("check_host_compile: the plan failed (above)", file=sys.stderr)
        return 1
    dirs = tuple(d.strip().strip("/") for d in a.dirs.split(",") if d.strip())
    units = host_commands(plan.stdout, dirs)
    if not units:
        print("check_host_compile: the plan names no unit in %s" % ", ".join(dirs), file=sys.stderr)
        return 1

    def one(unit):
        cmd = syntax_only(unit[1])
        r = subprocess.run(([a.launcher] if a.launcher else []) + cmd, capture_output=True, text=True, errors="replace")
        return unit[0], r.returncode, r.stdout + r.stderr

    failed = 0
    with concurrent.futures.ThreadPoolExecutor(max(1, a.jobs)) as pool:
        for src, rc, said in pool.map(one, units):
            if rc:
                failed += 1
                print("FAILED %s\n%s" % (os.path.relpath(norm(src), norm(ROOT)), said.strip()[-4000:]), flush=True)
    print("check_host_compile: %d units of %s, %d failed" % (len(units), ", ".join(dirs), failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
