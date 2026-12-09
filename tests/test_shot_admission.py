"""Bound screenshot requests across the bridge and mod API through the asynchronous write."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compiler_command import compiler_command, parse_compiler
from srccut import block

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx")
    args = p.parse_args()
    compiler = parse_compiler(args.cxx) if args.cxx else compiler_command("CXX", "g++", "clang++")
    if not compiler or not compiler[0]:
        raise SystemExit("missing C++ compiler (set CXX or install g++ or clang++)")
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    start = replay.index("using ShotDone =") if "using ShotDone =" in replay else replay.index("struct ShotAsk {")
    end = replay.index("int shot_ask_of(", start)
    production = [replay[start:end]]
    for marker in ("static bool shot_scene_name(", "void shot_ask_finish(", "int shot_ask_of(", "int shot_ask(", "int shot_pair(", "int shot_full(",
                   "void shot_ask_record(", "void shot_ask_take("):
        if marker in replay:
            production.append(block(replay, marker))
        elif marker not in ("static bool shot_scene_name(", "void shot_ask_finish(", "int shot_pair("):
            raise SystemExit(f"missing renderer function: {marker}")
    harness = (ROOT / "tests/shot_admission_test.cpp").read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="shot-admission-") as folder:
        cpp, exe = Path(folder) / "fixture.cpp", Path(folder) / "fixture.exe"
        cpp.write_text(harness.replace("/* PRODUCTION */", "\n".join(production)), encoding="utf-8")
        subprocess.run(compiler + ["-std=c++20", "-pthread", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], cwd=folder, timeout=15, check=True)


if __name__ == "__main__":
    main()
