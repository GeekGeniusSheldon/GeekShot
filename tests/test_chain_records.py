"""HOS_CHAIN's buffer holds HOS_CHAIN_RECORDS records (host/hos_chain.c), so a capture can cover a whole measured window.

Everything in hos_chain.c after its includes (the recorder, the writer, its thread and hos_chain_start) is compiled with
stubs for the HLE calls and Win32, and run on one thread: Sleep() is the test's hook, which makes <file>.go, then
records as many notes as a case asks for, then reads the file the recorder wrote. calloc is counted and can be made to
fail above a size.

- Unset: 2,097,152 records at most, as before: the note after the last one turns recording off, and the file holds
  exactly that many, in order.
- HOS_CHAIN_RECORDS=2500000 (past the default): 2,500,000 kept and recording stops exactly there; the floor (1,048,576)
  is kept too; a window that ends before the buffer is full keeps every note.
- 0, empty, a word, a number with a suffix, below the floor, over the ceiling, negative, too large for a long long:
  the default, with a log line (none for empty).
- The ceiling with no memory for it: the default size instead, logged; no memory at all: no recording, as before.
- A short write (a full disk), or the stream's error flag set (a failed flush of the header): logged as failed, not
  as written.
- A written capture frees its records, once, after the write; a note still under way when the window ends is waited
  for (a second at most), and then the records are kept, not freed under it.
- HOS_CHAIN unset: HOS_CHAIN_RECORDS is not read (getenv is counted).
- Broken variants that must fail: the writer's clamp, or the recorder's full test, left at the default size;
  HOS_CHAIN_RECORDS read before the HOS_CHAIN test; the write's count, or the stream's error flag, not checked;
  another stream's error flag checked in its place; the stop not waiting for notes under way, or its wait loop alone
  dropped; the records never freed; the recorder polling on after its write.
The fixture runs on one thread: the ordering between notes and the stop is argued in hos_chain.c (chain_writers), not
raced here.

python -I -B tests/test_chain_records.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import find  # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from profiling import chain  # noqa: E402

DEFAULT, FLOOR, CEILING = 2 << 20, 1 << 20, 32 << 20

FIXTURE = r'''
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef long LONG;
typedef long long LONG64;
typedef unsigned long DWORD;
typedef void *HANDLE;
#define WINAPI
typedef struct { uint64_t x[31]; } Ctx;
typedef struct HosThread { int id; } HosThread;
static HosThread the_thread;
static HosThread *hos_self(void) { return &the_thread; }
static const char *hos_thread_name(HosThread *t) { (void)t; return "Main Thread"; }
static Ctx *hos_ctx(void) { return NULL; }
static int64_t clock_ns;
static int64_t hos_now_ns(void) { return ++clock_ns; }
static void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("LOG: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}
static LONG64 InterlockedIncrement64(volatile LONG64 *p) { return ++*p; }
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static unsigned long long calloc_max = ~0ull;   /* (records: a request for more fails) */
static void *test_calloc(size_t n, size_t size) {
    printf("CALLOC: %llu\n", (unsigned long long)n);
    return n > calloc_max ? NULL : calloc(n, size);
}
static char *test_getenv(const char *name) {
    printf("GETENV: %s\n", name);
    return getenv(name);
}
static long long fwrite_max = -1;   /* (records: a write of more puts only this many, as on a full disk) */
static size_t test_fwrite(const void *p, size_t size, size_t n, FILE *f) {
    if (fwrite_max >= 0 && n > (size_t)fwrite_max) n = (size_t)fwrite_max;
    return fwrite(p, size, n, f);
}
static int ferror_set;   /* (the chain file's error flag reads as set, as after a failed flush; no other stream's) */
static FILE *chain_stream;   /* (the stream the writer opened for writing) */
static FILE *test_fopen(const char *name, const char *how) {
    FILE *f = fopen(name, how);
    if (strchr(how, 'w')) chain_stream = f;
    return f;
}
__attribute__((unused))   /* (main's writer never calls ferror: its code must still compile here, and fail) */
static int test_ferror(FILE *f) { return (ferror_set && f && f == chain_stream) || ferror(f); }
__attribute__((unused))   /* (main's recorder never frees its records) */
static void test_free(void *p) {
    if (p) printf("FREE\n");
    free(p);
}
static void Sleep(DWORD ms);
static HANDLE CreateThread(void *attr, size_t stack, DWORD (*fn)(void *), void *arg, DWORD flags, DWORD *id);
typedef int BOOL;
static BOOL CloseHandle(HANDLE h);
#define calloc test_calloc
#define free test_free
#define getenv test_getenv
#define fwrite test_fwrite
#define ferror test_ferror
#define fopen test_fopen
@SOURCE@
#undef calloc
#undef free
#undef getenv
#undef fwrite
#undef ferror
#undef fopen

static const char *mode, *path;
static char go[1024];
static long long fill;
static int stuck;
static int stage;

static void verify(void) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("NOFILE\n"); exit(0); }
    char line[256];
    long long n = -1;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "records %lld", &n) == 1) break;
    long long bad = -1, got = 0;
    unsigned char rec[32];
    while (fread(rec, sizeof rec, 1, f) == 1) {
        int64_t t;
        uint64_t key;
        memcpy(&t, rec, 8);
        memcpy(&key, rec + 8, 8);
        if (bad < 0 && (t != got + 1 || key != (uint64_t)got)) bad = got;
        got++;
    }
    fclose(f);
    printf("FILE: records %lld, %lld in the file, first out of order %lld\n", n, got, bad);
}

static int short_sleeps;   /* (Sleep calls other than the recorder's 100 ms poll: the stop's wait) */
static void Sleep(DWORD ms) {
    if (ms != 100) { short_sleeps++; return; }
    stage++;
    if (stage == 1) {   /* the window opens */
        FILE *g = fopen(go, "wb");
        if (g) fclose(g);
        return;
    }
    if (stage == 2) {
        printf("ON: %d\n", hos_chain_on);
        if (!strcmp(mode, "size")) exit(0);
        long long stopped = -1;
        for (long long k = 0; k < fill; k++) {
            hos_chain_note(1, (uint64_t)k, 0x10);
            if (stopped < 0 && !hos_chain_on) stopped = k;
        }
        printf("STOPPED: %lld\n", stopped);
#if @WRITERS@   /* (main's recorder has no count of notes under way) */
        if (stuck) __atomic_add_fetch(&chain_writers, 1, __ATOMIC_SEQ_CST);   /* (a note that never finishes) */
#else
        (void)stuck;
#endif
        if (hos_chain_on) remove(go);   /* (the window ends before the buffer is full) */
        return;
    }
    printf("POLLED AGAIN\n");   /* (main's recorder: it never returns) */
    remove(go);
    verify();
    exit(0);
}

__attribute__((unused))   /* (main's hos_chain_start drops the handle) */
static BOOL CloseHandle(HANDLE h) { (void)h; return 1; }

static HANDLE CreateThread(void *attr, size_t stack, DWORD (*fn)(void *), void *arg, DWORD flags, DWORD *id) {
    (void)attr; (void)stack; (void)flags; (void)id;
    printf("THREAD\n");
    fn(arg);   /* (returns when there is no memory for the records, or once they are written) */
    if (stage >= 2) {   /* (written: the file read back) */
        printf("SHORT SLEEPS: %d\n", short_sleeps);
        remove(go);
        verify();
        exit(0);
    }
    printf("THREAD RETURNED\n");
    return NULL;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    mode = argv[1];
    fill = atoll(argv[2]);
    const char *m = getenv("TEST_CALLOC_MAX");
    if (m) calloc_max = strtoull(m, NULL, 10);
    const char *w = getenv("TEST_FWRITE_MAX");
    if (w) fwrite_max = atoll(w);
    ferror_set = getenv("TEST_FERROR") != NULL;
    stuck = getenv("TEST_STUCK") != NULL;
    path = getenv("HOS_CHAIN");
    if (path) snprintf(go, sizeof go, "%s.go", path);
    hos_chain_start();
    printf("RETURNED\n");
    return 0;
}
'''

# the variants that must fail: (what is broken, the text in hos_chain.c, what it becomes)
BROKEN = [
    ("the writer's clamp left at the default size", "if (n > chain_cap) n = chain_cap;",
     "if (n > CHAIN_CAP_DEFAULT) n = CHAIN_CAP_DEFAULT;"),
    ("the recorder's full test left at the default size", "    if (i >= chain_cap) {\n",
     "    if (i >= CHAIN_CAP_DEFAULT) {\n"),
    ("HOS_CHAIN_RECORDS read before the HOS_CHAIN test",
     '    if (!path || !*path) return;\n    const char *v = getenv("HOS_CHAIN_RECORDS");',
     '    const char *v = getenv("HOS_CHAIN_RECORDS");\n    if (!path || !*path) return;'),
    ("the write's count not checked", "if (failed || !closed || put != (size_t)n) {", "if (failed || !closed) {"),
    ("the stream's error flag not checked", "const int failed = ferror(f);", "const int failed = 0 && ferror(f);"),
    ("the error flag of another stream checked", "const int failed = ferror(f);", "const int failed = ferror(stdout);"),
    ("the stop not waiting for notes under way",
     "            int waited = 0;\n"
     "            while (__atomic_load_n(&chain_writers, __ATOMIC_SEQ_CST) && waited++ < 100) Sleep(10);\n"
     "            const int quiet = __atomic_load_n(&chain_writers, __ATOMIC_SEQ_CST) == 0;",
     "            const int quiet = 1;"),
    ("the records never freed", "                free(recs);\n", ""),
    ("the stop's wait loop dropped",
     "            while (__atomic_load_n(&chain_writers, __ATOMIC_SEQ_CST) && waited++ < 100) Sleep(10);\n",
     "            (void)waited;\n"),
    ("the recorder polling on after its write", "            return 0;   /* (one recording a run) */\n", ""),
]


class Fail(Exception):
    pass


def build(cc, source, folder, name):
    c = folder / (name + ".c")
    writers = "1" if "chain_writers" in source else "0"   # (main's recorder has no count of notes under way)
    c.write_text(FIXTURE.replace("@SOURCE@", source).replace("@WRITERS@", writers), encoding="utf-8")
    exe = folder / (name + ".exe")
    r = subprocess.run([cc, "-x", "c", "-std=c11", "-D_CRT_SECURE_NO_WARNINGS", "-O1", "-Wall", "-Wextra", "-Werror",
                        str(c), "-o", str(exe)], capture_output=True, text=True, timeout=180)
    if r.returncode:
        raise SystemExit("FAIL: the fixture (%s) does not compile:\n%s%s" % (name, r.stdout, r.stderr))
    return exe


def run(exe, folder, mode, fill, records=None, chain_file="chain.bin", calloc_max=None, fwrite_max=None,
        ferror=False, stuck=False):
    env = {k: v for k, v in os.environ.items()
           if k not in ("HOS_CHAIN", "HOS_CHAIN_RECORDS", "TEST_CALLOC_MAX", "TEST_FWRITE_MAX", "TEST_FERROR",
                        "TEST_STUCK")}
    path = folder / (chain_file or "unused.bin")
    for p in (path, Path(str(path) + ".go")):
        if p.exists():
            p.unlink()
    if chain_file:   # (empty: HOS_CHAIN unset)
        env["HOS_CHAIN"] = str(path)
    if records is not None:
        env["HOS_CHAIN_RECORDS"] = records
    if calloc_max is not None:
        env["TEST_CALLOC_MAX"] = str(calloc_max)
    if fwrite_max is not None:
        env["TEST_FWRITE_MAX"] = str(fwrite_max)
    if ferror:
        env["TEST_FERROR"] = "1"
    if stuck:
        env["TEST_STUCK"] = "1"
    r = subprocess.run([str(exe), mode, str(fill)], env=env, capture_output=True, text=True, timeout=120)
    if r.returncode:
        raise Fail("the fixture exited %d:\n%s%s" % (r.returncode, r.stdout, r.stderr))
    return r.stdout, path


def expect(cond, what, out):
    if not cond:
        raise Fail("%s\n--- the fixture's output:\n%s" % (what, out))


def check_size(path, n, out):
    data = path.read_bytes()
    m = re.match(rb"HOSCHAIN1\n(?:thread [^\n]*\n)*records (\d+)\n", data)
    expect(m and int(m.group(1)) == n and len(data) - m.end() == n * 32,
           "%s: not a header naming %d records followed by exactly those records" % (path.name, n), out)


def full(exe, folder, records, cap, label):
    """A window longer than the buffer: recording stops at exactly cap records, all of them in the file in order"""
    out, path = run(exe, folder, "fill", cap + 1000, records)
    expect("STOPPED: %d\n" % cap in out, "%s: recording did not stop at exactly note %d" % (label, cap), out)
    expect("FILE: records %d, %d in the file, first out of order -1\n" % (cap, cap) in out,
           "%s: the file does not hold the first %d notes in order" % (label, cap), out)
    expect("LOG: chain: %d records of 1 threads written to %s" % (cap, path) in out,
           "%s: no written line for %d records" % (label, cap), out)
    check_size(path, cap, out)
    expect("LOG: chain: recording (%s, at most %d records)" % (path, cap) in out,
           "%s: the recording does not say %d records at most" % (label, cap), out)
    expect("POLLED AGAIN\n" not in out and "SHORT SLEEPS: 0\n" in out,
           "%s: the recorder waited with no note under way, or polled again after its write" % label, out)
    written = "LOG: chain: %d records of 1 threads written to" % cap
    expect(out.count("FREE\n") == 1 and written in out and out.index(written) < out.index("FREE\n"),
           "%s: the records are not freed once, after the write" % label, out)
    path.unlink()


def cases(exe, folder):
    # past the default (first: what the base's fixed size fails), today's size when unset, and the floor
    full(exe, folder, "2500000", 2500000, "HOS_CHAIN_RECORDS=2500000")
    full(exe, folder, None, DEFAULT, "HOS_CHAIN_RECORDS unset")
    full(exe, folder, str(FLOOR), FLOOR, "HOS_CHAIN_RECORDS=%d" % FLOOR)

    # a window that ends first: every note kept, read back by scripts/perf.py chain
    out, path = run(exe, folder, "fill", 1000, "2500000")
    expect("STOPPED: -1\n" in out and "FILE: records 1000, 1000 in the file, first out of order -1\n" in out,
           "a window that ends before the buffer is full did not keep its 1,000 notes", out)
    names, recs = chain.load(str(path))
    expect(names == {0: "Main_Thread"} and len(recs) == 1000 and recs[-1][:3] == (1000, 999, 0x10),
           "scripts/perf.py chain does not read the recording back", out)
    path.unlink()

    # values that fall back to the default, each logged (empty: silently)
    for v in ["0", "lots", "8M", "0x800000", str(FLOOR - 1), str(CEILING + 1), "-2500000", "99999999999999999999", ""]:
        out, _ = run(exe, folder, "size", 0, v)
        expect("CALLOC: %d\n" % DEFAULT in out and "at most %d records)" % DEFAULT in out and "ON: 1\n" in out,
               "HOS_CHAIN_RECORDS=%r: not the default size" % v, out)
        said = "LOG: chain: HOS_CHAIN_RECORDS=%s is not a number of records from %d to %d; %d instead" % (
            v, FLOOR, CEILING, DEFAULT) in out
        expect(said == (v != ""), "HOS_CHAIN_RECORDS=%r: the fallback is %slogged" % (v, "not " if v else ""), out)
    # spaces around a number are allowed
    out, _ = run(exe, folder, "size", 0, " 2500000 ")
    expect("CALLOC: 2500000\n" in out and "at most 2500000 records)" in out, "HOS_CHAIN_RECORDS=' 2500000 ' not kept", out)

    # the ceiling asked for with no memory for it: the default instead, logged
    out, _ = run(exe, folder, "size", 0, str(CEILING), calloc_max=4 << 20)
    expect("CALLOC: %d\nLOG: chain: no memory for %d records (HOS_CHAIN_RECORDS); %d instead\nCALLOC: %d\n" % (
        CEILING, CEILING, DEFAULT, DEFAULT) in out and "at most %d records)" % DEFAULT in out and "ON: 1\n" in out,
        "the ceiling with no memory for it: not the default size instead", out)
    # no memory at all: no recording, as before
    out, _ = run(exe, folder, "size", 0, None, calloc_max=0)
    expect("LOG: chain: no memory for the records\nTHREAD RETURNED\n" in out and "ON:" not in out,
           "no memory for the records: the recording did not give up", out)
    # a note still under way when the window ends: the stop waits for it, then writes and keeps the buffer
    out, path = run(exe, folder, "fill", 1000, "2500000", stuck=True)
    expect("LOG: chain: a note was still being written after about 1 s; the records are written as they are\n" in out
           and "LOG: chain: 1000 records of 1 threads written to" in out and "FREE\n" not in out
           and "SHORT SLEEPS: 100\n" in out,
           "a note under way at the stop: the recorder did not wait for it, or freed the records under it", out)
    path.unlink()
    # a short write (a full disk): logged as failed, never as written
    out, path = run(exe, folder, "fill", 1000, "2500000", fwrite_max=10)
    expect("LOG: chain: writing %s failed after 10 of 1000 records\n" % path in out
           and "LOG: chain: 1000 records of 1 threads written to" not in out,
           "a short write is not logged as failed", out)
    path.unlink()
    # every record written but the stream's error flag set (the header's flush failed): logged as failed too
    out, path = run(exe, folder, "fill", 1000, "2500000", ferror=True)
    expect("LOG: chain: writing %s failed after 1000 of 1000 records\n" % path in out
           and "LOG: chain: 1000 records of 1 threads written to" not in out,
           "a write with the stream's error set is not logged as failed", out)
    path.unlink()
    # HOS_CHAIN unset: no thread and HOS_CHAIN_RECORDS not read
    out, _ = run(exe, folder, "size", 0, "lots", chain_file="")
    expect(out == "GETENV: HOS_CHAIN\nRETURNED\n", "HOS_CHAIN unset: something ran or HOS_CHAIN_RECORDS was read", out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default=os.environ.get("CC") or shutil.which("clang") or shutil.which("gcc") or "cc")
    args = ap.parse_args()
    src = (ROOT / "host" / "hos_chain.c").read_text(encoding="utf-8")
    source = src[find(src, "volatile int hos_chain_on;"):]
    with tempfile.TemporaryDirectory(prefix="longshot-chain-records-") as d:
        folder = Path(d)
        try:
            cases(build(args.cc, source, folder, "real"), folder)
        except Fail as e:
            raise SystemExit("FAIL: %s" % e)
        for i, (what, old, new) in enumerate(BROKEN):
            find(source, old)
            try:
                cases(build(args.cc, source.replace(old, new), folder, "broken%d" % i), folder)
            except Fail as e:
                print("ok: the broken variant (%s) fails: %s" % (what, str(e).splitlines()[0]))
                continue
            raise SystemExit("FAIL: the broken variant (%s) passed: the check cannot see it" % what)
    print("PASS: HOS_CHAIN keeps HOS_CHAIN_RECORDS records (2,097,152 unset), stops at exactly that many, and falls "
          "back to the default for 0, words, out-of-range values and no memory; a short or failed write is logged as "
          "failed; every broken variant fails")


if __name__ == "__main__":
    main()
