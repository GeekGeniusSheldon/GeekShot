/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "hos_report_run.h"
#include <stddef.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ntsecapi.h>
#else
#include <errno.h>
#include <sched.h>
#include <sys/random.h>
#endif

int hos_random_bytes(void *out, size_t n) {
    unsigned char *p = (unsigned char *)out;
    while (n) {
#ifdef _WIN32
        const ULONG k = n > 0x40000000u ? 0x40000000u : (ULONG)n;   /* (RtlGenRandom takes a ULONG) */
        if (!RtlGenRandom(p, k)) return 0;
        p += k, n -= k;
#elif defined(__APPLE__)
        /* macOS has no getrandom. getentropy(2) returns 0 with all of a call from the kernel generator, or -1, at
           most 256 bytes a call, and Fortuna does not block (random(4)): a longer ask goes in pieces of 256. */
        const size_t k = n > 256 ? 256 : n;
        if (getentropy(p, k)) return 0;
        p += k, n -= k;
#else
        const ssize_t k = getrandom(p, n, 0);   /* (a long ask may come back short, or interrupted: go on) */
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return 0;
        p += k, n -= (size_t)k;
#endif
    }
    return 1;
}

const char *hos_report_run_id(void) {
    static char id[33] = "unknown";
    static int state; /* 0: new, 1: generating, 2: immutable */
    int expected = 0;
    if (__atomic_compare_exchange_n(&state, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        unsigned char bytes[16];
        if (hos_random_bytes(bytes, sizeof bytes)) {   /* (a failure keeps "unknown") */
            for (size_t i = 0; i < sizeof bytes; ++i) {
                id[i * 2] = "0123456789abcdef"[bytes[i] >> 4];
                id[i * 2 + 1] = "0123456789abcdef"[bytes[i] & 15];
            }
            id[32] = 0;
        }
        __atomic_store_n(&state, 2, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != 2) {
#ifdef _WIN32
            Sleep(0);
#else
            sched_yield();
#endif
        }
    }
    return id;
}
