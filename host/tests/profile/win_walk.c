/* host/mkw_glue.c's x64 stack walks (the crash report's, HOS_SAMPLE's and HOS_SAMPLE_ALL's), run case by case, each in a
   process of its own (win_walk.cpp asks for them; ported from siantm's tests/test_sampler_stack_walk.py, #1951):
   - authored functions (assembly with their own unwind data, never executed): every stop of clang's AVX return suffix
     (pops, vzeroupper, ret) gives the caller; the stops it does not cover (the body, a register-indirect jump in it, the
     add before the pops, the ret, an ordinary pop-ret epilogue, a lea rsp through r12 with its SIB byte) go to
     RtlVirtualUnwind and are right too; every stop of an ordinary frame-pointer epilogue gives the caller, on the stack
     and through the samplers' copy; a ret imm16 is not taken for a plain ret; a version 3 record and a chain into unmapped
     unwind data end the walk; a read of a no-access page inside the stack's range ends the walk instead of faulting; a
     stack pointer at the top of the address space is not on the stack;
   - a compiler-made AVX frame stepped one instruction at a time (the trap flag), every step unwound to its caller, where
     the CPU and OS have AVX (exit 77 and a line saying so where they don't);
   - the samplers' sample of a thread that adds and removes vectored handlers without pause, its stack running through
     unreadable unwind data: 400 samples within 60 s, each walk ending at a guarded fault, the thread left running; a
     control case walks it suspended, as the samplers did before, and says whether that hung (it passes either way);
   - a thread stopped in a frame larger than the samplers' copy, the copy ending between its return address and its save
     of rbx (cut_save) or under its saved rdi and return address (cut_return): the walk ends at that frame. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "cut/prof_win_walk.inc"
__asm__(
    ".text\n"
    ".globl epi_avx, epi_avx_body, epi_avx_jmp, epi_avx_add, epi_avx_pop, epi_avx_pop1, epi_avx_pop2, epi_avx_vz, epi_avx_ret\n"
    ".def epi_avx; .scl 2; .type 32; .endef\n"
    ".seh_proc epi_avx\n"
    "epi_avx:\n"
    "pushq %rbx\n.seh_pushreg %rbx\n"
    "pushq %rsi\n.seh_pushreg %rsi\n"
    "pushq %r12\n.seh_pushreg %r12\n"
    "subq $0x2000, %rsp\n.seh_stackalloc 0x2000\n"
    ".seh_endprologue\n"
    "epi_avx_body: nop\n"
    "epi_avx_jmp: jmpq *%r11\n"
    "epi_avx_add: addq $0x2000, %rsp\n"
    "epi_avx_pop: popq %r12\n"
    "epi_avx_pop1: popq %rsi\n"
    "epi_avx_pop2: popq %rbx\n"
    "epi_avx_vz: .byte 0xc5, 0xf8, 0x77\n"   /* vzeroupper */
    "epi_avx_ret: retq\n"
    ".seh_endproc\n"

    ".globl epi_r16, epi_r16_pop\n"
    ".def epi_r16; .scl 2; .type 32; .endef\n"
    ".seh_proc epi_r16\n"
    "epi_r16:\n"
    "pushq %rbx\n.seh_pushreg %rbx\n"
    "subq $0x2000, %rsp\n.seh_stackalloc 0x2000\n"
    ".seh_endprologue\n"
    "nop\n"
    "addq $0x2000, %rsp\n"
    "epi_r16_pop: popq %rbx\n"
    ".byte 0xc5, 0xf8, 0x77\n"
    "retq $16\n"
    ".seh_endproc\n"

    ".globl epi_plain, epi_plain_pop, epi_plain_ret\n"
    ".def epi_plain; .scl 2; .type 32; .endef\n"
    ".seh_proc epi_plain\n"
    "epi_plain:\n"
    "pushq %rbx\n.seh_pushreg %rbx\n"
    "subq $0x2000, %rsp\n.seh_stackalloc 0x2000\n"
    ".seh_endprologue\n"
    "nop\n"
    "addq $0x2000, %rsp\n"
    "epi_plain_pop: popq %rbx\n"
    "epi_plain_ret: retq\n"
    ".seh_endproc\n"

    ".globl epi_lea, epi_lea_lea, epi_lea_pop\n"
    ".def epi_lea; .scl 2; .type 32; .endef\n"
    ".seh_proc epi_lea\n"
    "epi_lea:\n"
    "pushq %rbp\n.seh_pushreg %rbp\n"
    "pushq %r12\n.seh_pushreg %r12\n"
    "subq $0x58, %rsp\n.seh_stackalloc 0x58\n"
    "leaq (%rsp), %r12\n.seh_setframe %r12, 0\n"
    ".seh_endprologue\n"
    "nop\n"
    "epi_lea_lea: leaq 0x58(%r12), %rsp\n"   /* (49 8d 64 24 58: a SIB byte before the displacement) */
    "epi_lea_pop: popq %r12\n"
    "popq %rbp\n"
    ".byte 0xc5, 0xf8, 0x77\n"
    "retq\n"
    ".seh_endproc\n"

    ".globl epi_fp, epi_fp_lea, epi_fp_pop, epi_fp_pop1, epi_fp_ret\n"
    ".def epi_fp; .scl 2; .type 32; .endef\n"
    ".seh_proc epi_fp\n"
    "epi_fp:\n"
    "pushq %rbp\n.seh_pushreg %rbp\n"
    "pushq %r12\n.seh_pushreg %r12\n"
    "subq $0x58, %rsp\n.seh_stackalloc 0x58\n"
    "leaq (%rsp), %r12\n.seh_setframe %r12, 0\n"
    ".seh_endprologue\n"
    "nop\n"
    "epi_fp_lea: leaq 0x58(%r12), %rsp\n"
    "epi_fp_pop: popq %r12\n"
    "epi_fp_pop1: popq %rbp\n"
    "epi_fp_ret: retq\n"
    ".seh_endproc\n"

    /* (the same frame, its epilogue a tail jump through a rip-relative slot: never run) */
    ".globl epi_fpj, epi_fpj_lea, epi_fpj_pop, epi_fpj_pop1, epi_fpj_jmp\n"
    ".def epi_fpj; .scl 2; .type 32; .endef\n"
    ".seh_proc epi_fpj\n"
    "epi_fpj:\n"
    "pushq %rbp\n.seh_pushreg %rbp\n"
    "pushq %r12\n.seh_pushreg %r12\n"
    "subq $0x58, %rsp\n.seh_stackalloc 0x58\n"
    "leaq (%rsp), %r12\n.seh_setframe %r12, 0\n"
    ".seh_endprologue\n"
    "nop\n"
    "epi_fpj_lea: leaq 0x58(%r12), %rsp\n"
    "epi_fpj_pop: popq %r12\n"
    "epi_fpj_pop1: popq %rbp\n"
    "epi_fpj_jmp: jmpq *epi_fpj_slot(%rip)\n"
    ".seh_endproc\n"
    ".data\n"
    "epi_fpj_slot: .quad 0\n"
    ".text\n"

    /* (again, its epilogue a direct jump out of the function: never run) */
    ".globl epi_fpd, epi_fpd_lea, epi_fpd_pop, epi_fpd_pop1, epi_fpd_jmp\n"
    ".def epi_fpd; .scl 2; .type 32; .endef\n"
    ".seh_proc epi_fpd\n"
    "epi_fpd:\n"
    "pushq %rbp\n.seh_pushreg %rbp\n"
    "pushq %r12\n.seh_pushreg %r12\n"
    "subq $0x58, %rsp\n.seh_stackalloc 0x58\n"
    "leaq (%rsp), %r12\n.seh_setframe %r12, 0\n"
    ".seh_endprologue\n"
    "nop\n"
    "epi_fpd_lea: leaq 0x58(%r12), %rsp\n"
    "epi_fpd_pop: popq %r12\n"
    "epi_fpd_pop1: popq %rbp\n"
    "epi_fpd_jmp: jmp epi_fp\n"
    ".seh_endproc\n"

    /* (a frame an exception's dispatch pushes: the interrupted rip, cs, rflags, rsp and ss, UWOP_PUSH_MACHFRAME) */
    ".globl epi_mf, epi_mf_body\n"
    ".def epi_mf; .scl 2; .type 32; .endef\n"
    ".seh_proc epi_mf\n"
    "epi_mf:\n"
    ".seh_pushframe\n"
    ".seh_endprologue\n"
    "nop\n"
    "epi_mf_body: nop\n"
    "retq\n"
    ".seh_endproc\n"

    /* (run by a thread of their own, each spinning in its body once it has set cut_ready; laid out for a 128 KiB copy taken
       from the stack pointer: cut_save's return address ends 8 bytes under the copy's end and its rbx is saved at the end, in
       its caller's home space; cut_ret's saved rdi is at the copy's end, its return address above it) */
    ".globl cut_save, cut_save_spin\n"
    ".def cut_save; .scl 2; .type 32; .endef\n"
    ".seh_proc cut_save\n"
    "cut_save:\n"
    "movq %rbx, 16(%rsp)\n"
    "pushq %rdi\n.seh_pushreg %rdi\n"
    "subq $0x1ffe8, %rsp\n.seh_stackalloc 0x1ffe8\n"
    ".seh_savereg %rbx, 0x20000\n"
    ".seh_endprologue\n"
    "movl $1, cut_ready(%rip)\n"
    "cut_save_spin: pause\njmp cut_save_spin\n"
    ".seh_endproc\n"
    ".globl cut_ret, cut_ret_spin\n"
    ".def cut_ret; .scl 2; .type 32; .endef\n"
    ".seh_proc cut_ret\n"
    "cut_ret:\n"
    "pushq %rdi\n.seh_pushreg %rdi\n"
    "subq $0x20000, %rsp\n.seh_stackalloc 0x20000\n"
    ".seh_endprologue\n"
    "movl $1, cut_ready(%rip)\n"
    "cut_ret_spin: pause\njmp cut_ret_spin\n"
    ".seh_endproc\n"

    /* (by hand: a version 3 record, and a chained record whose parent's unwind data is far outside the image) */
    ".globl odd_v3, odd_chain\n"
    "odd_v3: nop\nnop\nnop\nretq\n"
    "odd_v3_end:\n"
    "odd_chain: nop\nnop\nnop\nretq\n"
    "odd_chain_end:\n"
    /* (a thread's outermost frame of ours, its unwind data the same unreadable chain: every walk through it faults) */
    ".globl bad_loop\n"
    "bad_loop: subq $40, %rsp\n"
    "call spin_vectored\n"
    "int3\n"
    "bad_loop_end:\n"
    ".section .xdata,\"dr\"\n"
    ".p2align 2\n"
    "odd_v3_info: .byte 3, 0, 0, 0, 0, 0, 0, 0\n"
    "odd_chain_info: .byte 0x21, 0, 0, 0\n"
    ".long 0x10, 0x20, 0x7ff00000\n"
    ".section .pdata,\"dr\"\n"
    ".p2align 2\n"
    ".rva odd_v3\n.rva odd_v3_end\n.rva odd_v3_info\n"
    ".rva odd_chain\n.rva odd_chain_end\n.rva odd_chain_info\n"
    ".rva bad_loop\n.rva bad_loop_end\n.rva odd_chain_info\n"
    ".text\n");
