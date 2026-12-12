/* host/code_warm.c's Linux pass, as it is, without the game. Memory pressure can take a page between two steps, so with
   no argument it runs itself up to three times; a wrong pass fails every run. */
#define _GNU_SOURCE
#include <sys/mman.h>
#ifndef MADV_POPULATE_READ
#define MADV_POPULATE_READ 22
#endif
/* (the pass's own madvise calls, seen as the kernel sees them: the most bytes one MADV_POPULATE_READ asked for) */
static size_t populate_asked_most;
static int seen_madvise(void *address, size_t length, int advice) {
    if (advice == MADV_POPULATE_READ && length > populate_asked_most) populate_asked_most = length;
    return madvise(address, length, advice);
}
#define madvise seen_madvise
#include "host/code_warm.c"
#undef madvise
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stdarg.h>
#include <signal.h>
#include <stddef.h>
#include <sys/prctl.h>
#include <sys/wait.h>

void hos_log(const char *fmt, ...) { (void)fmt; }

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

static int present(int fd, void *p, long page) {
    uint64_t entry = 0;
    off_t offset = (off_t)((uintptr_t)p / (uintptr_t)page * sizeof entry);
    if (pread(fd, &entry, sizeof entry, offset) != sizeof entry) return -1;
    return (int)(entry >> 63);
}

typedef struct { void *address; size_t size; } Mapping;
static void *unload(void *arg) {
    Mapping *m = (Mapping *)arg;
    for (int i = 0; i < 10000; i++) {
        munmap(m->address, m->size);
        mmap(m->address, m->size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    }
    return NULL;
}

/* What this environment lets the code do, asked of the code itself on scratch memory, so that a filter or a container
   that refuses a call (whatever its errno) leaves out what it makes impossible instead of failing correct code:
   copy_reads_here, whether the code's own copy_pages reads a page (through process_vm_readv, or memfd where given);
   madvise_works, whether madvise can set up the cases' pages (MADV_DONTNEED). */
static int copy_reads_here(long page, int memfd) {
    char *p = mmap(NULL, (size_t)page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 0;
    p[0] = 1;
    const unsigned char one = 1;
    const int reads = copy_pages((uintptr_t)p, &one, 1, page, memfd) == 1;
    munmap(p, (size_t)page);
    return reads;
}
static int madvise_works(long page) {
    char *p = mmap(NULL, (size_t)page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 0;
    p[0] = 1;
    const int works = !madvise(p, (size_t)page, MADV_DONTNEED);
    munmap(p, (size_t)page);
    return works;
}

/* Under a sandbox that refuses process_vm_readv (as the game's does), the copy reads through /proc/self/mem: a child
   process installs such a filter, then (1) unmaps a page of a 5-page run after mincore, and touch_runs must still count
   the other 4; (2) over 5 cached pages with the middle one PROT_NONE, warm_range (by runs, where the kernel has them,
   and by the copy) must count what /proc/self/mem can read: the run's call fails on the PROT_NONE page and the copy
   takes the run, so warm_range must hand the copy its descriptor. Exit 0: it held; 77: no filter could be installed
   here, or /proc/self/mem cannot be opened (skipped); else failed. */
static int sandboxed_copy(long page) {
    pid_t child = fork();
    if (child < 0) return 1;
    if (!child) {
        struct sock_filter f[] = {
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_process_vm_readv, 0, 1),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA)),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        };
        struct sock_fprog prog = {(unsigned short)(sizeof f / sizeof f[0]), f};
        if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog)) _exit(77);
        int file = memfd_create("code-warm-sandbox", 0);
        if (file < 0 || ftruncate(file, page * 5)) _exit(2);
        for (int i = 0; i < 5; i++)
            if (pwrite(file, "x", 1, (off_t)i * page) != 1) _exit(3);
        char *map = mmap(NULL, (size_t)page * 5, PROT_READ, MAP_SHARED, file, 0);
        unsigned char vec[5] = {1, 1, 1, 1, 1}, byte;   /* (all five in one run, whatever reclaim does) */
        struct iovec local = {&byte, 1}, remote = {map, 1};
        if (map == MAP_FAILED || process_vm_readv(getpid(), &local, 1, &remote, 1, 0) != -1 || errno != EPERM) _exit(4);
        if (munmap(map + 2 * (size_t)page, (size_t)page)) _exit(5);
        int memfd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
        if (memfd < 0 || !copy_reads_here(page, memfd)) _exit(77);   /* (nor /proc/self/mem here: nothing to test) */
        populate_failed = 0;
        if (touch_runs((uintptr_t)map, vec, 5, page, memfd) != 4 || populate_failed < 1) _exit(6);
        char *guarded = mmap(NULL, (size_t)page * 5, PROT_READ, MAP_SHARED, file, 0);
        if (guarded == MAP_FAILED || mprotect(guarded + 2 * (size_t)page, (size_t)page, PROT_NONE)) _exit(7);
        /* (what the copy can read of the PROT_NONE page: /proc/self/mem may read through the protection, or not) */
        const uint64_t readable = 4 + (pread(memfd, &byte, 1, (off_t)(uintptr_t)(guarded + 2 * (size_t)page)) == 1);
        for (int populate = populate_supported(); populate >= 0; populate--) {
            int held = 0;   /* (up to three tries, the pages written again first: a page reclaimed since is cached again) */
            for (int attempt = 0; attempt < 3 && !held; attempt++) {
                for (int i = 0; i < 5; i++)
                    if (pwrite(file, "x", 1, (off_t)i * page) != 1) _exit(3);
                held = warm_range((uintptr_t)guarded, (uintptr_t)guarded + (uint64_t)page * 5, page, vec, memfd,
                                  populate) == readable;
            }
            if (!held) _exit(8 + populate);
        }
        _exit(0);
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child) return 1;
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGSYS) return 77;   /* (an outer filter that kills on seccomp) */
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

