/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stddef.h>
/* First call at normal startup, never first called from a fault handler. Returns
   128 system-random bits as 32 lowercase hex digits, or "unknown" on failure.
   Cached for this process; contains no pid, time, machine or user information. */
const char *hos_report_run_id(void);

/* n bytes of the system's random generator into out (RtlGenRandom on Windows, getentropy on macOS, getrandom
   elsewhere): 1 when all were written, 0 when the system gave fewer (out is then partly written and its bytes must
   not be used). Safe from any thread. */
int hos_random_bytes(void *out, size_t n);
