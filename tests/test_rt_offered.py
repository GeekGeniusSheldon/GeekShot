"""Whether the Graphics tab offers the Ray tracing rows (gpu/vk/rt_offered.h rt_rows_offered, LS_CAP_RAY_TRACING): a device
that traces and, from NVIDIA, an RTX card (others run ray queries in software); the rule built as C++ and run on invented devices, and the
capability's bit set by it in settings/caps.cpp and needed by every Ray tracing row (game/mods/graphics/mod.toml). No game, GPU
or Vulkan.

python -I -B tests/test_rt_offered.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

PROGRAM = r"""
#include "rt_offered.h"
#include <cstdio>
#define CHECK(name, c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s\n", name); return 1; } } while (0)
int main() {
    using mkwvk::rt_rows_offered;
    CHECK("an RTX card", rt_rows_offered(true, 0x10de, "NVIDIA GeForce RTX 3090"));
    CHECK("a GTX 16 card", !rt_rows_offered(true, 0x10de, "NVIDIA GeForce GTX 1660 SUPER"));
    CHECK("a GTX 10 card", !rt_rows_offered(true, 0x10de, "NVIDIA GeForce GTX 1080 Ti"));
    CHECK("a TITAN Xp", !rt_rows_offered(true, 0x10de, "NVIDIA TITAN Xp"));
    CHECK("a TITAN V", !rt_rows_offered(true, 0x10de, "NVIDIA TITAN V"));
    CHECK("a Quadro P card", !rt_rows_offered(true, 0x10de, "Quadro P4000"));
    CHECK("a Turing card with no RT cores", !rt_rows_offered(true, 0x10de, "NVIDIA T1000"));
    CHECK("a Quadro RTX card", rt_rows_offered(true, 0x10de, "Quadro RTX 5000"));
    CHECK("an RTX A card", rt_rows_offered(true, 0x10de, "NVIDIA RTX A4000"));
    CHECK("a TITAN RTX", rt_rows_offered(true, 0x10de, "NVIDIA TITAN RTX"));
    CHECK("an AMD card", rt_rows_offered(true, 0x1002, "AMD Radeon RX 6800 XT (RADV NAVI21)"));
    CHECK("the Steam Deck", rt_rows_offered(true, 0x1002, "AMD Custom GPU 0405 (RADV VANGOGH)"));
    CHECK("an Intel card", rt_rows_offered(true, 0x8086, "Intel(R) Arc(TM) A770 Graphics"));
    CHECK("a device that does not trace", !rt_rows_offered(false, 0x10de, "NVIDIA GeForce RTX 4090"));
    CHECK("no name", rt_rows_offered(true, 0x10de, nullptr));
    std::puts("ok");
    return 0;
}
"""


def need(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        src, exe = Path(tmp) / "t.cpp", Path(tmp) / "t.exe"
        src.write_text(PROGRAM, encoding="utf-8")
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "gpu" / "vk"), str(src),
                            "-o", str(exe)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "the program did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "the rule failed:\n" + r.stderr + r.stdout)

    menu = (ROOT / "gpu" / "vk" / "settings" / "caps.cpp").read_text(encoding="utf-8")
    need("if (rt_rows_offered(rt::scene_supported(), dev.props.vendorID, dev.props.deviceName)) bits |= LS_CAP_RAY_TRACING;"
         in menu, "settings/caps.cpp does not set LS_CAP_RAY_TRACING by rt_rows_offered")
    toml = (ROOT / "game" / "mods" / "graphics" / "mod.toml").read_text(encoding="utf-8")
    rows = [b for b in toml.split("[[settings]]") if re.search(r'^id = "(rt_\w+|ray_tracing_preset)"$', b, re.M)]
    need(len(rows) == 8, "the Ray tracing rows are not the preset and its seven rows: %d" % len(rows))
    for b in rows:
        need('needs = "rayTracing"' in b, "a Ray tracing row is shown without the capability:\n" + b.strip().splitlines()[0])
    print("ok: test_rt_offered")


if __name__ == "__main__":
    main()