/* The runs over n pages of map, against what mincore says is cached just before: the pages kept, the calls (runs cut at
   64 KB), the most bytes one call asked for (64 KB where a run is longer), no failed call, each cached page touched and
   no other. 0: it held; else the line that did not. (A page the kernel lets go between the look and the pass, as under
   swap pressure, fails it once: the caller looks again; a wrong pass fails every time) */
static int self_mem = -1;   /* (/proc/self/mem, as the thread opens it: the copy's way where process_vm_readv is refused) */
static int runs_case(char *map, int file, const unsigned char *written, int n, long page, int populate, int pagemap) {
#define RCHECK(c) do { if (!(c)) return __LINE__; } while (0)
    const uint64_t most = (64u << 10) / (uint64_t)page ? (64u << 10) / (uint64_t)page : 1;   /* (64 KB a call) */
    unsigned char cached[64], vec[64];
    RCHECK(n <= 64);
    for (int i = 0; i < n; i++)   /* (the written pages written again: a page reclaimed since is cached again) */
        if (written[i]) RCHECK(pwrite(file, "x", 1, (off_t)i * page) == 1);
    RCHECK(!madvise(map, (size_t)page * n, MADV_DONTNEED) && !mincore(map, (size_t)page * n, cached));
    uint64_t resident = 0, calls = 0, longest = 0;
    for (int i = 0; i < n;) {
        if (!(cached[i] & 1)) {
            i++;
            continue;
        }
        int e = i;
        while (e < n && (cached[e] & 1)) e++;
        const uint64_t len = (uint64_t)(e - i);
        resident += len, calls += (len + most - 1) / most, longest = len > longest ? len : longest;
        i = e;
    }
    RCHECK(longest > most);   /* (a run over the cap, whatever the folios) */
    populate_calls = populate_failed = 0, populate_asked_most = 0;
    RCHECK(warm_range((uintptr_t)map, (uintptr_t)map + (uint64_t)page * n, page, vec, self_mem, populate) == resident);
    RCHECK(populate_calls == (populate ? calls : 0u));
    RCHECK(populate_asked_most == (populate ? most * (size_t)page : 0u));   /* (no call over 64 KB; the longest cut at it) */
    RCHECK(populate_failed == 0);   /* (each call took its run: a kernel that refused them all would pass by the copy) */
    for (int i = 0; i < n; i++) RCHECK(present(pagemap, map + (size_t)i * page, page) == (cached[i] & 1));
    return 0;
#undef RCHECK
}

