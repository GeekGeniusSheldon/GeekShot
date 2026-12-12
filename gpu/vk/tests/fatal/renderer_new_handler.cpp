// The renderer's refused C++ allocations (vk_main.cpp new_refused, issue 1280): 5 s of tries, then the host's out-of-memory
// stop; a NewNothrow scope's null at once; thrown with no host. Real 1 PB refusals; each case a process (per-thread state).
#include "self_run.h"
#include "std_all.h"
#include <filesystem>
#include <new>
#ifndef _Static_assert   // (gpu/render/rx_nvn.h is C)
#define _Static_assert static_assert
#endif
#include "gpu/vk/vk_api.h"
#include "gpu/vk/vk_new.h"
struct GaveUp : std::bad_alloc {};   // (a bad_alloc: the libraries' nothrow new turn only that into their null)
namespace mkwvk {
static int64_t now_ms = 1000000, slept_ms;
static int sleeps, oom_calls, logs;
static std::string oom_what, last_log;
const MkwVkHost* host;
int64_t steady_ms() { return now_ms; }
void logf(const char* fmt, ...) {
    char b[512];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    last_log = b, logs++;
}
#include "cut/rnh_head.inc"
static void new_sleep_ms(int ms) { sleeps++, slept_ms += ms, now_ms += ms; }
#include "cut/rnh_body.inc"
}   // namespace mkwvk
static void fake_out_of_memory(const char* what) { mkwvk::oom_calls++, mkwvk::oom_what = what; throw GaveUp(); }
static MkwVkHost host_v28, host_none;
static volatile size_t big = size_t(1) << 50;   // (refused on any PC)
static void* volatile kept;
template <class F> static int ends(F stmt) {   // 1: the host's out_of_memory ran; 2: std::bad_alloc came out; 0: returned
    try { stmt(); } catch (const GaveUp&) { return 1; } catch (const std::bad_alloc&) { return 2; }
    return 0;
}
static void require(bool ok, int line) { if (!ok) std::printf("FAIL at line %d\n", line), std::exit(1); }
#define NEED(x) require((x), __LINE__)
static bool gave_up_after_5s() {
    using namespace mkwvk;
    return oom_calls == 1 && oom_what == "the renderer's C++ allocations" && sleeps == 100 && slept_ms == 5000 && logs == 1 &&
           last_log.find("tried again for up to 5 s") != std::string::npos;
}
static int run_case(const char* c) {
    using namespace mkwvk;
    const std::string s = c;
    host_v28.version = host_none.version = 28, host_v28.out_of_memory = fake_out_of_memory;
    host = &host_v28;
    std::set_new_handler(new_refused);
    if (s == "limit") NEED(ends([] { kept = ::operator new(big); }) == 1), NEED(gave_up_after_5s());
    else if (s == "aligned") NEED(ends([] { kept = ::operator new(big, std::align_val_t(64)); }) == 1), NEED(gave_up_after_5s());
    else if (s == "array") NEED(ends([] { kept = new uint8_t[big]; }) == 1), NEED(gave_up_after_5s());
    else if (s == "continues") {   // (tries right after each other: one refusal's 5 s)
        for (int i = 0; i < 100; i++) NEED(ends([] { new_refused(); }) == 0);
        NEED(sleeps == 100 && slept_ms == 5000 && oom_calls == 0 && logs == 1);
        NEED(ends([] { new_refused(); }) == 1), NEED(gave_up_after_5s());
    } else if (s == "apart") {   // (a refusal a second after the last try: a whole wait of its own)
        for (int i = 0; i < 60; i++) NEED(ends([] { new_refused(); }) == 0);
        now_ms += 1000;
        for (int i = 0; i < 100; i++) NEED(ends([] { new_refused(); }) == 0);
        NEED(sleeps == 160 && oom_calls == 0 && logs == 2);
        NEED(ends([] { new_refused(); }) == 1), NEED(oom_calls == 1 && sleeps == 160);
    } else if (s == "nothrow") {   // (in a NewNothrow scope: the null at once)
        const NewNothrow scope;
        NEED(::operator new(big, std::nothrow) == nullptr);
        NEED(::operator new(big, std::align_val_t(64), std::nothrow) == nullptr);
        kept = new (std::nothrow) uint8_t[big];
        NEED(kept == nullptr), NEED(sleeps == 0 && oom_calls == 0 && logs == 0);
    } else if (s == "nothrow-unscoped") {   // (why the scope: without it a nothrow new waits and stops)
        NEED(::operator new(big, std::align_val_t(64), std::nothrow) == nullptr), NEED(gave_up_after_5s());
    } else if (s == "old-host" || s == "no-host") {   // (no out_of_memory, or no host yet: thrown after the wait, as before)
        host = s == "old-host" ? &host_none : nullptr;
        NEED(ends([] { kept = ::operator new(big); }) == 2), NEED(sleeps == 100 && oom_calls == 0);
    } else if (s == "small") {
        kept = ::operator new(64);
        ::operator delete(kept);
        NEED(sleeps == 0 && oom_calls == 0 && logs == 0);
    } else return 2;
    return 0;
}
LS_SELF_MAIN(run_case)

TEST_CASE("a refused C++ allocation in the renderer waits for memory, then stops through the host") {
    for (const char* c : {"limit", "aligned", "array", "continues", "apart", "nothrow", "nothrow-unscoped", "old-host", "no-host", "small"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
