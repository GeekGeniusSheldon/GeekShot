"""The renderer's imports line counts the imports no game pool overlaps any more and the imports no submission bound for 600, by
their bytes (gpu/vk/vk_memory.cpp, the imports line in imports_give_back; the map-change proposal 01's step 0).

Every 1200 mirror epochs the renderer logs its imports of guest memory: "vk: imports: N live (M MB), ...". The line now ends
with two counts more: the live imports outside every game pool (the pool they were made for is gone and none overlaps them, so
nothing binds there until a new pool does, and their memory stays pinned) and those unbound for 600 submissions or more (the
recording's value past their last binding). They say how much a give-back of dead or idle imports could free before one is
written. The tools that read the line match its text before them, which stays as it was.

The fixture is the line's block cut from vk_memory.cpp, with GuestPool as it is, fed tables of imports and game pools: none,
an import in a pool, one a pool overlaps only in part, one a short pool inside a long one overlaps, one in no pool, one ending
where a pool starts, idle ones at 599, 600 and more than 600 submissions, one bound in a later submission than the recording's
(a value past mem_rec_value: not idle), and 300 imports with every third pool gone. The counts and bytes on the line must be
what the tables give; the text before them must be the line it was. The source check holds the line to GuestPool::overlapping
and the 600 to the import's last binding.

python -I -B tests/test_imports_outside_pools.py [--cxx clang++]
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block, between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

struct Pool { uint64_t lo = 0, hi = 0, last_value = 0; };   // (the fields the line reads)
uint64_t mem_rec_value = 0;
uint64_t st_retired_imports_freed = 0, st_retired_import_bytes_freed = 0;
std::map<uint64_t, Pool> imported;

GUEST_POOL

std::vector<GuestPool> guest_pools;
static std::string line;
static void logf(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    line = buf;
}
static void imports_line(size_t retired_alive, uint64_t retired_bytes) {
    if (true) {
ACTUAL

static const uint64_t MB = 1ull << 20, A = 0x1000000000ull;
static int failures;

static void pools(std::vector<std::pair<uint64_t, uint64_t>> ranges) {   // (the game's pools, as memory_sync keeps them)
    guest_pools.clear();
    for (auto& [lo, hi] : ranges) guest_pools.push_back({lo, hi});
    std::sort(guest_pools.begin(), guest_pools.end(), [](const GuestPool& a, const GuestPool& b) {
        return a.lo != b.lo ? a.lo < b.lo : a.hi < b.hi;
    });
    GuestPool::link(guest_pools);
}
static void import(uint64_t lo, uint64_t hi, uint64_t last_value) {
    Pool p;
    p.lo = lo, p.hi = hi, p.last_value = last_value;
    imported[lo] = p;
}
static void expect(const char* name, const char* want) {
    imports_line(2, 3 * MB);
    if (line == want) return;
    failures++;
    std::printf("FAIL %s:\n  got:  %s\n  want: %s\n", name, line.c_str(), want);
}
#define HEAD "vk: imports: "

int main() {
    st_retired_imports_freed = 5, st_retired_import_bytes_freed = 7 * MB;
    mem_rec_value = 1000;

    imported.clear(), pools({});
    expect("none", HEAD "0 live (0 MB), 2 retired still imported (3 MB), 5 retired given back (7 MB); outside every game pool 0 (0 MB); "
                   "unbound 600+ submissions 0 (0 MB)");

    imported.clear(), pools({{A, A + 64 * MB}});
    import(A + 8 * MB, A + 16 * MB, 1000);
    expect("in a pool", HEAD "1 live (8 MB), 2 retired still imported (3 MB), 5 retired given back (7 MB); outside every game pool 0 "
                        "(0 MB); unbound 600+ submissions 0 (0 MB)");

    imported.clear(), pools({{A + 4 * MB, A + 6 * MB}});
    import(A, A + 8 * MB, 1000);   // (the pool inside it only)
    import(A + 5 * MB, A + 16 * MB, 1000);   // (a pool over its first megabyte)
    expect("in part", HEAD "2 live (19 MB), 2 retired still imported (3 MB), 5 retired given back (7 MB); outside every game pool 0 "
                      "(0 MB); unbound 600+ submissions 0 (0 MB)");

    // (a short pool inside a long one: the import past the short one's end is in the long one, which only its outer link finds)
    imported.clear(), pools({{A, A + 64 * MB}, {A + MB, A + 2 * MB}});
    import(A + 32 * MB, A + 40 * MB, 1000);
    expect("past a short pool", HEAD "1 live (8 MB), 2 retired still imported (3 MB), 5 retired given back (7 MB); outside every game "
                                "pool 0 (0 MB); unbound 600+ submissions 0 (0 MB)");

    imported.clear(), pools({{A, A + 8 * MB}, {A + 64 * MB, A + 72 * MB}});
    import(A + 16 * MB, A + 48 * MB, 1000);   // (between the two)
    import(A + 56 * MB, A + 64 * MB, 1000);   // (ending where a pool starts: not in it)
    import(A + 8 * MB, A + 12 * MB, 1000);    // (starting where a pool ends: not in it)
    import(A + 2 * MB, A + 4 * MB, 1000);     // (in the first)
    expect("outside", HEAD "4 live (46 MB), 2 retired still imported (3 MB), 5 retired given back (7 MB); outside every game pool 3 "
                      "(44 MB); unbound 600+ submissions 0 (0 MB)");

    imported.clear(), pools({{A, A + 64 * MB}});
    import(A, A + MB, 401);           // (599 submissions: bound in this window)
    import(A + MB, A + 3 * MB, 400);  // (600)
    import(A + 3 * MB, A + 7 * MB, 0);   // (never bound since it was made)
    import(A + 7 * MB, A + 15 * MB, 1200);   // (bound in a submission after the recording's value: not idle)
    expect("idle", HEAD "4 live (15 MB), 2 retired still imported (3 MB), 5 retired given back (7 MB); outside every game pool 0 "
                   "(0 MB); unbound 600+ submissions 2 (6 MB)");

    imported.clear(), pools({});
    import(A, A + 2 * MB, 0);
    expect("both", HEAD "1 live (2 MB), 2 retired still imported (3 MB), 5 retired given back (7 MB); outside every game pool 1 "
                   "(2 MB); unbound 600+ submissions 1 (2 MB)");

    // (300 imports of a megabyte, a pool round each but every third pool gone; every fifth import idle)
    imported.clear();
    std::vector<std::pair<uint64_t, uint64_t>> ranges;
    for (uint64_t i = 0; i < 300; i++) {
        import(A + i * 2 * MB, A + i * 2 * MB + MB, i % 5 ? 1000 : 100);
        if (i % 3) ranges.push_back({A + i * 2 * MB, A + i * 2 * MB + MB});
    }
    pools(ranges);
    expect("many", HEAD "300 live (300 MB), 2 retired still imported (3 MB), 5 retired given back (7 MB); outside every game pool 100 "
                   "(100 MB); unbound 600+ submissions 60 (60 MB)");

    if (failures) return 1;
    std::printf("ok\n");
    return 0;
}
"""

