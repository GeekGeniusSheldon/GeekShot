"""MFG Unlocker in the FPS counter (gpu/vk/mfg_unlocker_rules.h, vk_stats.cpp, the stats' framegen_with, longshot/stats'
frameGenerationWith, the fps-counter mod's line), without a GPU, Windows or the mod: the rules, compiled and run
(tests/mfg_unlocker_rules_test.cpp); the renderer fills framegen_with only through them, and only on Windows; the field is
the C header's, host-sys's mirror's, the API schema's and the counter's.

python -I -B tests/test_mfg_unlocker.py [--cxx g++]
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def need(ok, what):
    if not ok:
        raise SystemExit("test_mfg_unlocker: " + what)


def check_source():
    caps = read("game/settings_caps.h")
    stats = caps[caps.index("typedef struct LsFrameStats"):caps.index("} LsFrameStats;")]
    need(re.search(r"uint32_t framegen_with;", stats) is not None, "LsFrameStats has framegen_with")
    need("reserved" not in stats, "LsFrameStats's reserved field is framegen_with now")
    link = read("game/crates/host-sys/src/settings_link.rs")
    mirror = link[link.index("pub struct LsFrameStats"):]
    mirror = mirror[:mirror.index("}")]
    need("pub framegen_with: u32," in mirror and "reserved" not in mirror, "host-sys mirrors framegen_with")
    vk = read("gpu/vk/vk_stats.cpp")
    need('#include "mfg_unlocker_rules.h"' in vk, "vk_stats.cpp uses the rules")
    need("work.framegen_with = mfg_unlocker_rules::framegen_with(" in vk, "vk_stats.cpp fills framegen_with by the rules")
    loaded = vk[vk.index("static bool mfg_unlocker_loaded()"):]
    need(loaded.index("#else") > loaded.index("K32EnumProcessModules"), "the modules are read on Windows only")
    need("dlss && mfg_unlocker_loaded()" in vk, "the DLLs are looked at only while DLSS FG makes the frames")
    rules = read("gpu/vk/mfg_unlocker_rules.h")
    need("CompareStringOrdinal(" in rules, "folders compare by Windows' own table on Windows")
    need("LOAD_LIBRARY_SEARCH_SYSTEM32" in loaded, "version.dll comes from System32 alone")
    need("LoadLibrary" not in loaded.replace('LoadLibraryExW(L"version.dll"', ""), "the renderer loads nothing else")
    schema = read("game/modapi/schema/types.toml")
    frame = schema[schema.index('name = "FrameStats"'):]
    frame = frame[:frame.index("]\n")]
    need('name = "frameGenerationWith"' in frame, "longshot/stats' FrameStats has frameGenerationWith")
    rust = read("game/crates/api/src/services/stats.rs")
    need("frame_generation_with:" in rust and "MFG_UNLOCKER" in rust, "stats.rs fills frameGenerationWith")
    counter = read("game/mods/fps-counter/src/counter.ts")
    need("export function withText(" in counter, "the counter has the line")
    head = counter[counter.index("export function drawHead("):]
    need(head.index("withText(st)") > head.index("baseText(st)"), "the line is under the frame generation line")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="mfg-unlocker-") as tmp:
        exe = Path(tmp) / "mfg_unlocker_rules"
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                        str(ROOT / "tests" / "mfg_unlocker_rules_test.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=120)


if __name__ == "__main__":
    sys.exit(main())