static int run_once(void) {
    long page = sysconf(_SC_PAGESIZE);
    CHECK(page > 0);
    int file = memfd_create("code-warm-test", 0);
    CHECK(file >= 0 && !ftruncate(file, page * 2));
    CHECK(pwrite(file, "x", 1, 0) == 1); /* first page cached; second is not */
    char *map = mmap(NULL, (size_t)page * 2, PROT_READ, MAP_SHARED, file, 0);
    CHECK(map != MAP_FAILED);
    self_mem = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    /* (where madvise cannot set up pages, a kernel without it or a filter refusing it, the thread can only copy and these
       cases cannot be made; where the code's copy reads nothing here, it rightly touches nothing, so its passes are left
       out) */
    if (!madvise_works(page)) {
        fprintf(stderr, "code_warm_pass: madvise refused or missing here: not tested\n");
        return 0;
    }
    const int copy_reads = copy_reads_here(page, self_mem);
    if (!copy_reads) fprintf(stderr, "code_warm_pass: the copy reads nothing here (both ways refused): copy left out\n");
    int pagemap = open("/proc/self/pagemap", O_RDONLY);
    CHECK(pagemap >= 0);
    unsigned char vec[2];
    CHECK(!mincore(map, (size_t)page * 2, vec));
    CHECK(vec[0] & 1);
    /* (a large shmem folio, shmem_enabled=always, can cache the unwritten page with the written one: then there is no
       uncached page to leave alone, and both are touched) */
    const int hole = !(vec[1] & 1);
    if (!hole) fprintf(stderr, "code_warm_pass: the kernel caches the unwritten page too (a large folio)\n");
    CHECK(present(pagemap, map, page) == 0 && present(pagemap, map + page, page) == 0);
    /* by runs (where this kernel has MADV_POPULATE_READ), then by the copy: the cached page touched, the other not read in */
    for (int populate = populate_supported(); populate >= !copy_reads; populate--) {
        CHECK(pwrite(file, "x", 1, 0) == 1);   /* (cached again, if reclaimed since the look) */
        CHECK(!madvise(map, (size_t)page * 2, MADV_DONTNEED));
        CHECK(present(pagemap, map, page) == 0 && present(pagemap, map + page, page) == 0);
        CHECK(warm_range((uintptr_t)map, (uintptr_t)map + (uint64_t)page * 2, page, vec, self_mem, populate) == 2u - hole);
        CHECK(present(pagemap, map, page) == 1 && present(pagemap, map + page, page) == !hole);
        CHECK(!mincore(map, (size_t)page * 2, vec) && (vec[1] & 1) == !hole);
    }
    munmap(map, (size_t)page * 2);
    close(file);

    /* 32 pages, all cached but 5 and 26: runs of 5, 20 and 5 pages, cut into calls of at most 64 KB (4 calls with 4 KB
       pages: the 20 split, 30 with 64 KB pages), each page touched, none of the two read in, by either way. (32 pages:
       one 2 MB chunk even with 64 KB pages, so no run is split at a chunk's end.) The expectations come from what mincore
       says is cached: where shmem's large folios cache the two unwritten pages too, the runs are longer, not wrong */
    unsigned char written[32];
    enum { kPages = 32 };
    file = memfd_create("code-warm-runs", 0);
    CHECK(file >= 0 && !ftruncate(file, page * kPages));
    for (int i = 0; i < kPages; i++) {
        written[i] = i != 5 && i != 26;
        if (written[i]) CHECK(pwrite(file, "x", 1, (off_t)i * page) == 1);
    }
    map = mmap(NULL, (size_t)page * kPages, PROT_READ, MAP_SHARED, file, 0);
    CHECK(map != MAP_FAILED);
    unsigned char runs_vec[kPages];
    /* (the runs must be on where the kernel is 6.10 or later and knows the advice: else the runs' checks below would be
       skipped without a word) */
    struct utsname u;
    unsigned major = 0, minor = 0;
    CHECK(!uname(&u) && sscanf(u.release, "%u.%u", &major, &minor) == 2);
    if (major > 6 || (major == 6 && minor >= 10)) CHECK(populate_supported() == !madvise(NULL, 0, MADV_POPULATE_READ));
    CHECK(populate_supported() == populate_supported_for(u.release));
    CHECK(!populate_supported_for("6.8.0-45-generic") && !populate_supported_for("6.9.0-rc4"));
    CHECK(populate_supported_for("6.10.0") == !madvise(NULL, 0, MADV_POPULATE_READ));
    /* the gate: 6.10 and later, never 6.9 (its release candidates came before the kernel's retry fix) */
    CHECK(populate_release_ok("6.10.0") && populate_release_ok("6.12.9-arch1-1") && populate_release_ok("7.2.7-valve2-2"));
    CHECK(!populate_release_ok("6.9.0-rc4") && !populate_release_ok("6.9.12") && !populate_release_ok("6.8.0-45-generic"));
    CHECK(!populate_release_ok("5.15.0-1") && !populate_release_ok("5.14") && !populate_release_ok("x"));
    /* HOS_CODE_WARM_COPY=1 turns the runs off; unset or 0 leaves them to the kernel */
    CHECK(!populate_chosen(1) && populate_chosen(0) == populate_supported());
    if (populate_supported()) fprintf(stderr, "code_warm_pass: the runs tested (Linux %s)\n", u.release);
    else fprintf(stderr, "code_warm_pass: the runs not tested: Linux %s has them off\n", u.release);
    CHECK(!mincore(map, (size_t)page * kPages, runs_vec));
    if ((runs_vec[5] & 1) || (runs_vec[26] & 1))
        fprintf(stderr, "code_warm_pass: the kernel caches the unwritten pages too (large folios): runs from mincore\n");
    for (int populate = populate_supported(); populate >= !copy_reads; populate--) {
        int line = 0;
        for (int attempt = 0; attempt < 3 && (line = runs_case(map, file, written, kPages, page, populate, pagemap));
             attempt++) {}
        if (line) fprintf(stderr, "%s:%d: runs_case (populate %d), 3 times\n", __FILE__, line, populate);
        CHECK(!line);
    }
    /* a page of a run made unreadable (EINVAL) or unmapped (ENOMEM) between mincore and the touch: the call fails, the
       run is copied, the pages around it still touched and counted. (With 64 KB pages a call is one page, so the failed
       call holds only the bad page and the copy has nothing to add: these prove the copy with smaller pages) */
    /* (these cases count what the copy reads through process_vm_readv: where it is refused here, as in some sandboxes, they
       are left to the sandboxed child below, which reads through /proc/self/mem) */
    const int pvr_ok = copy_reads_here(page, -1);
    if (!pvr_ok) fprintf(stderr, "code_warm_pass: process_vm_readv refused here: the failed runs' cases left out\n");
    if (populate_supported() && pvr_ok) {
        CHECK(!madvise(map, (size_t)page * kPages, MADV_DONTNEED));
        CHECK(!mincore(map, (size_t)page * kPages, runs_vec));
        CHECK(!mprotect(map + 2 * (size_t)page, (size_t)page, PROT_NONE));
        /* (and the runs after a failed one still taken: pages 0-4 with the bad page, 5 left out, 6-7) */
        const unsigned char hand[8] = {1, 1, 1, 1, 1, 0, 1, 1};
        populate_failed = 0;
        CHECK(touch_runs((uintptr_t)map, hand, 8, page, -1) == 6);
        CHECK(populate_failed == 1);
        CHECK(present(pagemap, map, page) == 1 && present(pagemap, map + 4 * (size_t)page, page) == 1);
        CHECK(present(pagemap, map + 6 * (size_t)page, page) == 1 && present(pagemap, map + 7 * (size_t)page, page) == 1);
        CHECK(!madvise(map + 8 * (size_t)page, (size_t)page * 8, MADV_DONTNEED));
        memset(runs_vec, 1, 5);   /* (pages 8-12 as one run, whatever reclaim does) */
        CHECK(!munmap(map + 10 * (size_t)page, (size_t)page));
        populate_failed = 0;
        CHECK(touch_runs((uintptr_t)(map + 8 * (size_t)page), runs_vec, 5, page, -1) == 4);
        CHECK(populate_failed == 1);
        CHECK(present(pagemap, map + 8 * (size_t)page, page) == 1 && present(pagemap, map + 12 * (size_t)page, page) == 1);
    }
    /* (the copy under the sandbox on every kernel: where the runs are off it is the only way) */
    const int sandbox = sandboxed_copy(page);
    if (sandbox == 77) fprintf(stderr, "code_warm_pass: the sandboxed copy not tested (no seccomp filter or /proc/self/mem here)\n");
    else CHECK(sandbox == 0);
    close(pagemap);
    munmap(map, (size_t)page * kPages);
    close(file);

    Mapping m = {mmap(NULL, (size_t)page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), (size_t)page};
    CHECK(m.address != MAP_FAILED);
    *(volatile char *)m.address = 1;
    pthread_t thread;
    CHECK(!pthread_create(&thread, NULL, unload, &m));
    for (int i = 0; i < 10000; i++)   /* (both ways: an unmap between mincore and the touch faults neither) */
        warm_range((uintptr_t)m.address, (uintptr_t)m.address + m.size, page, vec, -1, (i & 1) && populate_supported());
    CHECK(!pthread_join(thread, NULL));
    munmap(m.address, m.size);
    return 0;
}

#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    if (argc > 1) return run_once();
    char cmd[4096];
    snprintf(cmd, sizeof cmd, "\"%s\" once", argv[0]);
    for (int attempt = 0; attempt < 3; attempt++)
        if (!system(cmd)) return 0;
    return 1;
}
