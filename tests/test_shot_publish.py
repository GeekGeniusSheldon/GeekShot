"""Check atomic no-replace publication on the host filesystem, without the game."""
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
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx")
    parser.add_argument("--source", type=Path, default=ROOT / "gpu/vk/vk_replay.cpp")
    args = parser.parse_args()
    compiler = parse_compiler(args.cxx) if args.cxx else compiler_command("CXX", "g++", "clang++")
    if not compiler or not compiler[0]:
        raise SystemExit("missing C++ compiler (set CXX or install g++ or clang++)")
    replay = args.source.read_text(encoding="utf-8")
    production = "\n".join(block(replay, name) for name in (
        "uint32_t crc32(", "static bool write_png_file(", "static std::string shot_utf8(", "static int write_shot_pair(",
    ))
    fixture = (ROOT / "tests/shot_publish_test.cpp").read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="shot-publication-") as folder:
        cpp, exe = Path(folder) / "fixture.cpp", Path(folder) / "shot-publication.exe"
        cpp.write_text(fixture.replace("/* PRODUCTION */", production), encoding="utf-8")
        subprocess.run(compiler + ["-std=c++20", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT),
                                   str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], cwd=folder, check=True, timeout=15)


if __name__ == "__main__":
    main()
