"""Compile and run the VRAM mirrors' budget rule (gpu/vk/mirror_budget.h; no game/GPU required), and check that vk_memory.cpp's
mirror_budget still uses it alone: one rule by the card, with no Quality preset or menu row over it (an 8 GB card's Balanced
preset held 1024 MB, where the pools went over PCIe). Its rule, cut from vk_memory.cpp, is built where uint64_t is unsigned
long, as on Linux, and run.

python -I -B tests/test_mirror_budget.py [--cxx g++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "g++"]

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    if marker not in text:
        raise SystemExit("gpu/vk/vk_memory.cpp no longer has: " + marker)
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def check_source():
    mem = (ROOT / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")
    if '#include "mirror_budget.h"' not in mem:
        raise SystemExit("vk_memory.cpp no longer includes mirror_budget.h")
    budget = block(mem, "uint64_t mirror_budget() {")
    for needle in ["settings_start().mirror_budget_mb","mirror_rule::auto_bytes(device_vram_bytes())"]:
        if needle not in budget:
            raise SystemExit("vk_memory.cpp: mirror_budget() no longer has: " + needle)
    # (#637 put a rule of its own ahead of the header's here, a third up to 1700 MB for every card of 6.5 GB or less: a 4 GB
    # card got 1365 MB where the header's small cards keep 256 MB. The 6 GB cards' part of it is in the header now)
    if "vram / 8" in budget or "vram / 4" in budget or "vram / 3" in budget or "1700" in budget or "<< 30" in budget:
        raise SystemExit("vk_memory.cpp: mirror_budget() works the size out itself again, apart from mirror_budget.h")
    # (no preset or row: the options do not reach it)
    if "opts." in budget or "preset_caps_memory" in mem:
        raise SystemExit("vk_memory.cpp: mirror_budget() reads the options again (a preset's or a row's mirrors)")
    # (device_policy.h mirror_small: AMD's Windows driver on GCN, which stopped the system paging memory in with 2 GB of mirrors;
    # its value, 256 MB, is checked by running the rule below)
    if "if (dev.policy.mirror_small) return" not in budget or (
            budget.index("dev.policy.mirror_small") < budget.index("settings_start().mirror_budget_mb")):
        raise SystemExit("vk_memory.cpp: mirror_budget()'s Auto no longer has its mirror_small case, after the setting")
    if mem.count('env_on("RX_VK_MIRROR_TIGHT") || dev.policy.mirror_small') != 2:
        raise SystemExit("vk_memory.cpp: RX_VK_MIRROR_TIGHT's rule (the mirrors and their trims) no longer on under mirror_small")
    return budget


# (mirror_budget()'s rule, cut from vk_memory.cpp, compiled where uint64_t is unsigned long, as on Linux (LP64): its returns must
# all be one type, or the lambda's return type is not deduced and the renderer does not build there. Main did not build on Linux
# after #3331 returned 256ull (unsigned long long) beside (uint64_t)(v - 1); Windows and macOS, where uint64_t is unsigned long
# long, built it. Then each case's value, run)
RULE_CPP = r"""
#include <cstdio>
#include <cstdlib>
namespace lp64 {
using uint64_t = unsigned long;   // (as Linux's <stdint.h> has it on x86-64 and arm64)
using int32_t = int;
struct Settings { int32_t mirror_budget_mb = 0; };
Settings settings;
const Settings& settings_start() { return settings; }
struct { struct { bool mirror_small = false; } policy; } dev;
namespace mirror_rule { uint64_t auto_bytes(uint64_t vram) { return vram / 4; } }
uint64_t device_vram_bytes() { return 2048ul << 20; }   // (2 GB: fits a 32-bit unsigned long too)
uint64_t rule() { return @LAMBDA@(); }
}
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
int main() {
    using namespace lp64;
    CHECK(rule() == (512ul << 20));                                    // (Auto: auto_bytes of the card)
    dev.policy.mirror_small = true;
    CHECK(rule() == (256ul << 20));                                    // (mirror_small: 256 MB)
    settings.mirror_budget_mb = 1025;                                   // (the hidden setting, stored n + 1: 1024 MB, over both)
    CHECK(rule() == (1024ul << 20));
    dev.policy.mirror_small = false;
    CHECK(rule() == (1024ul << 20));
    settings.mirror_budget_mb = 0;
    std::printf("PASS: mirror_budget()'s rule, built where uint64_t is unsigned long\n");
    return 0;
}
"""


def check_rule_lp64(cxx, budget, tmp):
    lam = block(budget, "static const uint64_t b = [] {")
    lam = lam[lam.index("[]"):]
    src = Path(tmp) / "mirror_budget_rule.cpp"
    src.write_text(RULE_CPP.replace("@LAMBDA@", lam), encoding="utf-8")
    exe = Path(tmp) / "mirror-budget-rule"
    built = subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)],
                           capture_output=True, text=True)
    if built.returncode:
        raise SystemExit("vk_memory.cpp: mirror_budget()'s rule does not build where uint64_t is unsigned long (Linux):\n"
                         + built.stderr)
    subprocess.run([str(exe)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    budget = check_source()
    with tempfile.TemporaryDirectory(prefix="mirror-budget-") as tmp:
        check_rule_lp64(args.cxx, budget, tmp)
        exe = Path(tmp) / "mirror-budget"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests/test_mirror_budget.cpp"), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
