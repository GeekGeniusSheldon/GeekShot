// host/mkw_glue.c's x64 stack walks: their cases (win_walk.c, a process each) and where the walks run (issues 383, 1584).
#include "self_run.h"
#include "source_text.h"

extern "C" int walk_case(const char* name);

TEST_CASE("the walk's steps: authored frames, no-access pages and odd unwind records") {
    for (const char* c : {"avx_suffix", "avx_native", "plain_return", "ret_imm16", "lea_sib", "fp_epilogue", "fp_tail_jump", "fp_tail_direct", "machine_frame", "version3",
                          "bad_chain", "no_access_suffix", "no_access_body", "wrap"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("a compiler-made AVX frame, stepped one instruction at a time") {
    const SelfRun r = run_self("avx_steps");
    if (r.status == 77) MESSAGE("avx_steps skipped: ", r.out);   // (no AVX on this CPU or OS: said, not passed silently)
    else CHECK_MESSAGE(r.status == 0, r.out);
}

TEST_CASE("the samplers: a thread holding the vectored handlers' lock, and a copy cut inside a frame") {
    for (const char* c : {"sampler_lock", "suspended_walk_control", "cut_save", "cut_return", "gap_read"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("each walk steps through unwind_step under its fault guard, on a copy taken while the thread is suspended") {
    const std::string src = read_repo_file("host/mkw_glue.c");
    const std::string step = src_block(src, "static int unwind_step(CONTEXT *ctx, StackRange s)");
    CHECK(src_count(src, "RtlVirtualUnwind(") == 1);
    CHECK(src_has(src_block(src, "static int step_frame("), "RtlVirtualUnwind("));
    CHECK(src_count(src, "RtlLookupFunctionEntry(") == 1);
    CHECK(src_has(step, "RtlLookupFunctionEntry("));
    // (the guard and the stack pointer checked before the unwind data is read; the step under the guard)
    CHECK(src_at(step, "if (!walk_guard || !on_stack(s, ctx->Rsp)) return 0;") < src_at(step, "RtlLookupFunctionEntry("));
    CHECK(src_has(step, "return walk_guarded(ctx, s, image, f);"));
    // (the guard ends a step on a read fault only: a stack overflow is stack_on_touch's)
    const std::string fault = src_block(src, "static LONG CALLBACK walk_fault(EXCEPTION_POINTERS *e) {");
    CHECK(src_has(fault, "if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_IN_PAGE_ERROR) return EXCEPTION_CONTINUE_SEARCH;"));
    CHECK(src_at(fault, "return EXCEPTION_CONTINUE_SEARCH;", src_at(fault, "const DWORD code")) < src_at(fault, "walk_resume = NULL;"));
    // (the samplers' lookups resolved before their threads start, not on first use)
    const std::string stack = src_block(src, "static StackRange thread_stack(HANDLE th)");
    CHECK(!src_has(stack.substr(stack.find('{')), "static"));
    CHECK(src_has(stack, "query_thread(th, 0,"));
    CHECK(src_has(stack, "tbi.teb->StackBase"));
    const std::string start = src_block(src, "void hos_prof_start(void)");
    CHECK(src_at(start, "walk_init();") < src_at(start, "CreateThread("));
    CHECK(src_has(src_block(src, "void hos_commit_init(void)"), "walk_init();"));
    // (the counters-only sampler walks no further than its first frame in the executable, as before #1951)
    CHECK(src_has(src_block(src, "static DWORD WINAPI sample_thread(void *p)"), "sample_stack(th, pcs, 48, &copy, stacks ? NULL : &exe_span);"));
    // (the crash report walks its own stack; the samplers walk through sample_stack, never suspending or walking themselves)
    const std::string report = src_block(src, "static LONG WINAPI report_crash(");
    CHECK(src_has(report, "const StackRange stack = own_stack();"));
    CHECK(src_has(report, "unwind_step(&ctx, stack)"));
    for (const auto& [marker, call] : {std::pair{"static DWORD WINAPI sample_thread(void *p)", "sample_stack(th, pcs, 48, "},
                                       std::pair{"static DWORD WINAPI sample_all_thread(void *p)", "sample_stack(th[i], pcs, 16, "}}) {
        CAPTURE(marker);
        const std::string body = src_block(src, marker);
        CHECK(src_has(body, call));
        CHECK(!src_has(body, "SuspendThread("));
        CHECK(!src_has(body, "unwind_step("));
    }
    // (a sampled thread is suspended only for its context and its stack's copy: nothing that can fault or take a lock)
    const std::string sample = src_block(src, "static int sample_stack(");
    const size_t suspended = src_at(sample, "SuspendThread("), resumed = src_at(sample, "ResumeThread(");
    REQUIRE(suspended < resumed);
    const std::string held = sample.substr(suspended, resumed - suspended);
    for (const char* call : {"unwind_step(", "copy_step(", "RtlLookupFunctionEntry(", "GetModuleHandle", "hos_log("}) {
        CAPTURE(call);
        CHECK(!src_has(held, call));
    }
    CHECK(src_has(held, "ReadProcessMemory("));
    CHECK(src_has(sample.substr(resumed), "copy_step("));
    CHECK(!src_has(read_repo_file("host/hos_crash_record.c"), "RtlVirtualUnwind("));   // (no unwind in the failing process)
}

LS_SELF_MAIN(walk_case)