extern const char epi_avx_body[], epi_avx_jmp[], epi_avx_add[], epi_avx_pop[], epi_avx_pop1[], epi_avx_pop2[],
    epi_avx_vz[], epi_avx_ret[], epi_r16_pop[], epi_plain_pop[], epi_plain_ret[], epi_lea_lea[], epi_lea_pop[], epi_fp_lea[],
    epi_fp_pop[], epi_fp_pop1[], epi_fp_ret[], epi_fpj_lea[], epi_fpj_pop[], epi_fpj_pop1[], epi_fpj_jmp[], epi_fpd_lea[], epi_fpd_pop[], epi_fpd_pop1[], epi_fpd_jmp[],
    epi_mf_body[], odd_v3[], odd_chain[], cut_save_spin[], cut_ret_spin[];
volatile LONG cut_ready;
void cut_save(void);
void cut_ret(void);
void bad_loop(void);
void spin_vectored(void);
#include <cpuid.h>
#define RET 0x140001234ull
enum { PAGE = 4096, PAGES = 17 };
static BYTE *mem;
static StackRange s;
static int failed;
static void check(int ok, const char *what) {
    if (!ok) { printf("FAIL: %s\n", what); failed = 1; }
}
static void put(uint64_t at, uint64_t v) { *(uint64_t *)at = v; }
static CONTEXT at(const char *pc, uint64_t rsp) {
    CONTEXT c;
    memset(&c, 0, sizeof c);
    c.Rip = (DWORD64)(uintptr_t)pc, c.Rsp = rsp;
    c.Rbx = 0xb0, c.Rsi = 0x50, c.Rbp = 0xb9, c.R12 = 0x12, c.R11 = 0x11;
    return c;
}
/* epi_avx's frame with its top 8 bytes below s.hi: r12, rsi, rbx, the return address at the end; its locals below */
static uint64_t avx_frame_at(uint64_t top) {
    put(top - 32, 0x3333), put(top - 24, 0x2222), put(top - 16, 0x1111), put(top - 8, RET);
    return top - 32 - 0x2000;
}
static void caller(const CONTEXT *c, int got, uint64_t rsp, const char *what) {
    char m[160];
    snprintf(m, sizeof m, "%s: step %d, rip %#llx, rsp %#llx (want %#llx), rbx %#llx rsi %#llx r12 %#llx", what, got,
             (unsigned long long)c->Rip, (unsigned long long)c->Rsp, (unsigned long long)rsp,
             (unsigned long long)c->Rbx, (unsigned long long)c->Rsi, (unsigned long long)c->R12);
    check(got == 1 && c->Rip == RET && c->Rsp == rsp && c->Rbx == 0x1111 && c->Rsi == 0x2222 && c->R12 == 0x3333, m);
}
/* the samplers' step on a copy: the stack from c->Rsp to s.hi copied as sample_stack takes it, then copy_step on it */
static BYTE snap[PAGES * PAGE];
static int snapshot_step(CONTEXT *c) {
    const uint64_t n = s.hi - c->Rsp;
    memcpy(snap, (const void *)(uintptr_t)c->Rsp, n);
    const StackRange r = {(uint64_t)(uintptr_t)snap, (uint64_t)(uintptr_t)snap + n};
    return copy_step(c, c->Rsp, r);
}

