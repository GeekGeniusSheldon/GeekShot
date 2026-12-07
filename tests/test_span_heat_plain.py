"""RX_VK_SPAN_HEAT_PLAIN: a read span's hit adds its pool's heat with no locked instruction, and adds the same heat.

The real gpu/vk/ubo_ssbo_fast.h (ReadSpanTable::lookup, add_read_span_heat) is compiled two ways:
- run: one random trace of lookups over a few pools' spans goes through a table with the plain add and through one with
  the locked add, on one thread: every pool's heat must be the same in both and equal to the heat counted beside them
  (a lookup that counts no heat adds none; a size over the cap adds the cap), and both tables must answer alike;
- to assembly, x86-64 only: a counting lookup with the plain add must hold no lock-prefixed instruction, and the one with
  the locked add must hold one (the control: the check sees a lock where there is one).
vk_draw.cpp's wiring is read: every counting lookup of tl_read_span_table passes span_heat_plain, read at each
recording's start through HOS_AB. Then broken variants of the header must fail.

python -I -B tests/test_span_heat_plain.py [--cxx clang++]
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

VK_INTERNAL_STUB = r"""#pragma once
#include <cstdint>
using VkBuffer = uint64_t;
constexpr uint64_t VK_NULL_HANDLE = 0;
struct BufferRef {
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0, size = 0, address = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
"""

SETTINGS_STUB = """#pragma once
namespace mkwvk {
struct LsSettings { int mirror_heat_cap_kb = 0; };
inline const LsSettings& settings_start() { static const LsSettings s; return s; }
}
"""

RUN = r"""
#include <cstdio>
#include <random>
#include "vk_internal.h"
#include "ubo_ssbo_fast.h"
using namespace mkwvk;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { if (fails++ < 10) std::printf("FAIL:%d %s\n", __LINE__, #c); } } while (0)

static ReadSpanTable plain_t{}, locked_t{};
int main() {
    constexpr int kPools = 4;
    uint64_t heat_plain[kPools] = {}, heat_locked[kPools] = {}, want[kPools] = {};
    const uint64_t stamp = 7, cap = read_span_heat_cap();
    constexpr uint64_t kSpan = 0x400000ull, kEvery = 0x800000ull;   // (a pool's span of 4 MB every 8 MB, in each of its 1 MB buckets)
    for (int i = 0; i < kPools; i++) {
        const uint64_t lo = 0x10000000ull + (uint64_t)i * kEvery, hi = lo + kSpan;
        for (uint64_t at = lo; at < hi; at += 0x100000ull) {
            plain_t.insert(at, ReadSpan{lo, hi, lo, (VkBuffer)(0x100 + i), stamp, &heat_plain[i]});
            locked_t.insert(at, ReadSpan{lo, hi, lo, (VkBuffer)(0x100 + i), stamp, &heat_locked[i]});
        }
    }
    std::mt19937_64 rng(11);
    uint64_t hits = 0, capped = 0;
    for (int n = 0; n < 200000; n++) {
        const int i = (int)(rng() % kPools);
        const uint64_t lo = 0x10000000ull + (uint64_t)i * kEvery;
        const uint64_t addr = lo + rng() % kSpan;
        // (now and then 1.5 MB: past the heat's cap, and often past the span's end)
        const uint64_t size = rng() % 50 == 0 ? 0x180000ull : 1 + rng() % 0x8000;
        const bool count = rng() % 10 != 0;
        BufferRef a, b;
        const bool ha = plain_t.lookup(addr, size, stamp, a, count, true);
        const bool hb = locked_t.lookup(addr, size, stamp, b, count, false);
        CHECK(ha == hb);
        CHECK(a.buffer == b.buffer && a.offset == b.offset && a.size == b.size);
        const bool inside = addr + size <= lo + kSpan;
        if (inside && size > cap) capped++;
        CHECK(ha == inside);
        if (ha) {
            hits++;
            CHECK(a.buffer == (VkBuffer)(0x100 + i) && a.offset == addr - lo);
            if (count) want[i] += size < cap ? size : cap;
        }
    }
    for (int i = 0; i < kPools; i++) CHECK(heat_plain[i] == heat_locked[i] && heat_plain[i] == want[i]);
    CHECK(hits > 100000 && capped > 100);
    if (fails) return 1;
    std::printf("ok: %llu hits, heat %llu (plain) = %llu (locked) = %llu (counted beside them)\n",
                (unsigned long long)hits, (unsigned long long)(heat_plain[0] + heat_plain[1] + heat_plain[2] + heat_plain[3]),
                (unsigned long long)(heat_locked[0] + heat_locked[1] + heat_locked[2] + heat_locked[3]),
                (unsigned long long)(want[0] + want[1] + want[2] + want[3]));
    return 0;
}
"""

ASM = r"""
#include "vk_internal.h"
#include "ubo_ssbo_fast.h"
extern "C" bool span_hit(mkwvk::ReadSpanTable& t, uint64_t a, uint64_t s, uint64_t st, BufferRef& o) {
    return t.lookup(a, s, st, o, true, PLAIN);
}
"""
LOCK = re.compile(r"(?m)^\s*lock\b")

PLAIN_ADD = "if (plain) h.store(h.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);"
LOCKED_ADD = "else h.fetch_add(n, std::memory_order_relaxed);"
# (each must fail: the plain add locked after all, the plain add dropping or doubling the heat, the heat counted where the
# caller asked for none, the switch's off way left without its lock)
MUST_FAIL = {
    "plain_locks": (PLAIN_ADD, "if (plain) h.fetch_add(n, std::memory_order_relaxed);"),
    "plain_drops": (PLAIN_ADD, "if (plain) h.store(h.load(std::memory_order_relaxed), std::memory_order_relaxed);"),
    "plain_twice": (PLAIN_ADD, "if (plain) h.store(h.load(std::memory_order_relaxed) + 2 * n, std::memory_order_relaxed);"),
    "counts_regardless": ("if (count_heat && s0.heat_ptr) add_read_span_heat(", "if (s0.heat_ptr) add_read_span_heat("),
    "off_unlocked": (LOCKED_ADD, "else h.store(h.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);"),
}
ASM_ONLY = {"plain_locks", "off_unlocked"}   # (caught by the assembly alone: x86-64 only)


def check_wiring(draw):
    """Every lookup of tl_read_span_table that counts heat passes span_heat_plain; the switch is read per recording"""
    calls = re.findall(r"tl_read_span_table\.lookup\(([^;]*?)\)\)?[;)]", draw)
    if not calls:
        raise SystemExit("vk_draw.cpp: no tl_read_span_table.lookup( found")
    for args in calls:
        parts = [p.strip() for p in args.split(",")]
        counts = len(parts) < 5 or parts[4] != "false"
        if counts and (len(parts) < 6 or parts[5] != "span_heat_plain"):
            raise SystemExit(f"vk_draw.cpp: a counting lookup without span_heat_plain: lookup({args})")
    if "span_heat_plain_begin_recording();" not in block(draw, "void draw_begin_recording("):
        raise SystemExit("draw_begin_recording does not read RX_VK_SPAN_HEAT_PLAIN for the recording")
    if 'host->ab_value("RX_VK_SPAN_HEAT_PLAIN", env)' not in block(draw, "void span_heat_plain_begin_recording() {"):
        raise SystemExit("RX_VK_SPAN_HEAT_PLAIN is not flipped by HOS_AB")
    if "thread_local bool span_heat_plain = true;" not in draw:
        raise SystemExit("vk_draw.cpp: span_heat_plain is not a thread_local, on by default")


def x86_64(cxx):
    r = subprocess.run([cxx, "-dumpmachine"], capture_output=True, text=True)
    return r.returncode == 0 and re.match(r"(x86_64|amd64)", r.stdout.strip()) is not None


def setup(tmp, name, header):
    d = tmp / name
    (d / "settings").mkdir(parents=True)
    (d / "vk_internal.h").write_text(VK_INTERNAL_STUB, encoding="utf-8")
    (d / "settings" / "settings.h").write_text(SETTINGS_STUB, encoding="utf-8")
    (d / "ubo_ssbo_fast.h").write_text(header, encoding="utf-8")
    return d


def compile_flags(d):
    return ["-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(d)]


def run_check(cxx, d):
    """The trace: 0 and its output, or the failure"""
    (d / "run.cpp").write_text(RUN, encoding="utf-8")
    exe = d / ("run.exe" if sys.platform == "win32" else "run")
    r = subprocess.run([cxx, *compile_flags(d), str(d / "run.cpp"), "-o", str(exe)], capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(f"{d.name}: compile failed:\n{r.stdout}{r.stderr}")
    env = dict(os.environ)
    if sys.platform == "win32":   # (llvm-mingw's libc++ DLL beside its compiler)
        env["PATH"] = str(Path(cxx).resolve().parent) + os.pathsep + env.get("PATH", "")
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120, env=env)
    return r.returncode, (r.stdout + r.stderr).strip()


def asm_check(cxx, d):
    """None when the plain lookup holds no lock and the locked one does, else what is wrong"""
    (d / "asm.cpp").write_text(ASM, encoding="utf-8")
    locks = {}
    for plain in ("true", "false"):
        out = d / f"asm_{plain}.s"
        r = subprocess.run([cxx, *compile_flags(d), f"-DPLAIN={plain}", "-S", str(d / "asm.cpp"), "-o", str(out)],
                           capture_output=True, text=True)
        if r.returncode:
            raise SystemExit(f"{d.name}: compile to assembly failed:\n{r.stdout}{r.stderr}")
        locks[plain] = len(LOCK.findall(out.read_text(encoding="utf-8", errors="replace")))
    if locks["true"]:
        return f"the plain add holds {locks['true']} lock-prefixed instruction(s)"
    if not locks["false"]:
        return "the locked add holds no lock-prefixed instruction (the check sees nothing)"
    return None


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--cxx", default=os.environ.get("CXX") or "clang++")
    a = p.parse_args()
    check_wiring((ROOT / "gpu" / "vk" / "vk_draw.cpp").read_text(encoding="utf-8"))
    header = (ROOT / "gpu" / "vk" / "ubo_ssbo_fast.h").read_text(encoding="utf-8")
    x86 = x86_64(a.cxx)
    with tempfile.TemporaryDirectory(prefix="span-heat-") as td:
        tmp = Path(td)
        d = setup(tmp, "real", header)
        rc, out = run_check(a.cxx, d)
        print(out)
        if rc:
            raise SystemExit("FAIL: the real header's trace")
        if x86:
            wrong = asm_check(a.cxx, d)
            if wrong:
                raise SystemExit("FAIL: the real header: " + wrong)
            print("ok: the plain add holds no lock-prefixed instruction; the locked add does")
        else:
            print("skip: the assembly check (x86-64 only)")
        for name, (old, new) in MUST_FAIL.items():
            if header.count(old) != 1:
                raise SystemExit(f"broken variant {name}: its text is not in the header once: {old!r}")
            if name in ASM_ONLY and not x86:
                continue
            d = setup(tmp, name, header.replace(old, new))
            rc, out = run_check(a.cxx, d)
            wrong = asm_check(a.cxx, d) if x86 and rc == 0 else None
            if rc == 0 and not wrong:
                raise SystemExit(f"FAIL: broken variant {name} passed")
            print(f"broken variant {name}: fails, as it must ({wrong or (out.splitlines()[0] if out else 'no output')})")
    print("PASS: a read span's hit adds the same heat, with no locked instruction when RX_VK_SPAN_HEAT_PLAIN is on")


if __name__ == "__main__":
    main()