# The line's counts: by GuestPool::overlapping, over the import's whole range, and by its last binding against the recording's value
RULES = ["GuestPool::overlapping(guest_pools, p.lo, p.hi)", "mem_rec_value - std::min(mem_rec_value, p.last_value) >= 600"]


def fixture(memory):
    """The fixture with vk_memory.cpp's GuestPool and the imports line's block as they are"""
    # (the block after the epoch's check, to the end of imports_give_back: it closes the fixture's `if` and its function)
    cut = between(memory, "uint64_t live_bytes = 0;", "void mirror_free(Pool& p) {")
    return FIXTURE.replace("GUEST_POOL", block(memory, "struct GuestPool {") + ";").replace("ACTUAL", cut)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--cxx", default="clang++")
    args = ap.parse_args()
    memory = (ROOT / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")

    line = between(memory, "uint64_t live_bytes = 0;", "void mirror_free(Pool& p) {")
    missing = [r for r in RULES if r not in line]
    if missing:
        print("FAIL source: the imports line does not count by " + "; ".join(missing))
        return 1

    with tempfile.TemporaryDirectory() as tmp:
        src, exe = Path(tmp) / "imports_line.cpp", Path(tmp) / "imports_line.exe"
        src.write_bytes(fixture(memory).encode("utf-8"))
        build = subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-o", str(exe), str(src)],
                               capture_output=True, text=True, timeout=120)
        if build.returncode:
            print("FAIL build:\n" + build.stdout + build.stderr)
            return 1
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        sys.stdout.write(run.stdout)
        if run.returncode:
            return 1
    print("PASS: the imports line counts the imports outside every game pool and those unbound for 600 submissions, by bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
