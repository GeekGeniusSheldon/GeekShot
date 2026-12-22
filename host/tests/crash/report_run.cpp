// host/hos_report_run.c: one system-random 128-bit report id per process (the log's run_id line, the crash block's),
// and the generator it and nn::crypto share, at lengths past one call of the system's own.
#include "self_run.h"
#include <cstddef>
#include <cstring>
extern "C" const char* hos_report_run_id(void);
extern "C" int hos_random_bytes(void* out, std::size_t n);

static int run_case(const std::string&) {
    const char* id = hos_report_run_id();
    if (id != hos_report_run_id()) return 1;   // cached
    std::puts(id);
    return 0;
}

TEST_CASE("each start has its own id, kept for the process") {
    const SelfRun a = run_self("id"), b = run_self("id");
    REQUIRE(a.status == 0);
    REQUIRE(b.status == 0);
    for (const SelfRun* r : {&a, &b}) {
        CHECK(r->out.size() == 33);
        CHECK(r->out.find_first_not_of("0123456789abcdef") == 32);
    }
    CHECK(a.out != b.out);
}

TEST_CASE("the system's generator fills any length, past one call's worth") {
    // (macOS's getentropy takes at most 256 bytes a call, a long getrandom may come back short: every piece
    // of a longer ask is written, nothing around it is, and two asks differ)
    unsigned char a[1026], b[1024];
    std::memset(a, 0xee, sizeof a);
    std::memset(b, 0xee, sizeof b);
    CHECK(hos_random_bytes(a, 0) == 1);
    REQUIRE(hos_random_bytes(a + 1, 1024) == 1);
    REQUIRE(hos_random_bytes(b, sizeof b) == 1);
    CHECK(a[0] == 0xee);
    CHECK(a[1025] == 0xee);
    for (int piece = 0; piece < 4; piece++) {
        bool written = false;
        for (int i = 0; i < 256; i++) written |= a[1 + piece * 256 + i] != 0xee;
        CHECK(written);
    }
    CHECK(std::memcmp(a + 1, b, sizeof b) != 0);
    unsigned char c[257];   // (one past getentropy's call: unchunked, macOS refuses it)
    REQUIRE(hos_random_bytes(c, sizeof c) == 1);
}

LS_SELF_MAIN(run_case)
