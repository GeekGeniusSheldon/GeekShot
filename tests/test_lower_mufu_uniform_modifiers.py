"""Check the real Ampere lowerer's MUFU modifiers on authored uniform-register words.

Run with python -I -B tests/test_lower_mufu_uniform_modifiers.py --cxx clang++.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include "shader_recompiler/frontend/ampere/lower_to_maxwell.h"

using Shader::Ampere::Instruction;
using Shader::Ampere::LowerToMaxwell;

static uint32_t mufu_input(uint32_t ur, bool absolute, bool negate, uint32_t op, uint32_t guard) {
    const Instruction mufu{{0x00070d08 | (guard << 12), ur | (uint32_t{absolute} << 30) | (uint32_t{negate} << 31),
                            (1U << 27) | (op << 10), 0}};
    const Instruction exit{{0x0000794d, 0, 0x03800000, 0x000fea00}};
    const auto lowered = LowerToMaxwell(std::array{mufu, exit});
    if (!lowered || lowered.source_instruction_offsets.size() != 2) std::abort();

    // Seed the two sources used here: UR4 is mapped to R220, and URZ reads as zero.
    std::array<uint32_t, 256> regs{};
    regs[220] = std::bit_cast<uint32_t>(-2.0f);
    for (uint32_t i = lowered.source_instruction_offsets[0]; i < lowered.source_instruction_offsets[1]; ++i) {
        const uint64_t word = lowered.instructions[i];
        const auto dst = word & 0xff;
        const auto src = (word >> 8) & 0xff;
        const auto imm = static_cast<uint32_t>(word >> 20);
        if (((word >> 16) & 0xf) != guard) std::abort();
        if ((word & 0xfff8000000000000ULL) == 0x5080000000000000ULL) {
            if (dst != 7 || ((word >> 20) & 0xf) != op) std::abort();
            uint32_t result = regs[src];
            if (word & (1ULL << 46)) result &= 0x7fffffff;
            if (word & (1ULL << 48)) result ^= 0x80000000;
            return result;
        }
        if ((word >> 52) == 0x5c9) {
            regs[dst] = regs[(word >> 20) & 0xff];  // MOV
        } else if ((word >> 56) == 0x04 && ((word >> 53) & 3) == 0) {
            regs[dst] = regs[src] & imm;  // LOP32I.AND
        } else if ((word >> 56) == 0x04 && ((word >> 53) & 3) == 2) {
            regs[dst] = regs[src] ^ imm;  // LOP32I.XOR
        } else if ((word >> 56) == 0x1e) {
            regs[dst] = std::bit_cast<uint32_t>(std::bit_cast<float>(regs[src]) * std::bit_cast<float>(imm));
        } else {
            std::abort();
        }
    }
    std::abort();
}

int main() {
    struct Case { uint32_t ur; bool absolute; bool negate; uint32_t op; uint32_t guard; uint32_t want; };
    const Case cases[] = {
        {4, false, false, 4, 7, 0xc0000000},
        {4, false, true, 4, 7, 0x40000000},
        {4, true, false, 4, 7, 0x40000000},
        {4, true, true, 4, 7, 0xc0000000},
        {63, false, true, 4, 7, 0x80000000},
        {4, false, true, 1, 10, 0x41490fdb},  // @!P2 SIN: negate, then convert turns to radians.
    };
    unsigned failures = 0;
    for (const auto& c : cases) {
        const auto got = mufu_input(c.ur, c.absolute, c.negate, c.op, c.guard);
        if (got != c.want) {
            std::fprintf(stderr, "MUFU op %u, UR%u, abs=%d neg=%d: input %08x, expected %08x\n",
                         c.op, c.ur, c.absolute, c.negate, got, c.want);
            ++failures;
        }
    }
    // R251 is in the lowerer's scratch range. A single-word reciprocal must still lower there.
    const Instruction high_dst{{0x00fb7d08, 0x80000004, 0x08001000, 0}};
    const Instruction exit{{0x0000794d, 0, 0x03800000, 0x000fea00}};
    const auto high = LowerToMaxwell(std::array{high_dst, exit});
    if (!high || high.source_instruction_offsets.size() != 2 || high.source_instruction_offsets[1] == 0) {
        std::fputs("MUFU.RCP R251,-UR4 was refused\n", stderr);
        ++failures;
    } else {
        const uint64_t last = high.instructions[high.source_instruction_offsets[1] - 1];
        if ((last & 0xfff9000000000000ULL) != 0x5081000000000000ULL) {
            std::fputs("MUFU.RCP R251,-UR4 did not preserve negate\n", stderr);
            ++failures;
        }
    }
    if (failures) return 1;
    std::puts("PASS: uniform MUFU preserves abs, negate, signed zero and guarded turns conversion");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX") or shutil.which("clang++") or "g++")
    parser.add_argument("--source", type=Path, default=ROOT)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="lower-mufu-") as tmp:
        source = Path(tmp) / "fixture.cpp"
        binary = Path(tmp) / "fixture.exe"
        source.write_text(FIXTURE, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-w",
                        "-I" + str(args.source / "gpu/vk/eden"), "-I" + str(args.source / "gpu/vk/compat"),
                        str(source), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