static int authored(const char *name) {
    const uint64_t top = s.hi - 8;
    CONTEXT c;
    int got;
    if (!strcmp(name, "avx_suffix")) {   /* (each stop of pops, vzeroupper, ret: run here) */
        const char *pcs[] = {epi_avx_pop, epi_avx_pop1, epi_avx_pop2, epi_avx_vz};
        for (int i = 0; i < 4; i++) {
            avx_frame_at(top);
            c = at(pcs[i], top - 32 + 8 * (uint64_t)(i < 3 ? i : 3));
            if (i > 0) c.R12 = 0x3333;
            if (i > 1) c.Rsi = 0x2222;
            if (i > 2) c.Rbx = 0x1111;
            got = unwind_step(&c, s);
            caller(&c, got, top, i < 3 ? "a stop on the AVX suffix's pops" : "a stop on its vzeroupper");
        }
    } else if (!strcmp(name, "avx_native")) {   /* (the stops the suffix leaves to RtlVirtualUnwind) */
        const char *pcs[] = {epi_avx_body, epi_avx_jmp, epi_avx_add};
        const char *what[] = {"the body", "a jmp r11 in the body (no epilogue)", "the add before the pops"};
        for (int i = 0; i < 3; i++) {
            c = at(pcs[i], avx_frame_at(top));
            got = unwind_step(&c, s);
            caller(&c, got, top, what[i]);
        }
        put(top - 8, RET);
        c = at(epi_avx_ret, top - 8);
        c.Rbx = 0x1111, c.Rsi = 0x2222, c.R12 = 0x3333;
        got = unwind_step(&c, s);
        caller(&c, got, top, "the ret");
    } else if (!strcmp(name, "plain_return")) {   /* (an ordinary epilogue, which Windows knows: left to it) */
        put(top - 16, 0x1111), put(top - 8, RET);
        c = at(epi_plain_pop, top - 16);
        c.Rsi = 0x2222, c.R12 = 0x3333;
        got = unwind_step(&c, s);
        caller(&c, got, top, "pop rbx; ret");
        c = at(epi_plain_ret, top - 8);
        c.Rbx = 0x1111, c.Rsi = 0x2222, c.R12 = 0x3333;
        got = unwind_step(&c, s);
        caller(&c, got, top, "the ordinary ret");
    } else if (!strcmp(name, "ret_imm16")) {   /* (pop rbx, vzeroupper, ret 16: not run as a plain ret) */
        put(top - 32, 0x1111), put(top - 24, RET);
        c = at(epi_r16_pop, top - 32);
        got = unwind_step(&c, s);
        char m[120];
        snprintf(m, sizeof m, "ret 16: step %d, rsp %#llx, want the walk ended or rsp %#llx", got,
                 (unsigned long long)c.Rsp, (unsigned long long)top);
        check(!got || (c.Rip == RET && c.Rsp == top && c.Rbx == 0x1111), m);
    } else if (!strcmp(name, "lea_sib")) {   /* (lea rsp, [r12 + 0x58]: native; then its pops: run here) */
        const uint64_t f = top - 24 - 0x58;
        put(top - 24, 0x3333), put(top - 16, 0xbbbb), put(top - 8, RET);
        c = at(epi_lea_lea, f);
        c.R12 = f, c.Rbx = 0x1111, c.Rsi = 0x2222;
        got = unwind_step(&c, s);
        caller(&c, got, top, "lea rsp, [r12 + 0x58]");
        check(c.Rbp == 0xbbbb, "lea rsp, [r12 + 0x58]: rbp not restored");
        c = at(epi_lea_pop, top - 24);
        c.Rbx = 0x1111, c.Rsi = 0x2222;
        got = unwind_step(&c, s);
        caller(&c, got, top, "pop r12 after the lea");
        check(c.Rbp == 0xbbbb, "pop r12 after the lea: rbp not restored");
    } else if (!strcmp(name, "fp_epilogue") || !strcmp(name, "fp_tail_jump") || !strcmp(name, "fp_tail_direct")) {
        /* (lea rsp, [r12 + 0x58]; pop r12; pop rbp; ret: an ordinary epilogue, which Windows knows. At its pops and its ret
           it reads only their slots and the return address: r12, below the stack pointer after the lea or already the
           caller's, is not read. At the lea it takes the SIB byte (0x24) for the displacement and the 0x58 after it for a pop
           rax, a wrong epilogue. On the stack and in the samplers' copy, whose registers below its start stay as they are) */
        const uint64_t f = top - 24 - 0x58;
        /* (fp_tail_jump: the same epilogue ending in jmp [rip + disp32], which Windows also takes for an epilogue's end) */
        /* (fp_tail_direct: ending in a direct jmp out of the function, which Windows takes too) */
        const int tail = !strcmp(name, "fp_tail_jump"), direct = !strcmp(name, "fp_tail_direct");
        const char *pcs[] = {tail ? epi_fpj_lea : direct ? epi_fpd_lea : epi_fp_lea, tail ? epi_fpj_pop : direct ? epi_fpd_pop : epi_fp_pop,
                             tail ? epi_fpj_pop1 : direct ? epi_fpd_pop1 : epi_fp_pop1, tail ? epi_fpj_jmp : direct ? epi_fpd_jmp : epi_fp_ret};
        const char *what[] = {"lea rsp, [r12 + 0x58]", "pop r12 after the lea", "pop rbp",
                              tail ? "the tail jump" : direct ? "the direct jump" : "the ret"};
        const uint64_t rsps[] = {f, top - 24, top - 16, top - 8};
        for (int copied = 0; copied < 2; copied++)
            for (int i = 0; i < 4; i++) {
                char m[80];
                put(top - 24, 0x3333), put(top - 16, 0xbbbb), put(top - 8, RET);
                c = at(pcs[i], rsps[i]);
                c.Rbx = 0x1111, c.Rsi = 0x2222, c.R12 = i < 2 ? f : 0x3333;
                if (i == 3) c.Rbp = 0xbbbb;
                got = copied ? snapshot_step(&c) : unwind_step(&c, s);
                snprintf(m, sizeof m, "%s (%s)", what[i], copied ? "the samplers' copy" : "the stack");
                caller(&c, got, top, m);
                check(c.Rbp == 0xbbbb, "an ordinary frame-pointer epilogue: rbp not restored");
            }
    } else if (!strcmp(name, "machine_frame")) {
        /* (stopped in a function whose record pushes a machine frame: the interrupted rip and rsp are read from it, that
           rsp an address of the thread's stack; through the samplers' copy, the copy's address for it) */
        const uint64_t f = top - 0x200, back = top - 0x80;
        for (int copied = 0; copied < 2; copied++) {
            char m[160];
            put(f, RET), put(f + 8, 0x33), put(f + 16, 0x202), put(f + 24, back), put(f + 32, 0x2b);
            c = at(epi_mf_body, f);
            got = copied ? snapshot_step(&c) : unwind_step(&c, s);
            snprintf(m, sizeof m, "a machine frame (%s): step %d, rip %#llx, rsp %#llx (want %#llx)",
                     copied ? "the samplers' copy" : "the stack", got, (unsigned long long)c.Rip, (unsigned long long)c.Rsp,
                     (unsigned long long)back);
            check(got == 1 && c.Rip == RET && c.Rsp == back, m);
        }
    } else if (!strcmp(name, "version3") || !strcmp(name, "bad_chain")) {
        const int v3 = !strcmp(name, "version3");
        DWORD64 image = 0;
        put(top - 8, RET);
        c = at(v3 ? odd_v3 : odd_chain, top - 8);
        check(RtlLookupFunctionEntry(c.Rip, &image, NULL) != NULL, "the hand-made .pdata entry is not found");
        check(!unwind_step(&c, s), v3 ? "a version 3 record did not end the walk"
                                      : "a chain into unmapped unwind data did not end the walk");
    } else if (!strcmp(name, "no_access_suffix") || !strcmp(name, "no_access_body")) {
        /* (a no-access page inside the stack's range, under the frame's saves: the read faults; the walk ends there) */
        const uint64_t mid = (uint64_t)(uintptr_t)mem + 8 * PAGE;
        DWORD old;
        const int body = !strcmp(name, "no_access_body");
        c = body ? at(epi_avx_body, mid + 64 - 0x2000) : at(epi_avx_pop, mid + 64);
        check(VirtualProtect((void *)(uintptr_t)mid, PAGE, PAGE_NOACCESS, &old) != 0, "VirtualProtect failed");
        check(!unwind_step(&c, s), body ? "a body's saves in a no-access page did not end the walk"
                                         : "the suffix's pops in a no-access page did not end the walk");
    } else if (!strcmp(name, "wrap")) {
        check(!on_stack(s, UINT64_MAX - 7), "on_stack takes UINT64_MAX - 7 (p + 8 wraps)");
        c = at(epi_avx_body, UINT64_MAX - 7);
        check(!unwind_step(&c, s), "a stack pointer of UINT64_MAX - 7 was unwound");
    } else {
        printf("FAIL: no case %s\n", name);
        return 2;
    }
    return failed;
}
typedef StackCopy Copy;
#define COPY_OPEN(k) stack_copy_open(&(k))
#define SAMPLE(th, pcs, max, k) sample_stack(th, pcs, max, &(k), NULL)
typedef double v4 __attribute__((vector_size(32)));
__attribute__((noinline, target("avx"))) double avx_frame(const double *a, int n) {
    volatile double scratch[320];
    v4 sum = {0, 0, 0, 0};
    for (int i = 0; i + 4 <= n; i += 4) {
        v4 x;
        memcpy(&x, a + i, sizeof x);
        sum += x;
    }
    scratch[n & 255] = sum[0] + sum[3];
    __asm__ volatile("xorl %%ebx, %%ebx\n\txorl %%esi, %%esi\n\txorl %%edi, %%edi\n\txorl %%r12d, %%r12d\n\t"
                     "xorl %%r13d, %%r13d\n\txorl %%r14d, %%r14d\n\txorl %%r15d, %%r15d"
                     ::: "rbx", "rsi", "rdi", "r12", "r13", "r14", "r15");
    return scratch[n & 255];
}
static int have_avx(void) {   /* (the CPU's AVX and the OS saving the ymm registers: XGETBV's bits 1 and 2) */
    unsigned a, b, cx, d;
    if (!__get_cpuid(1, &a, &b, &cx, &d) || !(cx & 1u << 27) || !(cx & 1u << 28)) return 0;
    unsigned lo, hi;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    (void)hi;
    return (lo & 6) == 6;
}
static uint64_t begin, end, want_rip, want_rsp;
static int inside, steps, bad, total, pops_seen, vzero_seen;
static uint64_t bad_at;
static DWORD64 saved[8];
static DWORD64 *saves(CONTEXT *c, int i) {   /* rbx, rbp, rsi, rdi, r12-r15 */
    DWORD64 *r[8] = {&c->Rbx, &c->Rbp, &c->Rsi, &c->Rdi, &c->R12, &c->R13, &c->R14, &c->R15};
    return r[i];
}
static LONG CALLBACK on_step(EXCEPTION_POINTERS *e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT *c = e->ContextRecord;
    if (!inside && c->Rip == begin) {
        inside = 1;
        want_rip = *(const uint64_t *)c->Rsp;
        want_rsp = c->Rsp + 8;
        for (int i = 0; i < 8; i++) saved[i] = *saves(c, i), *saves(c, i) = 0x5a5a0000 + i;
    }
    if (inside && c->Rip >= begin && c->Rip < end) {
        CONTEXT u = *c;
        int ok = unwind_step(&u, own_stack()) && u.Rip == want_rip && u.Rsp == want_rsp;
        for (int i = 0; i < 8; i++) ok = ok && *saves(&u, i) == 0x5a5a0000 + (DWORD64)i;
        steps++;
        if (!ok && !bad++) bad_at = c->Rip - begin;
        const BYTE *b = (const BYTE *)c->Rip;
        pops_seen += (b[0] & 0xf8) == 0x58 || ((b[0] & 0xf0) == 0x40 && (b[1] & 0xf8) == 0x58);
        vzero_seen += b[0] == 0xc5 && b[1] == 0xf8 && b[2] == 0x77;
    }
    if ((inside && c->Rip == want_rip) || ++total > 200000) {
        if (inside && c->Rip == want_rip)
            for (int i = 0; i < 8; i++) *saves(c, i) = saved[i];
        c->EFlags &= ~0x100u;
    } else {
        c->EFlags |= 0x100u;
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}
static DWORD WINAPI run(void *p) {
    (void)p;
    double a[16];
    for (int i = 0; i < 16; i++) a[i] = i;
    __asm__ volatile("pushfq\n\torq $0x100, (%%rsp)\n\tpopfq" ::: "memory", "cc");
    const double r = avx_frame(a, 16);
    if (r != 24 + 36) return 10;
    if (!inside || steps < 20) return 11;
    if (bad) {
        fprintf(stdout, "FAIL: %d of %d steps unwound wrong, the first at avx_frame+%#llx\n", bad, steps,
                (unsigned long long)bad_at);
        return 12;
    }
    if (!pops_seen || !vzero_seen) return 13;
    return 0;
}
static int stepped(void) {
    if (!have_avx()) {
        printf("skip avx_steps: this CPU or OS has no AVX\n");
        return 77;
    }
    DWORD64 base = 0;
    PRUNTIME_FUNCTION f = RtlLookupFunctionEntry((DWORD64)(uintptr_t)avx_frame, &base, NULL);
    if (!f) return 20;
    begin = base + f->BeginAddress, end = base + f->EndAddress;
    PVOID h = AddVectoredExceptionHandler(1, on_step);
    if (!h) { printf("FAIL: AddVectoredExceptionHandler: %lu\n", GetLastError()); return 21; }
    HANDLE t = CreateThread(NULL, 0, run, NULL, 0, NULL);
    if (!t) { printf("FAIL: CreateThread: %lu\n", GetLastError()); RemoveVectoredExceptionHandler(h); return 22; }
    DWORD code = 99;
    const DWORD w = WaitForSingleObject(t, 120000);
    const BOOL got = w == WAIT_OBJECT_0 && GetExitCodeThread(t, &code);
    CloseHandle(t);
    RemoveVectoredExceptionHandler(h);
    if (w != WAIT_OBJECT_0) { printf("FAIL: the stepped thread did not end (wait %lu)\n", w); return 23; }
    if (!got) { printf("FAIL: GetExitCodeThread: %lu\n", GetLastError()); return 24; }
    if (!code) printf("%d steps of avx_frame unwound to its caller (%d of them pops, %d the vzeroupper)\n", steps,
                      pops_seen, vzero_seen);
    return (int)code;
}

/* (the samplers before #1951's second fix: the walk made while th is suspended) */
static int walk_suspended(HANDLE th, uint64_t *pcs, int max) {
    if (SuspendThread(th) == (DWORD)-1) return -1;
    CONTEXT c;
    memset(&c, 0, sizeof c);
    c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    int k = 0;
    if (GetThreadContext(th, &c)) {
        const StackRange st = thread_stack(th);
        while (k < max && c.Rip) {
            pcs[k++] = c.Rip;
            if (k == max || !unwind_step(&c, st)) break;
        }
    }
    ResumeThread(th);
    return k;
}
static LONG CALLBACK pass_on(EXCEPTION_POINTERS *e) { (void)e; return EXCEPTION_CONTINUE_SEARCH; }
static volatile LONG spins, sampled;
void spin_vectored(void) {   /* (called by bad_loop: a vectored handler added and removed again and again) */
    for (;;) {
        PVOID h = AddVectoredExceptionHandler(0, pass_on);
        if (h) RemoveVectoredExceptionHandler(h);
        InterlockedIncrement(&spins);
    }
}
static DWORD WINAPI spinner(void *p) { (void)p; bad_loop(); return 0; }
static HANDLE spun;
enum { LOCK_SAMPLES = 400 };
static volatile LONG lock_faults;     /* (the sampler thread's read faults, each one a step walk_fault ended) */
static volatile DWORD lock_sampler_id;
static LONG CALLBACK count_fault(EXCEPTION_POINTERS *e) {   /* (ahead of walk_fault, passes every exception on) */
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && GetCurrentThreadId() == lock_sampler_id)
        InterlockedIncrement(&lock_faults);
    return EXCEPTION_CONTINUE_SEARCH;
}
static void lock_faults_on(int control) { if (!control) AddVectoredExceptionHandler(1, count_fault); }
static DWORD WINAPI lock_sampler(void *p) {
    lock_sampler_id = GetCurrentThreadId();
    Copy copy;
    if (!COPY_OPEN(copy)) return 3;
    for (int i = 0; i < LOCK_SAMPLES; i++) {
        uint64_t pcs[48];
        const int n = p ? walk_suspended(spun, pcs, 48) : SAMPLE(spun, pcs, 48, copy);
        if (n < 1) return 2;
        InterlockedIncrement(&sampled);
        Sleep(0);
    }
    return 0;
}
static void say(const char *text) {   /* (no heap: the suspended thread may hold its lock) */
    DWORD w;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, (DWORD)strlen(text), &w, NULL);
}
static int lock_case(int control) {
    char m[200];
    lock_faults_on(control);
    spun = CreateThread(NULL, 0, spinner, NULL, 0, NULL);
    if (!spun) { printf("FAIL: CreateThread: %lu\n", GetLastError()); return 1; }
    Sleep(50);
    HANDLE t = CreateThread(NULL, 0, lock_sampler, control ? (void *)1 : NULL, 0, NULL);
    if (!t) { printf("FAIL: CreateThread: %lu\n", GetLastError()); return 1; }
    const DWORD w = WaitForSingleObject(t, 60000);
    if (w != WAIT_OBJECT_0) {
        snprintf(m, sizeof m, control ? "control: the walk made with the thread suspended hung after %ld of %d samples\n"
                                      : "FAIL: the sampler hung after %ld of %d samples, the thread left suspended\n",
                 (long)sampled, LOCK_SAMPLES);
        say(m);
        TerminateProcess(GetCurrentProcess(), control ? 0 : 1);
    }
    DWORD code = 99;
    const BOOL got = GetExitCodeThread(t, &code);
    CloseHandle(t);
    const LONG before = spins;
    Sleep(200);
    const LONG after = spins;
    if (control) {
        snprintf(m, sizeof m, "control: the walk made with the thread suspended did not hang in %d samples\n", LOCK_SAMPLES);
        say(m);
        return 0;
    }
    if (!got || code) { printf("FAIL: a sample of the spinning thread failed (%lu)\n", got ? code : GetLastError()); return 1; }
    if (after == before) { printf("FAIL: the sampled thread does not run after the samples\n"); return 1; }
    if (!lock_faults) { printf("FAIL: no walk of the spinning thread reached a guarded fault\n"); return 1; }
    printf("%d samples of a thread adding and removing vectored handlers, each walk through unreadable unwind data\n",
           LOCK_SAMPLES);
    return 0;
}
/* (a thread stopped in cut_save or cut_ret, sampled: the walk ends at that frame, whose save or return address is past
   the copy) */
