// programs_life_on (vk_programs.cpp) pairs the program-life clock with the host clock once, host/life/host in that
// order; off reads nothing. MODE (one process each, the answer is static): 0 off, 1 on, 2 asked before the host is bound.
#include "check.h"
#include <atomic>
#include <cstdarg>
bool enabled;
int env_reads, host_reads, life_reads, logs;
std::vector<int> order;
std::string line;
std::atomic<bool> programs_life_flag{false};
bool env_on(const char*) { return env_reads++, enabled; }
int64_t now_ns() { life_reads++, order.push_back(1); return 12345678901LL; }
int64_t host_now_ns() { order.push_back(host_reads ? 2 : 0); return 9007199254740993LL + 200 * host_reads++; }
struct Host { int64_t (*now_ns)(); } value{host_now_ns};
Host* host;
void logf(const char* fmt, ...) {
    order.push_back(3), logs++;
    char text[512];
    va_list a;
    va_start(a, fmt), std::vsnprintf(text, sizeof text, fmt, a), va_end(a);
    line = text;
}
#include "cut/program_life_on.inc"

TEST_CASE("the program-life clock anchor") {
    enabled = MODE != 0;
    host = MODE == 2 ? nullptr : &value;
    if (MODE == 2) {
        for (int i = 0; i < 8; i++) CHECK_FALSE(programs_life_on());
        CHECK((!programs_life_flag && env_reads + host_reads + life_reads + logs == 0));
        host = &value;   // a premature ask must not cache "off" for a later valid start
    }
    for (int i = 0; i < 8; i++) CHECK((programs_life_on() == enabled && programs_life_flag == enabled));
    CHECK(env_reads == 1);
    CHECK(host_reads == (enabled ? 2 : 0));
    CHECK(life_reads == (enabled ? 1 : 0));
    CHECK(logs == (enabled ? 1 : 0));
    if (enabled) {
        CHECK(order == std::vector<int>{0, 1, 2, 3});
        CHECK(line == "vk: program life: clock host_before_ns 9007199254740993 life_ns 12345678901 host_after_ns 9007199254741193");
    } else {
        CHECK((order.empty() && line.empty()));
    }
}
