"""host/zs.c hos_zs_keep writes a file only when it does not hold those bytes already; hos_zs_write always writes.

The button prompts' font and size tables (host/prompts.c: build, own_sizes, sizes) are made again at each start and come
out the same: each was written beside its file, flushed to the disk and renamed over it at every start, 1.8 MB with two
disk flushes. Checked here: a first write makes the file (it decodes to the data); the same data again leaves the file
as it was (its time unchanged, no .new beside it); other data, the same data at another size, or a file damaged since (a
byte of its data, a block's header, a byte after its last block), is written again, to its exact bytes; the same data
with a .new beside it (a write stopped before its rename) is written, which takes the .new; on POSIX, a FIFO at the file
is written over, not opened and waited on. hos_zs_write, the writer of content's merged size table and of the mod
cache's archives, which count and date what they write, writes the same data again.

Compiles host/zs.c as it is, with third_party/zstd's decoder and host/romfs.c (zs.c reads the RomFS's dictionaries
through it), beside a hos.h of the test's.

python -I -B tests/test_zs_write_same.py [--cc gcc]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compiler_command import parse_compiler  # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]
ROOT = Path(__file__).resolve().parents[1]
ZSTD = ROOT / "third_party/zstd/lib"
ZSTD_SOURCES = ["common/entropy_common.c", "common/error_private.c", "common/fse_decompress.c", "common/xxhash.c", "common/zstd_common.c",
                "decompress/huf_decompress.c", "decompress/zstd_ddict.c", "decompress/zstd_decompress.c", "decompress/zstd_decompress_block.c"]

HOS_H = r'''#pragma once
#include <stdint.h>
#include <stddef.h>
void hos_log(const char *fmt, ...);
'''

MAIN = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hos.h"
const char *hos_romfs_dir;
struct HosRomfsIndex;
struct HosRomfsIndex *hos_romfs_index;
void hos_log(const char *fmt, ...) { (void)fmt; }
int hos_zs_write(const char *path, const uint8_t *data, size_t n);
int hos_zs_keep(const char *path, const uint8_t *data, size_t n);
uint8_t *hos_zs_decode(const uint8_t *z, size_t zn, size_t *n, size_t limit);
/* main PATH SEED N [write]: N bytes of SEED's pattern written to PATH by hos_zs_keep (hos_zs_write with write), then
   read back and decoded */
int main(int argc, char **argv) {
    if (argc != 4 && argc != 5) return 2;
    const unsigned seed = (unsigned)atoi(argv[2]);
    const size_t n = (size_t)atol(argv[3]);
    uint8_t *d = malloc(n + 1);
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)(i * seed + (i >> 9));
    if (!(argc == 5 ? hos_zs_write : hos_zs_keep)(argv[1], d, n)) { fprintf(stderr, "FAIL: not written\n"); return 1; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 1;
    fseek(f, 0, SEEK_END);
    const long zn = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *z = malloc((size_t)zn + 1);
    const size_t got = fread(z, 1, (size_t)zn, f);
    fclose(f);
    size_t dn = 0;
    uint8_t *back = hos_zs_decode(z, got, &dn, n + 16);
    if (!back || dn != n || memcmp(back, d, n)) { fprintf(stderr, "FAIL: the file does not decode to the data\n"); return 1; }
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang") or "gcc")
    a = p.parse_args()
    with tempfile.TemporaryDirectory(prefix="longshot-zs-write-") as tmp:
        tmp = Path(tmp)
        inc = tmp / "host"
        inc.mkdir()
        (inc / "hos.h").write_text(HOS_H, encoding="utf-8")
        for name in ("romfs.h", "romfs.c", "romfs_index.h", "romfs_index.c", "zs.c", "sandbox_win_plan.h", "sandbox_plan.h"):
            shutil.copy(ROOT / "host" / name, inc / name)
        (tmp / "gpu/vk/compat").mkdir(parents=True)
        shutil.copy(ROOT / "gpu/vk/compat/longshot_env.h", tmp / "gpu/vk/compat/longshot_env.h")
        (tmp / "main.c").write_text(MAIN, encoding="utf-8")
        exe = tmp / ("zs_write.exe" if os.name == "nt" else "zs_write")
        command = (parse_compiler(a.cc) or [a.cc]) + ["-std=gnu11", "-O1", "-w", "-I", str(inc), "-I", str(ZSTD), "-DZSTD_DISABLE_ASM"]
        sources = [str(tmp / "main.c")] + [str(inc / n) for n in ("romfs.c", "romfs_index.c", "zs.c")] + [str(ZSTD / s) for s in ZSTD_SOURCES]
        if os.name != "nt":
            command += ["-I", str(ROOT / "host/posix"), "-D_GNU_SOURCE"]
            sources.append(str(ROOT / "host/posix/win32_posix.c"))
        built = subprocess.run(command + sources + ["-o", str(exe)] + ([] if os.name == "nt" else ["-lpthread", "-lm", "-ldl"]),
                               capture_output=True, text=True, timeout=300)
        if built.returncode:
            print(built.stdout + built.stderr)
            return 1
        rel = "cache/External.bfotf.zs"   # (relative, from tmp: the fixture's narrow argv holds any TEMP)
        out = tmp / rel
        out.parent.mkdir()
        old = 1_000_000_000   # (2001: a time no write here gives the file)

        def write(seed, n, *how, timeout=60):
            run = subprocess.run([str(exe), rel, str(seed), str(n), *how], cwd=tmp, capture_output=True, text=True, timeout=timeout)
            if run.returncode:
                raise SystemExit("FAIL: seed %d, %d bytes: %s" % (seed, n, run.stderr.strip()))
            if Path(str(out) + ".new").exists():
                raise SystemExit("FAIL: a .new left beside the file")

        def rewritten():
            return out.stat().st_mtime != old

        def aged():
            os.utime(out, (old, old))

        failed = []
        write(7, 300_000)   # (3 blocks of 128 KB, the last one short)
        aged()
        write(7, 300_000)
        if rewritten():
            failed.append("the same data was written again")
        write(7, 262_144)   # (exactly 2 blocks: the same pattern, shorter)
        if not rewritten():
            failed.append("the same pattern at another size was not written")
        aged()
        write(11, 262_144)
        if not rewritten():
            failed.append("other data was not written")
        aged()
        write(11, 262_144)
        if rewritten():
            failed.append("the same data (2 whole blocks) was written again")
        raw = bytearray(out.read_bytes())
        raw[-1] ^= 0xff   # (a byte of the data damaged since)
        out.write_bytes(bytes(raw))
        aged()
        write(11, 262_144)
        if not rewritten():
            failed.append("a damaged file was not written again")
        good = out.read_bytes()
        raw = bytearray(good)
        raw[10 + 3 + 131_072] ^= 1   # (the last block's header no longer says last: the game's decoder waits for another)
        for what, bad in (("a block header changed", bytes(raw)), ("a byte after the last block", good + b"\0")):
            out.write_bytes(bad)
            aged()
            write(11, 262_144)
            if out.read_bytes() != good:
                failed.append(what + ": not written again")
        Path(str(out) + ".new").write_bytes(b"stopped")   # (a write stopped before its rename: write() wants it gone)
        aged()
        write(11, 262_144)
        if not rewritten():
            failed.append("the same data with a .new beside it was not written")
        if hasattr(os, "mkfifo"):   # (POSIX: a FIFO at the file is written over, not opened and waited on)
            out.unlink()
            os.mkfifo(out)
            try:
                write(11, 262_144, timeout=10)
                if out.is_fifo() or out.read_bytes() != good:
                    failed.append("a FIFO at the file was not written over")
            except subprocess.TimeoutExpired:
                failed.append("a FIFO at the file held the write (10 s)")
        aged()
        write(11, 0)
        if not rewritten():
            failed.append("an empty data was not written")
        aged()
        write(11, 0)
        if rewritten():
            failed.append("the same empty data was written again")
        aged()
        write(11, 0, "write")
        if not rewritten():
            failed.append("hos_zs_write (the mod cache's, content's) did not write the same data again")
    if failed:
        print("FAIL: " + "; ".join(failed))
        return 1
    print("hos_zs_keep, hos_zs_write: each write written or left as it should")
    return 0


if __name__ == "__main__":
    sys.exit(main())
