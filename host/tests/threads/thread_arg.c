/* hos_thread.c's thread_arg: an nn::os call about the calling thread's own (current) ThreadType answers from its record,
   with no scan of every thread (GetThreadPriority(GetCurrentThread()), ~2,400 times a frame). */
#include <stdint.h>
#include <stddef.h>
#include "c_check.h"
typedef struct { uint64_t x[8]; } Ctx;
typedef struct HosThread { uint64_t guest_tt; } HosThread;
static HosThread a = {0x100}, b = {0x200};
static HosThread *cur;
static int scans, fatals;
static HosThread *hos_thread_of(uint64_t tt) { scans++; return tt == a.guest_tt ? &a : tt == b.guest_tt ? &b : NULL; }
static void hos_fatal(Ctx *c, const char *fmt, ...) { (void)c, (void)fmt; fatals++; }
#include "cut/thread_arg.inc"
int main(void) {
    cur = &a;
    CHECK(thread_arg(NULL, 0x100) == &a && scans == 0);
    CHECK(thread_arg(NULL, 0x200) == &b && scans == 1);
    a.guest_tt = 0x300;   /* (adopted the SDK's ThreadType: the current one counts) */
    CHECK(thread_arg(NULL, 0x300) == &a && scans == 1);
    CHECK(thread_arg(NULL, 0x100) == NULL && scans == 2 && fatals == 1);
    cur = NULL;   /* (a host thread) */
    CHECK(thread_arg(NULL, 0x200) == &b && scans == 3);
    return LS_DONE();
}
