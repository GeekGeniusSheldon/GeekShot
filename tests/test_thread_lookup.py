"""hos_thread_of answers a reused ThreadType with the record created last on it (host/hos_thread.c).

The regression: the lookup returned the first registry match. `threads[]` is append-ordered, but
`hos_thread_destroy` fills a hole with the last entry, so a position is not an age. With two records for
one address, append order alone makes the first match the older one; after a destroy swap the last match
is the older one. The fixture compiles the production `track`, `hos_thread_of`, `hos_thread_destroy` and
`thread_arg`, models only record creation, and runs the lookup after real registry operations.

The three mutation runs prove the check is not vacuous: first match, last match and oldest id must each
fail on the case that catches them.

python -I -B tests/test_thread_lookup.py [--cc <compiler>]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from compiler_command import compiler_command, parse_compiler   # noqa: E402
from srccut import between, block   # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]

ROOT = Path(__file__).resolve().parents[1]

PARTS = (
    ("TRACK", "static void track(HosThread *t) {"),
    ("LOOKUP", "HosThread *hos_thread_of(uint64_t guest_tt) {"),
    ("DESTROY", "void hos_thread_destroy(HosThread *t) {"),
    ("THREAD_ARG", "static HosThread *thread_arg(Ctx *c, uint64_t tt) {"),
)

FIXTURE = r'''#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int unused; } Ctx;
typedef struct HosThread {
    uint64_t guest_tt, id;
    int tag;
    void *handle, *wake;
    Ctx ctx;   /* (its guest context: hos_thread_destroy lets its setjmp slots go, host/hos_setjmp.c) */
} HosThread;
typedef struct { int unused; } SRWLOCK;

static SRWLOCK threads_lock;
static HosThread *threads[1024];
static int nthreads;
static _Thread_local HosThread *cur;
static uint64_t next_id = 0x50;
static int bad;

static void AcquireSRWLockShared(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockShared(SRWLOCK *l) { (void)l; }
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void CloseHandle(void *h) { (void)h; }
static void hos_fatal(Ctx *c, const char *fmt, ...) { (void)c, (void)fmt; }
static uintptr_t forgotten;   /* (the last context hos_setjmp_forget was given) */
static void hos_setjmp_forget(const Ctx *c) { forgotten = (uintptr_t)c; }

@TRACK@
@LOOKUP@
@DESTROY@
@THREAD_ARG@

static HosThread *create(uint64_t tt, int tag) {
    HosThread *t = calloc(1, sizeof *t);
    t->guest_tt = tt;
    t->id = ++next_id;
    t->tag = tag;
    track(t);
    return t;
}

static int index_of(const HosThread *t) {
    for (int i = 0; i < nthreads; i++) if (threads[i] == t) return i;
    return -1;
}

static void reset(void) {
    for (int i = 0; i < nthreads; i++) free(threads[i]);
    memset(threads, 0, sizeof threads);
    nthreads = 0;
    cur = NULL;
}

static void want(const char *what, const HosThread *got, const HosThread *wanted) {
    printf("%s -> id %#llx (want %#llx)\n", what, (unsigned long long)(got ? got->id : 0),
           (unsigned long long)(wanted ? wanted->id : 0));
    if (got != wanted) {
        fprintf(stderr, "FAIL: %s: got tag %d, wanted tag %d\n", what, got ? got->tag : -1,
                wanted ? wanted->tag : -1);
        bad = 1;
    }
}

int main(void) {
    /* Append order is the ordinary case: [old][new], and the first match is the old record. */
    reset();
    HosThread *old = create(0x1000, 1), *new = create(0x1000, 2);
    (void)old;
    want("creation order", hos_thread_of(0x1000), new);

    /* A distinct address still resolves to its own record, and an unknown one to no thread. */
    reset();
    HosThread *a = create(0x1000, 3), *b = create(0x2000, 4);
    want("distinct address", hos_thread_of(0x1000), a);
    want("another address", hos_thread_of(0x2000), b);
    want("unknown address", hos_thread_of(0x3000), NULL);

    /* The real destroy: [B][old][new] -> [new][old]. A last match now returns the old record. */
    reset();
    HosThread *c = create(0x2000, 5), *old2 = create(0x1000, 6), *new2 = create(0x1000, 7);
    if (index_of(c) != 0 || index_of(old2) != 1 || index_of(new2) != 2) {
        fprintf(stderr, "FAIL: fixture: the registry is not [B][old][new]\n");
        return 1;
    }
    hos_thread_destroy(c);
    if (nthreads != 2 || index_of(new2) != 0 || index_of(old2) != 1) {
        fprintf(stderr, "FAIL: fixture: the destroy did not swap the last entry into the hole\n");
        return 1;
    }
    want("destroy reorder", hos_thread_of(0x1000), new2);

    /* A destroyed address is gone; an older record for a reused address stays registered (the newest record
       is the one the address names, while the old one is still a thread the handle-based calls can find). */
    reset();
    HosThread *gone = create(0x3000, 8);
    const uintptr_t gone_ctx = (uintptr_t)&gone->ctx;
    hos_thread_destroy(gone);
    want("removed address", hos_thread_of(0x3000), NULL);
    if (forgotten != gone_ctx) {
        fprintf(stderr, "FAIL: a destroyed thread's context keeps its setjmp slots (hos_setjmp_forget)\n");
        return 1;
    }
    reset();
    HosThread *old3 = create(0x1000, 9), *new3 = create(0x1000, 10);
    if (index_of(old3) < 0) {
        fprintf(stderr, "FAIL: the older record was untracked by the lookup\n");
        return 1;
    }
    hos_thread_destroy(new3);
    want("older record after the newest is destroyed", hos_thread_of(0x1000), old3);

    /* The calling thread's own ThreadType wins over a newer record for the same address (cross-thread calls
       use the scan; a thread's own calls must not be redirected). */
    reset();
    HosThread *old4 = create(0x1000, 11), *new4 = create(0x1000, 12), *third = create(0x2000, 13);
    cur = old4;
    want("own ThreadType, old record still live", thread_arg(NULL, 0x1000), old4);
    cur = third;
    want("another thread's ThreadType", thread_arg(NULL, 0x1000), new4);
    cur = NULL;
    want("host thread's ThreadType", thread_arg(NULL, 0x1000), new4);

    if (bad) return 1;
    puts("ok");
    return 0;
}
'''


def compile_and_run(part, name, folder, cc):
    text = FIXTURE
    for key, body in part.items():
        text = text.replace("@" + key + "@", body)
    cpp = Path(folder) / (name + ".c")
    exe = Path(folder) / (name + ".exe")
    cpp.write_text(text, encoding="utf-8")
    subprocess.run([*cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                    str(cpp), "-o", str(exe)], check=True, timeout=120)
    return subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc", default="")   # (the runner passes the selected compiler; CC for a direct run)
    args = ap.parse_args()
    cc = parse_compiler(args.cc) if args.cc else compiler_command("CC", "gcc", "clang")
    source = (ROOT / "host/hos_thread.c").read_text(encoding="utf-8")
    parts = {name: block(source, marker) for name, marker in PARTS}
    lookup = parts["LOOKUP"]
    loop = between(lookup, "for (int i = 0; i < nthreads; i++)", "    ReleaseSRWLockShared(&threads_lock);")

    def mutation(body):
        return lookup.replace(loop, "for (int i = 0; i < nthreads; i++) {\n        " + body + "\n    }\n")

    mutations = {
        "first match": ("if (threads[i]->guest_tt == guest_tt) { r = threads[i]; break; }", "creation order"),
        "last match": ("if (threads[i]->guest_tt == guest_tt) r = threads[i];", "destroy reorder"),
        "oldest id": ("if (threads[i]->guest_tt == guest_tt && (!r || threads[i]->id < r->id)) r = threads[i];",
                      "creation order"),
    }

    with tempfile.TemporaryDirectory(prefix="thread-lookup-") as tmp:
        def run(name, body):
            part = dict(parts)
            part["LOOKUP"] = body
            return compile_and_run(part, name, tmp, cc)

        production = run("production", lookup)
        print(production.stdout, end="")
        if production.returncode != 0:
            print(production.stderr, end="")
            raise SystemExit("FAIL: the production lookup does not resolve a reused ThreadType to its newest record")

        for name, (body, expected) in mutations.items():
            result = run("mutation-" + name.replace(" ", "-"), mutation(body))
            if result.returncode == 0:
                raise SystemExit("FAIL: mutation %r passed: the check does not cover %s" % (name, expected))
            if "FAIL: " + expected not in result.stderr:
                raise SystemExit("FAIL: mutation %r failed for another reason:\n%s" % (name, result.stderr))
            print("mutation %s: failed as expected (%s)" % (name, expected))


if __name__ == "__main__":
    main()
