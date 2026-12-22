// host/nn_applet.c's nn::crypto::GenerateCryptographicallyRandomBytes hook, cut as it is, with host/hos.h's
// hos_guest_range: a call in the guest window is the host's (the bytes, then their mark) and the SDK's own
// function never runs -- csrng is not served, so a call that reaches it aborts, which is the title-screen
// svcBreak of a save linked to a Nintendo Account. Outside the window nothing is touched and the SDK's own
// runs; a generator that fails part-way still leaves the whole range marked before it. The generator here is
// a counted pattern, so every byte and mark is exact (host/tests/crash/report_run.cpp runs the system's own).
// The lift's splicing of ENTRY_HOOK_SYM is the builder's check, not this one's.
#include "check.h"
#include <cstdint>
#include <cstring>
#include <vector>

static constexpr uint64_t WINDOW = 0x10000;
static uint8_t window[WINDOW];
typedef struct { uint64_t x[32]; } Ctx;
#define ARG(n) (c->x[n])
#define GP(a) ((void *)((uintptr_t)window + (uint64_t)(a)))   /* (hos.h's, over this window) */
#define HOS_SPACE_END WINDOW
#define ENTRY_HOOK_SYM(sym) int entry_sym_##sym(Ctx *c)
#define HOS_WRITTEN(p, n) written((p), (n))

static int rng_calls, sdk_calls, marks;
static uint64_t mark_at, mark_n;
static std::vector<uint8_t> marked;   /* (the range as the mark went up: the bytes must be in place first) */
static long fail_after = -1;          /* (the generator writes this many bytes, then fails; -1: it does not) */
static uint8_t pattern(size_t i) { return (uint8_t)(0x5a + i * 37); }

/* hos_random_bytes as a pattern: a range outside the window is refused unwritten (the real one would write
   there, which is what the hook's range check is for), a failure writes its part first, as the system's may. */
static int hos_random_bytes(void *out, size_t n) {
    rng_calls++;
    const uint64_t at = (uint64_t)((uintptr_t)out - (uintptr_t)window);
    if (at >= WINDOW || n > WINDOW - at) return 0;
    const size_t k = fail_after < 0 || (size_t)fail_after > n ? n : (size_t)fail_after;
    for (size_t i = 0; i < k; i++) ((uint8_t *)out)[i] = pattern(i);
    return fail_after < 0;
}
static void written(const void *p, uint64_t n) {
    marks++, mark_at = (uint64_t)((uintptr_t)p - (uintptr_t)window), mark_n = n;
    marked.clear();
    if (mark_at < WINDOW && n <= WINDOW - mark_at) marked.assign(window + mark_at, window + mark_at + n);
}
#include "cut/net_guest_range.inc"
#include "cut/net_crypto_random.inc"

/* One call as lifted code runs it: the hook, and the SDK's own function when the hook declines (csrng
   unserved, nn::diag Abort: counted, and no bytes). 1 when the caller got its bytes. */
static int generate(uint64_t out, uint64_t n) {
    Ctx c{};
    c.x[0] = out, c.x[1] = n;
    if (entry_sym__ZN2nn6crypto36GenerateCryptographicallyRandomBytesEPvm(&c)) return 1;
    sdk_calls++;
    return 0;
}
static void reset() {
    memset(window, 0xee, sizeof window);
    rng_calls = sdk_calls = marks = 0, mark_at = mark_n = 0, fail_after = -1, marked.clear();
}
static bool untouched(uint64_t at, uint64_t n) {
    for (uint64_t i = 0; i < n; i++)
        if (window[at + i] != 0xee) return false;
    return true;
}

TEST_CASE("in the window the host answers, marked after the bytes, and the SDK never runs") {
    for (const uint64_t n : {1ull, 16ull, 32ull, 256ull, 257ull, 1024ull}) {
        reset();
        REQUIRE(generate(0x1000, n) == 1);
        CHECK(sdk_calls == 0);
        CHECK(rng_calls == 1);
        for (uint64_t i = 0; i < n; i++) CHECK(window[0x1000 + i] == pattern((size_t)i));
        CHECK(untouched(0, 0x1000));
        CHECK(untouched(0x1000 + n, WINDOW - 0x1000 - n));
        CHECK(marks == 1);
        CHECK(mark_at == 0x1000);
        CHECK(mark_n == n);
        REQUIRE(marked.size() == n);   /* (the bytes were in place when the mark went up) */
        for (uint64_t i = 0; i < n; i++) CHECK(marked[(size_t)i] == pattern((size_t)i));
    }
    reset();   /* (the window's last bytes) */
    CHECK(generate(WINDOW - 16, 16) == 1);
    CHECK(sdk_calls == 0);
    CHECK(mark_at == WINDOW - 16);
    CHECK(mark_n == 16);
    reset();   /* (nothing asked: answered where it stands, no generator, no mark) */
    CHECK(generate(WINDOW, 0) == 1);
    CHECK(rng_calls == 0);
    CHECK(marks == 0);
    CHECK(sdk_calls == 0);
}

TEST_CASE("outside the window is the SDK's own, and nothing is touched") {
    const uint64_t cases[][2] = {{WINDOW, 16}, {WINDOW - 8, 16}, {WINDOW - 8, ~0ull}, {~0ull, 16}, {0, WINDOW + 1}};
    for (const auto& one : cases) {
        reset();
        CHECK(generate(one[0], one[1]) == 0);
        CHECK(sdk_calls == 1);
        CHECK(rng_calls == 0);
        CHECK(marks == 0);
        CHECK(untouched(0, WINDOW));
    }
}

TEST_CASE("a generator failing part-way leaves the whole range marked, before the SDK's own") {
    reset();
    fail_after = 5;
    CHECK(generate(0x2000, 32) == 0);
    CHECK(sdk_calls == 1);
    for (size_t i = 0; i < 5; i++) CHECK(window[0x2000 + i] == pattern(i));
    CHECK(untouched(0x2005, 27));
    CHECK(marks == 1);   /* (the renderer's mirror must not keep the old bytes of the part that was written) */
    CHECK(mark_at == 0x2000);
    CHECK(mark_n == 32);
    REQUIRE(marked.size() == 32);
    for (size_t i = 0; i < 5; i++) CHECK(marked[i] == pattern(i));
}