/* (a thread whose stack has a no-access page between its two frames' and its caller's: a read of the copy's span fails
   there, so the pages under it are copied one at a time, and the walk keeps both frames under the gap and ends at it) */
static volatile LONG gap_ready, gap_done;
static volatile char *volatile gap_buf;
static volatile int gap_sink;
__attribute__((noinline)) static void gap_inner(void) {
    volatile int spin[4];
    spin[0] = 0;
    gap_ready = 1;
    while (!gap_done) spin[0]++;
}
__attribute__((noinline)) static void gap_outer(void) {
    volatile char buf[3 * PAGE];
    buf[0] = 1;
    gap_buf = buf;
    gap_inner();
    gap_sink = buf[0];
}
static DWORD WINAPI gap_thread(void *p) { (void)p; gap_outer(); return 0; }
static int gap_case(void) {
    Copy copy;
    if (!COPY_OPEN(copy)) { printf("FAIL: no buffer for the copy: %lu\n", GetLastError()); return 1; }
    HANDLE t = CreateThread(NULL, 1 << 20, gap_thread, NULL, 0, NULL);   /* (1 MiB committed: no probes) */
    if (!t) { printf("FAIL: CreateThread: %lu\n", GetLastError()); return 1; }
    for (int i = 0; i < 10000 && !gap_ready; i++) Sleep(1);
    if (!gap_ready) { printf("FAIL: gap_read: the thread did not reach its frame\n"); return 1; }
    const uintptr_t page = ((uintptr_t)gap_buf + PAGE - 1) & ~(uintptr_t)(PAGE - 1);   /* (a page inside gap_outer's buf) */
    DWORD old;
    if (!VirtualProtect((void *)page, PAGE, PAGE_NOACCESS, &old)) { printf("FAIL: VirtualProtect: %lu\n", GetLastError()); return 1; }
    uint64_t pcs[8];
    const int n = SAMPLE(t, pcs, 8, copy);
    const uint64_t outer = (uint64_t)(uintptr_t)gap_outer;
    if (n != 2 || pcs[1] - outer >= 0x200) {
        printf("FAIL: gap_read: %d frames, the second %#llx (want 2, the second in gap_outer at %#llx: the frames under the "
               "no-access page kept, the walk ended at it)\n", n, (unsigned long long)(n > 1 ? pcs[1] : 0),
               (unsigned long long)outer);
        return 1;
    }
    printf("ok gap_read\n");
    return 0;
}
_Static_assert(SAMPLE_COPY == 0x20000, "cut_save and cut_ret are laid out for a 128 KiB copy");
static DWORD WINAPI cut_thread(void *p) {
    if (p) cut_ret();
    else cut_save();
    return 0;
}
static int cut_case(int ret) {
    const char *const name = ret ? "cut_return" : "cut_save";
    Copy copy;
    if (!COPY_OPEN(copy)) { printf("FAIL: no buffer for the copy: %lu\n", GetLastError()); return 1; }
    HANDLE t = CreateThread(NULL, 1 << 20, cut_thread, ret ? (void *)1 : NULL, 0, NULL);   /* (1 MiB committed: no probes) */
    if (!t) { printf("FAIL: CreateThread: %lu\n", GetLastError()); return 1; }
    for (int i = 0; i < 10000 && !cut_ready; i++) Sleep(1);
    if (!cut_ready) { printf("FAIL: %s: the thread did not reach its frame\n", name); return 1; }
    uint64_t pcs[8];
    const int n = SAMPLE(t, pcs, 8, copy);
    const uint64_t spin = (uint64_t)(uintptr_t)(ret ? cut_ret_spin : cut_save_spin);
    if (n != 1 || pcs[0] - spin >= 4) {
        printf("FAIL: %s: %d frames, the first %#llx, the second %#llx (want 1, in the spin at %#llx: the walk ends at the "
               "frame the copy cuts)\n", name, n, (unsigned long long)(n > 0 ? pcs[0] : 0),
               (unsigned long long)(n > 1 ? pcs[1] : 0), (unsigned long long)spin);
        return 1;
    }
    printf("ok %s\n", name);
    return 0;
}

int walk_case(const char *name) {
    char *argv[2] = {"", (char *)name};
    walk_init();
    if (!strcmp(argv[1], "avx_steps")) return stepped();
    if (!strcmp(argv[1], "sampler_lock") || !strcmp(argv[1], "suspended_walk_control"))
        return lock_case(!strcmp(argv[1], "suspended_walk_control"));
    if (!strcmp(argv[1], "cut_save") || !strcmp(argv[1], "cut_return")) return cut_case(!strcmp(argv[1], "cut_return"));
    if (!strcmp(argv[1], "gap_read")) return gap_case();
    mem = VirtualAlloc(NULL, (PAGES + 4) * PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD old;
    if (!mem || !VirtualProtect(mem + PAGES * PAGE, 4 * PAGE, PAGE_NOACCESS, &old)) return 3;
    s.lo = (uint64_t)(uintptr_t)mem, s.hi = s.lo + PAGES * PAGE;
    const int r = authored(argv[1]);
    if (!r) printf("ok %s\n", argv[1]);
    return r;
}
