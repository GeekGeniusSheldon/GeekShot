/* host/posix/prof.c's thread sampler walks a stack from a signal with libgcc's unwinder; a walk through bad unwind data
   (an RX 580's driver code) faulted and took the game down. 200 samples of a thread spinning in a function whose unwind
   data names a bad frame must all come back, the fault going to the handlers sampling_init registered. */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
#include <unwind.h>
typedef int32_t LONG;
typedef struct { uint32_t ExceptionCode; void *ExceptionAddress; } EXCEPTION_RECORD;
typedef struct { EXCEPTION_RECORD *ExceptionRecord; void *ContextRecord; } EXCEPTION_POINTERS;
#define EXCEPTION_ACCESS_VIOLATION 0xC0000005u
#define EXCEPTION_CONTINUE_SEARCH 0
typedef LONG (*PVECTORED_EXCEPTION_HANDLER)(EXCEPTION_POINTERS *);
static PVECTORED_EXCEPTION_HANDLER handlers[16];   /* (as host/posix/win32_posix.c's, first ones ahead) */
static int nhandlers;
void *AddVectoredExceptionHandler(unsigned first, PVECTORED_EXCEPTION_HANDLER h) {
    if (nhandlers < 16) {
        if (first) memmove(&handlers[1], &handlers[0], sizeof handlers[0] * (size_t)nhandlers), handlers[0] = h;
        else handlers[nhandlers] = h;
        nhandlers++;
    }
    return (void *)h;
}
#include "cut/prof_sampling.inc"
/* (its frame at r12, which holds 0x10: an unwinder that trusts it reads near 0) */
__asm__(".text\n.globl bad_cfi\n.type bad_cfi,@function\nbad_cfi:\n.cfi_startproc\n"
        "mov $0x10, %r12\n.cfi_def_cfa %r12, 0\n1: pause\njmp 1b\n.cfi_endproc\n.size bad_cfi,.-bad_cfi\n");
void bad_cfi(void);
static int spinner;
static void *spin(void *p) { (void)p; __atomic_store_n(&spinner, (int)syscall(SYS_gettid), __ATOMIC_RELEASE); bad_cfi(); return 0; }
static void on_fault(int sig, siginfo_t *si, void *uctx) {   /* (as win32_posix.c's on_signal) */
    (void)uctx;
    EXCEPTION_RECORD rec = {EXCEPTION_ACCESS_VIOLATION, si->si_addr};
    EXCEPTION_POINTERS ep = {&rec, 0};
    for (int i = 0; i < nhandlers; i++)
        if (handlers[i](&ep) != EXCEPTION_CONTINUE_SEARCH) return;
    signal(sig, SIG_DFL);
}
int main(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fault, sa.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigaction(SIGSEGV, &sa, 0), sigaction(SIGBUS, &sa, 0);
    sampling_init();
    pthread_t t;
    pthread_create(&t, 0, spin, 0);
    int tid;
    while (!(tid = __atomic_load_n(&spinner, __ATOMIC_ACQUIRE))) usleep(1000);
    usleep(20000);
    int got = 0;
    for (int i = 0; i < 200; i++) {   /* (as sample_one) */
        __atomic_store_n(&sample_done, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&sample_tid, tid, __ATOMIC_RELEASE);
        syscall(SYS_tgkill, getpid(), tid, SAMPLE_SIG);
        while (!__atomic_load_n(&sample_done, __ATOMIC_ACQUIRE)) usleep(50);
        got += sample_n >= 1 && sample_pcs[0];
    }
    printf("samples %d\n", got);
    return got != 200;
}
