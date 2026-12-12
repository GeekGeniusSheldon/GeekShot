/* HOS_WAKE_LAT's report (nn_os_sync.c wake_lat_note) prints the name a row's thread had when the row was made, not through
   a pointer to a name the thread's end may free before the 5 s report (#2544). */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "c_check.h"
typedef struct { int x; } SRWLOCK;
#define SRWLOCK_INIT {0}
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
typedef struct { char name[48]; } HosThread;
static HosThread *current;
static int64_t now;
static HosThread *hos_self(void) { return current; }
static void hos_thread_name_copy(HosThread *t, char *out, size_t cap) { snprintf(out, cap, "%s", t->name); }
static int64_t hos_now_ns(void) { return now; }
static char printed[64];   /* (the report's first argument after the format: the row's thread name) */
static void hos_log_name(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    snprintf(printed, sizeof printed, "%s", va_arg(ap, const char *));
    va_end(ap);
}
#define hos_log hos_log_name
#include "cut/wake_lat_note.inc"
#undef hos_log
int main(void) {
    HosThread a = {"alpha"}, b = {"beta"};
    current = &a, now = 1000;
    for (int i = 0; i < 101; i++) wake_lat_note(2, 1000);
    strcpy(a.name, "gone!");   /* (alpha's record freed and its memory reused) */
    current = &b, now = 1000 + 6000000000LL;   /* (past the 5 s window: beta's note prints every row) */
    wake_lat_note(2, 1000);
    CHECK(!strcmp(printed, "alpha"));
    return LS_DONE();
}
