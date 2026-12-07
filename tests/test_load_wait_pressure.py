# SPDX-License-Identifier: GPL-3.0-or-later
"""The safety net of the load default under memory pressure (gpu/vk/vk_programs.cpp load_wait_note, load_default.h): a first
use's wait for its load while the PC's RAM was short (under 1536 MB available, linux_pressure.h's reserve) counts neither toward
longshot_load_start.txt nor toward the strike, and the log says so once; waits with RAM to spare, or RAM not known, count as
before, one session over kNowMs still leaving the marker. load_wait_note and the sample cache are cut from the source and
run with a fixture clock (tests/load_wait_pressure_test.cpp), one case a process. Linux cases also exercise capped cgroups
with and without file cache to reclaim. No game or GPU is needed.

    python -I tests/test_load_wait_pressure.py [--cxx clang++]
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from compiler_command import compiler_command, parse_compiler  # noqa: E402
from srccut import between, block  # noqa: E402

CASES = ("short", "room", "unknown", "stale", "mixed", "struck", "edge")
LINUX_CASES = ("cache-heavy", "cgroup-short")


def cgroup_fixture(folder, cache_heavy):
    (folder / "membership").write_text("0::/slice/game\n", encoding="ascii")
    mib = 1 << 20
    for group, limit, used, active, inactive in (
        ("slice", 32768, 31744, 2048 if cache_heavy else 128, 3072 if cache_heavy else 32),
        ("slice/game", 16384, 15360 if cache_heavy else 14336, 1024 if cache_heavy else 32, 1024 if cache_heavy else 16),
    ):
        path = folder / "cgroups" / group
        path.mkdir(parents=True, exist_ok=True)
        (path / "memory.max").write_text(f"{limit * mib}\n", encoding="ascii")
        (path / "memory.current").write_text(f"{used * mib}\n", encoding="ascii")
        (path / "memory.stat").write_text(
            f"active_file {active * mib}\ninactive_file {inactive * mib}\nfile_dirty {16 * mib}\nfile_writeback {8 * mib}\n",
            encoding="ascii",
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx")
    args = parser.parse_args()
    cxx = parse_compiler(args.cxx) if args.cxx is not None else compiler_command("CXX", "clang++", "g++", "c++")
    if not cxx or not cxx[0]:
        parser.error("no C++ compiler found. Set CXX or pass --cxx.")
    src = (ROOT / "gpu/vk/vk_programs.cpp").read_text(encoding="utf-8")
    head = "void load_wait_note(int64_t ns) {"
    cut = between(src, "constexpr uint64_t kLoadRamMbMask", "// The sampler lives")
    cut += between(src, "std::atomic<int64_t> wait_worst_ns", head) + block(src, head) + "\n"
    with tempfile.TemporaryDirectory(prefix="load-wait-pressure-") as tmp:
        tmp = Path(tmp)
        (tmp / "load_wait_note.inc").write_text(cut, encoding="utf-8")
        exe = tmp / ("load-wait-pressure.exe" if os.name == "nt" else "load-wait-pressure")
        subprocess.run([*cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-D_CRT_SECURE_NO_WARNINGS", "-I" + str(tmp),
                        str(ROOT / "tests/load_wait_pressure_test.cpp"), "-o", str(exe)], check=True)
        failed = []
        for case in CASES + (LINUX_CASES if sys.platform.startswith("linux") else ()):
            folder = tmp / case
            folder.mkdir()
            if case in LINUX_CASES:
                cgroup_fixture(folder, cache_heavy=case == "cache-heavy")
            if subprocess.run([str(exe), case], cwd=folder, timeout=60).returncode:
                failed.append(case)
        if failed:
            raise SystemExit("load_wait_note under memory pressure: failed " + ", ".join(failed))


if __name__ == "__main__":
    main()
