// SPDX-License-Identifier: GPL-3.0-or-later
// The safety net of the load default (gpu/vk/vk_programs.cpp load_wait_note and its state, cut from the source by
// tests/test_load_wait_pressure.py) with a fixture clock and log. A wait that ends with a fresh low-RAM sample counts neither
// toward longshot_load_start.txt nor toward the strike, and the log says so once. With RAM to spare or no fresh sample, a
// session over kNowMs still leaves the marker. Run as load_wait_pressure_test <case> in the case directory.
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "../gpu/vk/load_default.h"
#ifdef __linux__
#include "../gpu/vk/compute_gate.h"
#endif

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "CHECK failed line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

uint64_t clock_ms = 1000;
int clock_reads = 0;
int64_t now_ns() {
    ++clock_reads;
    return clock_ms * 1000000;
}
std::vector<std::string> lines;
std::atomic<bool> struck_last_session{false};
bool precompile_wanted() { return true; }
std::string load_fallback_path() { return "longshot_load_start.txt"; }
void logf(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    lines.push_back(buf);
}
#include "load_wait_note.inc"

static void sample_ram(uint64_t mb) { store_load_ram_sample(mb, clock_ms); }
static bool marker() { return load_default::marker_there(load_fallback_path()); }
static bool strike() { return load_default::marker_there(load_default::strike_path(load_fallback_path())); }
static void waits(int n, double ms) {
    for (int i = 0; i < n; i++) load_wait_note((int64_t)(ms * 1e6));
}
static int lines_with(const char* text) {
    int n = 0;
    for (const std::string& l : lines) n += l.find(text) != std::string::npos;
    return n;
}
// (kReserveMb: load_default.h kShortRamMb, linux_pressure.h's 1536 MB reserve)
static const uint64_t kShortMb = 900, kRoomMb = 8000, kReserveMb = 1536;

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const std::string c = argv[1];
    CHECK(!marker() && !strike());
    if (c == "short") {
        // 3 s of long waits, every one under the reserve (a session played while other programs held the RAM: waits 17-30
        // times longer, 2,034 ms of them in one session on a 32 GB PC): no marker, no strike, one line with the figures
        sample_ram(kShortMb);
        waits(30, 100);
        CHECK(!marker() && !strike());
        CHECK(wait_short_ns == 3000000000LL && wait_unfiltered_ns == 3000000000LL);
        char want[128];
        std::snprintf(want, sizeof want, "%llu MB of RAM available", (unsigned long long)kShortMb);
        CHECK(lines.size() == 1 && lines_with(want) == 1);
        std::snprintf(want, sizeof want, "under %llu MB", (unsigned long long)kReserveMb);
        CHECK(lines_with(want) == 1 && lines_with("not counted") == 1);
        // Sub-20 ms waits leave both totals unchanged and skip the sample.
        const int reads = clock_reads;
        waits(50, 10);
        CHECK(clock_reads == reads && !marker() && !strike());
        CHECK(wait_short_ns == 3000000000LL && wait_unfiltered_ns == 3000000000LL);
    } else if (c == "room") {
        // the same waits with RAM to spare: the strike past kStrikeMs, the marker past kNowMs in this one session
        sample_ram(kRoomMb);
        waits(6, 100);
        CHECK(strike() && !marker());
        waits(15, 100);
        CHECK(marker() && lines_with("longshot_load_start.txt") == 1 && lines_with("not counted") == 0);
    } else if (c == "unknown") {
        // Missing and failed samples both leave the waits eligible.
        waits(1, 100);
        sample_ram(kShortMb);
        sample_ram(UINT64_MAX);
        waits(20, 100);
        CHECK(marker() && lines_with("not counted") == 0);
    } else if (c == "stale") {
        sample_ram(0);
        clock_ms += 500;
        waits(1, 100);
        CHECK(wait_short_ns == 100000000LL);
        ++clock_ms;
        waits(21, 100);
        CHECK(marker() && wait_short_ns == 100000000LL);
    } else if (c == "mixed") {
        // waits while RAM was short add nothing to the ones that count, nor to the longest: 1.6 s short, then 1.5 s with room
        // is a strike only
        sample_ram(kShortMb);
        waits(4, 400);
        sample_ram(kRoomMb);
        waits(15, 100);
        CHECK(strike() && !marker());
        waits(6, 100);   // (2.1 s with room: the marker, its line saying what counted)
        CHECK(marker() && lines_with("for 2100 ms") == 1 && lines_with("the longest 100 ms") == 2 && lines_with("not counted") == 1);
    } else if (c == "edge") {
        // just under the reserve is short; at it, there is room
        sample_ram(kReserveMb - 1);
        waits(21, 100);
        CHECK(!marker() && !strike());
        sample_ram(kReserveMb);
        waits(21, 100);
        CHECK(marker());
    } else if (c == "struck") {
        // the session before this one left a strike: short waits past kStrikeMs still leave nothing
        struck_last_session = true;
        sample_ram(kShortMb);
        waits(10, 100);
        CHECK(!marker());
        sample_ram(kRoomMb);
        waits(6, 100);
        CHECK(marker());
#ifdef __linux__
    } else if (c == "cache-heavy" || c == "cgroup-short") {
        const bool cache_heavy = c == "cache-heavy";
        using compute_gate::CgroupRoom;
        const auto raw = compute_gate::cgroup_memory("membership", "cgroups");
        const auto adjusted = compute_gate::cgroup_memory("membership", "cgroups", CgroupRoom::ReclaimFileCache);
        CHECK(raw.limit_mb == 16384 && raw.available_mb == 1024);
        CHECK(adjusted.available_mb == (cache_heavy ? 3048u : 1160u));
        sample_ram(adjusted.available_mb);
        waits(21, 100);
        CHECK(marker() == cache_heavy);
        CHECK(strike() == cache_heavy);
#endif
    } else {
        CHECK(!"a known case");
    }
    std::printf("load_wait_pressure %s: ok\n", c.c_str());
    return 0;
}
