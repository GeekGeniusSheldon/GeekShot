# SPDX-License-Identifier: GPL-3.0-or-later
"""The record of the graphics pipelines this install's play drew (gpu/vk/vk_draw.cpp pipeline_drawn, drawn_read,
longshot_pipelines_drawn.bin), which a start reads to keep alive only those (precompile_run,
tests/test_precompile_pipeline_cleanup.py) and to build each other one into the caches and destroy it at once.

A start builds every noted pipeline before the title (~39,000, nearly all of them the preparation's state list's), and
each one alive holds ~28 KB of the driver's VRAM on NVIDIA (RTX 5080: +1.1 GB). Checked here without a GPU or game, on
the record's code cut out of vk_draw.cpp, each run of the fixture a session:
- with no file there is no record (a start then keeps every one, as before);
- a session's draws are written once each, and read back by the next; a later session adds only the keys it is the first
  to draw;
- a file ending in part of a key (a full disk) or that is no record is written anew, whole, with what it held;
- RX_VK_NO_PROGRAM_CACHE writes nothing, as for the notes;
- a start keeps alive only the drawn ones (start_keeps_drawn_only) where there is a record that holds a key, and keeps
  every one with no record (the first session since it came), with a record of no key (opened before play, a start
  killed before its first draw), in a --prepare-shaders run, without pipelineCreationCacheControl or with
  RX_VK_START_KEEP_DRAWN=0.

python -I -B tests/test_pipelines_drawn.py [--cxx clang++]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#define _CRT_SECURE_NO_WARNINGS
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "compat/longshot_env.h"

static std::string folder;
std::string cache_path(const char* name) { return folder + "/" + name; }
inline void logf(const char*, ...) {}

#include "cut.inc"

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    folder = argv[1];
    const std::string what = argv[2];
    if (what == "open") {   // (precompile_run opens the record before play)
        pipelines_drawn_open();
        return 0;
    }
    if (what == "draw") {   // (a session: its draws, in order)
        for (int i = 3; i < argc; i++) pipeline_drawn(std::strtoull(argv[i], nullptr, 10));
        return 0;
    }
    std::unordered_set<uint64_t> keys;
    if (what == "keeps") {   // (a start's choice: keep alive only the drawn ones?)
        const bool only = start_keeps_drawn_only(argc > 3 && std::string(argv[3]) == "1", keys);
        std::printf("%s %zu\n", only ? "drawn-only" : "all", keys.size());
        return 0;
    }
    const bool known = drawn_read(keys);
    std::vector<uint64_t> sorted(keys.begin(), keys.end());
    std::sort(sorted.begin(), sorted.end());
    std::printf("%s", known ? "known" : "none");
    for (const uint64_t k : sorted) std::printf(" %llu", (unsigned long long)k);
    std::printf("\n");
    return 0;
}
"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default=os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++") or "g++")
    p.add_argument("--source-dir", type=Path, default=ROOT, help="repo root to cut gpu/vk/vk_draw.cpp from")
    args = p.parse_args()

    draw = (args.source_dir / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    if "void pipeline_drawn(" not in draw or "bool drawn_read(" not in draw or "bool start_keeps_drawn_only(" not in draw:
        print("FAIL: vk_draw.cpp keeps no record of the pipelines play drew (no pipeline_drawn / drawn_read): a start can "
              "only keep every noted pipeline alive")
        return 1
    cut = between(draw, "constexpr char kDrawnMagic[8]", "// ---- (longshot) The variants of compute programs")
    # (precompile_run asks before its workers are made, and opens the record for play only after it read it: opened first, the
    # file a start just made would be read as a record)
    run_cut = between(draw, "pre->notes = std::move(notes), pre->computes = std::move(computes)",
                      "const auto worker = [pre, total] {")
    ask, opens = run_cut.find("pre->drawn_only = start_keeps_drawn_only("), run_cut.find("pipelines_drawn_open()")
    if ask < 0 or opens < ask:
        print("FAIL: precompile_run does not ask start_keeps_drawn_only before its workers, before it opens the record: "
              "a start keeps every pipeline, or reads the record it just made")
        return 1

    with tempfile.TemporaryDirectory(prefix="pipelines-drawn-") as tmp:
        tmp = Path(tmp)
        (tmp / "cut.inc").write_text(cut + "\n", encoding="utf-8")
        cpp = tmp / "fixture.cpp"
        exe = tmp / ("fixture.exe" if os.name == "nt" else "fixture")
        cpp.write_text(FIXTURE, encoding="utf-8")
        cmd = [args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread",
               "-I", str(tmp), "-I", str(args.source_dir / "gpu/vk"), str(cpp), "-o", str(exe)]
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        if res.returncode != 0:
            sys.stderr.write(res.stdout + res.stderr)
            return 1
        base = {k: v for k, v in os.environ.items()
                if k not in ("RX_VK_NO_PROGRAM_CACHE", "RX_VK_START_KEEP_DRAWN", "LONGSHOT_PREPARE_ONLY")}
        if os.name == "nt":
            cxx_dir = str(Path(args.cxx).resolve().parent)
            if Path(cxx_dir).is_dir():
                base["PATH"] = cxx_dir + os.pathsep + base.get("PATH", "")

        def run(folder, *argv, env=None):
            r = subprocess.run([str(exe), str(folder), *map(str, argv)], capture_output=True, text=True, timeout=60,
                               env={**base, **(env or {})})
            if r.returncode != 0:
                raise SystemExit("FAIL: the fixture stopped (%d): %s" % (r.returncode, r.stderr))
            return r.stdout.strip()

        fails = []

        def check(cond, what):
            if not cond:
                fails.append(what)

        game = tmp / "game"
        game.mkdir()
        record = game / "longshot_pipelines_drawn.bin"
        check(run(game, "read") == "none", "no file: no record")
        run(game, "draw", 11, 22, 11)
        check(run(game, "read") == "known 11 22", "a session's draws read back: " + run(game, "read"))
        check(record.stat().st_size == 8 + 2 * 8, "each key once: %d bytes" % record.stat().st_size)
        run(game, "draw", 33, 11, 22)   # (the next session: only the key it is the first to draw is added)
        check(run(game, "read") == "known 11 22 33", "the next session's added: " + run(game, "read"))
        check(record.stat().st_size == 8 + 3 * 8, "keys drawn before not written again: %d bytes" % record.stat().st_size)
        with open(record, "ab") as f:   # (a full disk: part of a key at the end)
            f.write(b"\x01\x02\x03")
        run(game, "draw", 44)
        check(run(game, "read") == "known 11 22 33 44", "a part key's file written anew whole: " + run(game, "read"))
        check(record.stat().st_size == 8 + 4 * 8, "no part key left: %d bytes" % record.stat().st_size)
        record.write_bytes(b"not a record of keys")
        check(run(game, "read") == "none", "a file that is no record: no record")
        run(game, "draw", 55)
        check(run(game, "read") == "known 55", "a file that is no record written anew: " + run(game, "read"))
        # (a start's choice: only with a record, not in a preparation, with the cache control, the switch not 0)
        fresh = tmp / "fresh"
        fresh.mkdir()
        check(run(fresh, "keeps", 1) == "all 0", "no record: every one kept: " + run(fresh, "keeps", 1))
        opened = tmp / "opened"
        opened.mkdir()
        run(opened, "open")   # (opened before play, a start killed before its first draw: an empty record)
        check(run(opened, "read") == "known", "the record opened before play: " + run(opened, "read"))
        check(run(opened, "keeps", 1) == "all 0", "a record with no key: every one kept, not every one let go: "
              + run(opened, "keeps", 1))
        check(run(game, "keeps", 1) == "drawn-only 1", "a record: only its keys kept: " + run(game, "keeps", 1))
        check(run(game, "keeps", 0).startswith("all"), "no pipelineCreationCacheControl: every one kept")
        check(run(game, "keeps", 1, env={"LONGSHOT_PREPARE_ONLY": "1"}).startswith("all"), "a preparation keeps every one")
        check(run(game, "keeps", 1, env={"RX_VK_START_KEEP_DRAWN": "0"}).startswith("all"), "RX_VK_START_KEEP_DRAWN=0")
        check(run(game, "keeps", 1, env={"RX_VK_START_KEEP_DRAWN": "1"}).startswith("drawn-only"), "RX_VK_START_KEEP_DRAWN=1")
        check(run(game, "keeps", 1, env={"RX_VK_NO_PROGRAM_CACHE": "1"}).startswith("all"),
              "RX_VK_NO_PROGRAM_CACHE: the record is not kept, so not read: every one kept")
        off = tmp / "off"
        off.mkdir()
        run(off, "open", env={"RX_VK_NO_PROGRAM_CACHE": "1"})
        run(off, "draw", 66, env={"RX_VK_NO_PROGRAM_CACHE": "1"})
        check(not (off / "longshot_pipelines_drawn.bin").exists(), "RX_VK_NO_PROGRAM_CACHE writes no record")
        if fails:
            for f in fails:
                print("FAIL:", f)
            return 1
    print("PASS: the pipelines play drew are written once each and read back by the next session")
    return 0


if __name__ == "__main__":
    sys.exit(main())
