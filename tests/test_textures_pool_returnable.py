"""The VRAM compaction runs only for free space a run can give back, counted pool by pool.

The textures live in two VMA pools (#2810): the large one, whose blocks made at the start VMA keeps whatever they hold
(texture_pool_kept), and the small textures' one, which has none kept. A compaction run is due when
vram_compact::returnable(blocks, free, kept) passes its line (vk_texture.cpp), and image_compact_begin (vk_vma.cpp) picks
the pool to compact by each pool's own returnable. gpu/vk/vk_vma.cpp textures_pool_usage summed the two pools' blocks and
free space but gave as kept the large pool's blocks alone: the free space inside the large pool's kept blocks, which no run
gives back, counted as returnable up to the small pool's size. A 16 GB card with its large pool down to its 24 kept blocks
(768 MB, 300 MB free in them) and a small pool of 160 MB (10 MB free) had 160 MB "returnable", past the 128 MB line: a run
started, compacted the small pool, gave back nothing, and started again at the next check, for as long as the scene fit.

textures_pool_usage is cut out of vk_vma.cpp and run over stand-in pool statistics; what vram_compact.h's returnable makes
of its three numbers must be what image_compact_begin counts: the large pool's returnable plus the small pool's free space.

    python -I -B tests/test_textures_pool_returnable.py [--cxx g++]
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include "gpu/vk/vram_compact.h"
#define VK_NULL_HANDLE nullptr
struct VmaPool_T {};
using VmaPool = VmaPool_T*;
using VmaAllocator = void*;
struct VmaStatistics { uint32_t blockCount, allocationCount; uint64_t blockBytes, allocationBytes; };
static VmaPool_T large_pool, small_pool;
static VmaAllocator vma = nullptr;
static VmaStatistics large_st{}, small_st{};
void vmaGetPoolStatistics(VmaAllocator, VmaPool pool, VmaStatistics* st) { *st = pool == &large_pool ? large_st : small_st; }
VmaPool texture_pool = &large_pool;
VmaPool texture_small_pool = VK_NULL_HANDLE;
uint64_t texture_pool_kept = 0;
@USAGE@
int main(int argc, char** argv) {
    if (argc != 6) return 2;
    const uint64_t mb = 1ull << 20;
    large_st.blockBytes = strtoull(argv[1], nullptr, 10) * mb;
    large_st.allocationBytes = large_st.blockBytes - strtoull(argv[2], nullptr, 10) * mb;
    texture_pool_kept = strtoull(argv[3], nullptr, 10) * mb;
    small_st.blockBytes = strtoull(argv[4], nullptr, 10) * mb;
    small_st.allocationBytes = small_st.blockBytes - strtoull(argv[5], nullptr, 10) * mb;
    texture_small_pool = small_st.blockBytes ? &small_pool : VK_NULL_HANDLE;
    uint64_t blocks = 0, free_bytes = 0, kept = 0, reserved = 0;
    if (!textures_pool_usage(&blocks, &free_bytes, &kept, &reserved)) return 3;
    /* (image_compact_begin's count: each pool's own, the small one keeping no block) */
    const uint64_t large_free = large_st.blockBytes - large_st.allocationBytes;
    const uint64_t want = vram_compact::returnable(large_st.blockBytes, large_free, texture_pool_kept) +
                          (small_st.blockBytes - small_st.allocationBytes);
    const uint64_t got = vram_compact::returnable(blocks, free_bytes, kept);
    /* (none kept, an integrated GPU: kept stays 0, which vram_compact::kept_only reads as never down to its kept blocks:
       the 90% rule there must not wait, vram_compact.h blocks_at_start) */
    if (!texture_pool_kept && kept) {
        std::fprintf(stderr, "FAIL: no block kept, but kept is %llu MB: kept_only could hold the count line's squeeze\n",
                     (unsigned long long)(kept / mb));
        return 1;
    }
    /* (the 97% rule's guard: down to the large pool's blocks made at the start, the small pool's blocks too counted: its
       textures are not "kept", they are evicted and its blocks go back) */
    const bool want_only = texture_pool_kept && large_st.blockBytes + small_st.blockBytes <= texture_pool_kept;
    if (vram_compact::kept_only(blocks, reserved) != want_only) {
        std::fprintf(stderr, "FAIL: large %s MB (%s free, %s kept), small %s MB (%s free): kept_only is %d, want %d\n", argv[1],
                     argv[2], argv[3], argv[4], argv[5], (int)!want_only, (int)want_only);
        return 1;
    }
    if (got != want || free_bytes != large_free + small_st.blockBytes - small_st.allocationBytes) {
        std::fprintf(stderr, "FAIL: large %s MB (%s free, %s kept), small %s MB (%s free): returnable %llu MB, want %llu "
                     "(free counted %llu MB)\n", argv[1], argv[2], argv[3], argv[4], argv[5],
                     (unsigned long long)(got / mb), (unsigned long long)(want / mb), (unsigned long long)(free_bytes / mb));
        return 1;
    }
    return 0;
}
"""

# (large pool MB, its free MB, its kept MB, small pool MB, its free MB)
CASES = [
    (768, 300, 768, 160, 10),    # (down to its kept blocks: only the small pool's 10 MB can come back)
    (768, 300, 768, 0, 0),       # (no small pool: as before)
    (1024, 300, 768, 160, 10),   # (8 blocks past the kept ones: 256 MB of the 300 can come back, and the small pool's 10)
    (1024, 100, 768, 160, 10),   # (less free than the blocks past the kept: all of it)
    (1024, 0, 768, 160, 64),     # (the large pool full)
    (768, 0, 768, 160, 0),       # (both full)
    (512, 200, 0, 96, 40),       # (an integrated GPU: none kept)
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    vma = (ROOT / "gpu/vk/vk_vma.cpp").read_text(encoding="utf-8")
    source = FIXTURE.replace("@USAGE@", block(vma, "bool textures_pool_usage("))
    failed = []
    with tempfile.TemporaryDirectory(prefix="textures-pool-returnable-") as tmp:
        cpp = Path(tmp) / "fixture.cpp"
        exe = Path(tmp) / ("fixture.exe" if os.name == "nt" else "fixture")
        cpp.write_text(source, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT), str(cpp), "-o", str(exe)],
                       check=True)
        for case in CASES:
            if subprocess.run([str(exe)] + [str(v) for v in case]).returncode:
                failed.append("large %d/%d free/%d kept, small %d/%d free" % case)
    if failed:
        raise SystemExit("FAIL: the textures' pools' returnable space is not each pool's own: " + "; ".join(failed))
    print("PASS: the compaction's returnable space is each textures' pool's own, the large pool's kept blocks left out "
          "(%d cases)" % len(CASES))


if __name__ == "__main__":
    main()
