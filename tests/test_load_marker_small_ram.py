"""The load default against longshot_load_start.txt on a small-RAM PC: gpu/vk/vk_programs.cpp's programs_load_decide, cut out
of the real source and run with stand-ins for the PC's RAM, the marker's folder and the log (no game or GPU).

A session whose loads found over 500 listed pipelines in no cache writes the marker (marker_write_lacked), which a settings
change is enough for. Followed, it takes every later start to start mode: every listed program before the title, 26 GB of
private memory on a 16 GB Arc A750 PC, where the window then stayed on "Starting the game", until the folder was prepared
again; a 16 GB laptop (RTX 3060, CachyOS) ran out of memory before the title on the waits' marker (marker_write: loads at
create that wait seconds). Checked here: the lacked marker is not followed where the RAM has no room for start (ram_budget.h: 16 GB, 20 GB, 24 GB
with no start measured) and is followed with room (32 GB) or where the RAM is not known; the waits' marker (an RX 580 with
16 GB, where start makes the game playable) is followed once with no start measured, and that start leaves its mark
(longshot_load_start_cost.txt): one that died is create from then on where the RAM has no room for start, one measured is
followed where it fits; on Windows (the page file, no OOM killer) the waits' marker is followed on any RAM and not braked;
no marker is create; RX_VK_LOAD wins over all of them; a --prepare-shaders run leaves the marker aside and measures
nothing. The brake too (programs_start_over, programs_start_brake, programs_start_measure, with the private memory a
stand-in): past the RAM's room it stays braked, and writes what start would have taken; precompile_run's use of it is
checked in its source. And the window's close (programs_start_closed) against the render thread's start, each in a process
of its own with the close on a thread of its own: a close before the start is armed leaves the cost file as it was and the
title then writes nothing; a close between the title's or the brake's read of the private memory and its write leaves what
the close put back; after a close the brake still stops the loads at the RAM's room, and writes nothing.

Run: python -I tests/test_load_marker_small_ram.py [--cxx g++]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block, between

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

# (the stand-ins: what programs_load_decide reads besides load_default.h. ram_total_mb is the PC's RAM. The renderer takes
# a host of its own API version only, so no host stand-in: there is no version rule to play a part)
PRELUDE = r"""
#include "load_default.h"
#include "setting_text.h"
using mkwvk::setting_word;
#include <cstdlib>
#include <cstring>
// (the program_load setting as the game sets it from RX_VK_LOAD: create its Create (1), start its Start (2), else Auto)
struct { int program_load = 0; } g_settings;
static const auto& settings_start() {
    const char* e = std::getenv("RX_VK_LOAD");
    g_settings.program_load = e && !std::strcmp(e, "create") ? 1 : e && !std::strcmp(e, "start") ? 2 : 0;
    return g_settings;
}
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

static std::string g_marker;
static uint32_t g_ram_mb;
static std::string g_log;
std::string load_fallback_path() { return g_marker; }
uint32_t ram_total_mb() { return g_ram_mb; }
uint64_t sampled_load_ram_mb() { return UINT64_MAX; }   // (there is no RAM sample: every long wait counts)
bool env_on(const char* name) { const char* v = std::getenv(name); return v && *v && *v != '0'; }
void logf(const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    std::fprintf(stderr, "%s\n", line);
    g_log += line;
    g_log += '\n';
}
std::atomic<int> load_mode{-1};
std::atomic<bool> struck_last_session{false};
// (the PC: Windows or Linux, and the process's private memory as programs_start_over reads it)
static bool on_windows = false;
static uint64_t g_private_mb = 0;
// (what runs on another thread as the render thread reads the private memory: the window's close, at that point)
static void (*g_on_sample)() = nullptr;
uint64_t private_mb() {
    if (void (*f)() = g_on_sample) g_on_sample = nullptr, f();
    return g_private_mb;
}
bool precompile_wanted() { return true; }
bool programs_load_at_create() { return load_mode.load() == 1; }
struct { std::atomic<long long> load_pipes_cold{0}, load_computes_cold{0}; } census;
"""

MAIN = r"""
#define CHECK(c, why) do { if (!(c)) { std::fprintf(stderr, "FAIL: %s\n", why); std::exit(1); } } while (0)
static bool g_one_process = false;   // (race(): the close stays, as in the game)
// (cost: what longshot_load_start_cost.txt holds, -1 no file)
static bool start_with(const char* marker, uint32_t ram_mb, const char* env, long cost = -1) {
    std::remove(g_marker.c_str());
    const std::string cost_path = load_default::start_cost_path(g_marker);
    std::remove(cost_path.c_str());
    if (cost >= 0) load_default::start_cost_write(cost_path, (uint32_t)cost);
    if (marker && !std::strcmp(marker, "lacked")) load_default::marker_write_lacked(g_marker, 502);
    if (marker && !std::strcmp(marker, "waits")) load_default::marker_write(g_marker, 1300, 2600);
    g_ram_mb = ram_mb;
    g_log.clear();
    start_by_marker = false, start_room_mb = 0;   // (one decision a process; here one each call)
    if (!g_one_process) start_closed = false;   // (one close a process too: here each call a start of its own)
    if (env) setenv_portable("RX_VK_LOAD", env); else unsetenv_portable("RX_VK_LOAD");
    programs_load_decide(true);
    return load_mode.load() == 1;   // (create)
}
// (the window's thread, on Linux SDL's, closing while the render thread starts: its own thread, run to its end there)
static void close_on_window_thread() { std::thread(programs_start_closed).join(); }
static uint32_t cost_now() { return load_default::start_cost_read(load_default::start_cost_path(g_marker)); }
// (a close against the render thread's start, in a process of its own as in the game: once closed, closed for good. The
// review of #3370: the close came first, or between the title's read of the private memory and its write, and the next start
// on 16 GB took the close for a start that died)
static int race(const std::string& when) {
    g_one_process = true;
    if (when == "close-before-arm") {   // (the window closed while the device was made: programs_load_decide after it)
        close_on_window_thread();
        CHECK(!start_with("waits", 16384, nullptr, 900), "the waits' marker not followed with a 900 MB start");
        CHECK(cost_now() == 900, "a start armed after the close: its 0 left for the next start");
        CHECK(!start_with("waits", 16384, nullptr), "the waits' marker not followed with no start measured");
        CHECK(cost_now() == load_default::kCostNone, "a first start armed after the close: its 0 left for the next start");
        g_private_mb = 2000;
        programs_start_measure(true);
        g_private_mb = 2500;
        programs_start_measure(false);   // (the title reached after the close: a part of the loads, not a start's cost)
        CHECK(cost_now() == load_default::kCostNone, "the title after the close wrote what a part of the loads took");
    } else if (when == "close-in-title") {   // (the close between the title's read of the private memory and its write)
        CHECK(!start_with("waits", 16384, nullptr, 900) && cost_now() == load_default::kCostDied, "the start not armed");
        g_private_mb = 2000;
        programs_start_measure(true);
        g_private_mb = 2500;
        g_on_sample = close_on_window_thread;
        programs_start_measure(false);
        CHECK(cost_now() == 900, "the title wrote over what the close put back");
    } else if (when == "close-in-brake") {   // (the same against the brake's)
        CHECK(!start_with("waits", 16384, nullptr, 900) && cost_now() == load_default::kCostDied, "the start not armed");
        g_private_mb = 2000;
        programs_start_measure(true);
        g_private_mb = 3100;
        CHECK(programs_start_over(), "not braked past the RAM's room");
        g_on_sample = close_on_window_thread;
        programs_start_brake();
        CHECK(cost_now() == 900, "the brake wrote over what the close put back");
    } else if (when == "close-keeps-brake") {   // (the loads the close waits for, up to 10 s, still stop at the RAM's room)
        CHECK(!start_with("waits", 16384, nullptr, 900) && cost_now() == load_default::kCostDied, "the start not armed");
        g_private_mb = 2000;
        programs_start_measure(true);
        close_on_window_thread();
        g_private_mb = 3100;
        CHECK(programs_start_over(), "a close let the loads it waits for run past the RAM's room");
        programs_start_brake();
        CHECK(cost_now() == 900, "the brake wrote over what the close put back");
    } else {
        return 2;
    }
    std::printf("load marker on small RAM, %s: ok\n", when.c_str());
    return 0;
}
int main(int argc, char** argv) {
    if (argc != 2 && argc != 3) return 2;
    g_marker = std::string(argv[1]) + "/longshot_load_start.txt";
    unsetenv_portable("RX_VK_PROGRAM_CACHE_ZSTD");
    if (argc == 3) return race(argv[2]);
    CHECK(start_with(nullptr, 16279, nullptr), "no marker: not create");
    // the bug: a settings change's marker on a 16 GB PC took every later start to start mode
    CHECK(start_with("lacked", 16279, nullptr),
          "a marker left by loads that found listed pipelines in no cache took a 16 GB PC's start to start mode");
    CHECK(g_log.find("not followed: 16279 MB of RAM") != std::string::npos, "the marker not followed, and not logged");
    CHECK(start_with("lacked", 8192, nullptr), "the same on 8 GB");
    CHECK(start_with("lacked", 20480, nullptr), "the same on 20 GB");
    CHECK(start_with("lacked", 24576, nullptr), "the same on 24 GB, with no start measured");
    // with room for start, or with the RAM not known, it is followed as before
    CHECK(!start_with("lacked", 32768, nullptr), "the lacked marker not followed on 32 GB");
    CHECK(g_log.find("not followed") == std::string::npos, "the lacked marker followed, but logged as not followed");
    CHECK(!start_with("lacked", 0, nullptr), "the lacked marker not followed where the RAM is not known");
    // ... and with what this PC's own start took: 900 MB fits 16 GB, the RTX 5080's 11.7 GB fits 32 GB and not 24
    CHECK(!start_with("lacked", 16384, nullptr, 900), "a small measured start not followed on 16 GB");
    CHECK(start_with("lacked", 24576, nullptr, 11700), "an 11.7 GB start followed on 24 GB");
    CHECK(g_log.find("11700 MB at this install's last such start") != std::string::npos, "the measured start not logged");
    CHECK(!start_with("lacked", 32768, nullptr, 11700), "an 11.7 GB start not followed on 32 GB");
    // the waits' marker with no start measured: followed once, which says so first
    CHECK(!start_with("waits", 16384, nullptr), "the waits' marker not followed on 16 GB with no start measured");
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostDied,
          "a start the marker took left no mark before it began");
    // ... and its loads are braked at the RAM's room (programs_start_over): 16384 - 15360 MB
    CHECK(start_by_marker && start_room_mb == 1024, "a start the marker took is not braked at the RAM's room");
    // closed in order before the title (the review of #3370): not a start that died; no cost found at its start, none after
    programs_start_closed();
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "a start closed before the title left the mark of one that died");
    CHECK(!start_with("waits", 16384, nullptr), "the waits' marker not followed again after a start closed before the title");
    // ... and with a cost found at its start, that cost again
    CHECK(!start_with("waits", 16384, nullptr, 900), "a small measured start not followed on 16 GB");
    programs_start_closed();
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 900,
          "a start closed before the title did not put back the cost found at its start");
    programs_start_closed();   // (once: a second close changes nothing)
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 900, "a second close changed the cost");
    CHECK(!start_with("waits", 16384, nullptr), "the waits' marker with no start measured");
    // that start died before the title (a 16 GB laptop ran out of memory): the next is create, and says why
    CHECK(start_with("waits", 16384, nullptr, 0), "the waits' marker followed again after a start that died");
    CHECK(g_log.find("did not reach the title") != std::string::npos, "the start that died not logged");
    // ... but where the RAM has room for start (kStartMb), a start that died there was not short of memory (a driver's
    // crash, a power cut): followed again (the review of #3370), as where the RAM is not known
    CHECK(!start_with("waits", 65536, nullptr, 0), "a start that died on 64 GB: the marker never followed again");
    // closed before the title, that retried start puts the death back, not its number (UINT32_MAX MB, which no RAM has
    // room for: the marker never followed again)
    programs_start_closed();
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostDied,
          "a close after a retried start that died did not put the death back");
    CHECK(load_default::marker_counts(load_default::Marker::kWaits, 65536,
                                      load_default::start_cost_read(load_default::start_cost_path(g_marker))),
          "after that close, the marker never followed again on 64 GB");
    CHECK(!start_with("lacked", 32768, nullptr, 0), "a start that died on 32 GB: the lacked marker never followed again");
    CHECK(!start_with("waits", 0, nullptr, 0), "a start that died, the RAM not known: the marker never followed again");
    CHECK(start_with("lacked", 24576, nullptr, 0), "a start that died on 24 GB (no room for kStartMb) followed again");
    // measured: where it fits
    CHECK(!start_with("waits", 16384, nullptr, 900), "a small measured start not followed on 16 GB");
    CHECK(start_with("waits", 16384, nullptr, 11700), "an 11.7 GB start followed on 16 GB");
    CHECK(!start_with("waits", 65536, nullptr), "the waits' marker not followed on 64 GB");
    // Windows (the review of #3370): a start past the RAM spills into the page file, where Linux's OOM killer ends the
    // process (an RX 6600 with 16 GB held 19 GB of private memory at the title, and played). The waits' marker (an RX 580
    // with 16 GB, whose loads at create wait seconds) is followed there on any RAM, a cost measured or not, and not braked
    on_windows = true;
    CHECK(!start_with("waits", 16279, nullptr, 920), "Windows, 16 GB: the waits' marker not followed after a braked start");
    CHECK(!start_by_marker, "Windows: a start the waits' marker took is braked at the RAM's room");
    CHECK(!start_with("waits", 16279, nullptr, 0), "Windows, 16 GB: the waits' marker not followed after a start that died");
    CHECK(!start_with("waits", 16279, nullptr), "Windows, 16 GB: the waits' marker not followed with no start measured");
    CHECK(!start_by_marker, "Windows: a first start the waits' marker took is braked");
    // ... the lacked marker (a settings change; an Arc A750 at 16 GB stayed minutes on its start-up screen) as on Linux
    CHECK(start_with("lacked", 16279, nullptr), "Windows, 16 GB: the lacked marker followed with no room");
    CHECK(!start_with("lacked", 32768, nullptr) && start_by_marker && start_room_mb == 17408,
          "Windows, 32 GB: a start the lacked marker took is not braked at the RAM's room");
    on_windows = false;
    CHECK(start_with("waits", 16279, nullptr, 920), "Linux, 16 GB: the waits' marker followed after a braked start");
    // the brake (programs_start_over, programs_start_brake; precompile_run stops its loads on them): a first start the waits'
    // marker took on 16 GB, 1024 MB of room
    CHECK(!start_with("waits", 16384, nullptr) && start_by_marker && start_room_mb == 1024, "the brake not armed");
    g_private_mb = 2000;
    programs_start_measure(true);
    g_private_mb = 3024;
    CHECK(!programs_start_over(), "braked at the room, not past it");
    g_private_mb = 3025;
    CHECK(programs_start_over(), "not braked past the RAM's room");
    // once past it, past it: memory let go after the stop (a large temporary buffer freed as the loading threads join) must
    // not make precompile_run take a stopped load for a whole one (the review of #3370)
    g_private_mb = 2900;
    CHECK(programs_start_over(), "the brake let go when private memory fell back under the room");
    programs_start_brake();
    // (what start would have taken is more than the room: at least room + 1, whatever the private memory says now)
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 1025, "the brake's cost not room + 1");
    programs_start_closed();
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 1025, "a close after the brake undid it");
    programs_start_measure(false);   // (the title, pipeline_cache_play: the braked start already wrote its cost)
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 1025, "the title overwrote the brake's cost");
    // ... a new start begins with nothing past the room
    CHECK(!start_with("waits", 16384, nullptr), "the brake not armed again");
    g_private_mb = 2000;
    programs_start_measure(true);
    CHECK(!programs_start_over(), "a new start begun past the room");
    g_private_mb = 9000;
    CHECK(programs_start_over(), "not braked past the RAM's room");
    programs_start_brake();
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 7000, "the brake's cost not what it took");
    // a start that reaches the title writes what its loads took (at least 1 MB)
    CHECK(!start_with("waits", 65536, nullptr), "the waits' marker not followed on 64 GB");
    g_private_mb = 2000;
    programs_start_measure(true);
    g_private_mb = 14000;
    CHECK(!programs_start_over(), "braked inside 50 GB of room");
    programs_start_measure(false);
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 12000, "the start's cost not measured");
    programs_start_closed();
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 12000, "a close after the title undid it");
    CHECK(!start_with("waits", 65536, nullptr), "the waits' marker not followed on 64 GB");
    g_private_mb = 2000;
    programs_start_measure(true);
    g_private_mb = 1900;
    programs_start_measure(false);
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 1, "a start that let memory go not 1 MB");
    // a close during the loads, then the render thread reaching the title while the close waits for them: the title must
    // not write a part of the loads over what the close put back
    CHECK(!start_with("waits", 65536, nullptr, 0), "a start that died on 64 GB not followed again");
    g_private_mb = 2000;
    programs_start_measure(true);
    g_private_mb = 9000;
    programs_start_closed();
    programs_start_measure(false);
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostDied,
          "the title after a close wrote over the death it put back");
    // create measures nothing
    CHECK(start_with(nullptr, 16384, nullptr), "no marker: not create");
    programs_start_measure(true);
    g_private_mb = 9000;
    programs_start_measure(false);
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "create wrote a start's cost");
    // a --prepare-shaders run (LONGSHOT_PREPARE_ONLY) with the marker there, which it removes (state_list_prepare): the
    // marker left aside, as the preparation's own process is in precompile_run. Taken, it braked the preparation's own loads
    // at the RAM's room and published an unfinished cache (the review of #3370)
    setenv_portable("LONGSHOT_PREPARE_ONLY", "1");
    CHECK(start_with("waits", 16384, nullptr), "a preparation took the waits' marker");
    CHECK(!start_by_marker, "a preparation braked at the RAM's room");
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "a preparation marked a start before the title");
    CHECK(start_with("lacked", 65536, nullptr), "a preparation took the lacked marker");
    // ... and where the compressed cache takes it to start all the same, it marks no start before the title
    setenv_portable("RX_VK_PROGRAM_CACHE_ZSTD", "1");
    start_with("waits", 65536, nullptr);
    unsetenv_portable("RX_VK_PROGRAM_CACHE_ZSTD");
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "a preparation with RX_VK_PROGRAM_CACHE_ZSTD marked a start before the title");
    // ... and with RX_VK_LOAD=start, its loads are not a start's: nothing measured
    CHECK(!start_with(nullptr, 16384, "start"), "RX_VK_LOAD=start lost in a preparation");
    g_private_mb = 2000;
    programs_start_measure(true);
    g_private_mb = 15000;
    programs_start_measure(false);
    CHECK(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "a preparation's loads measured as a start's cost");
    unsetenv_portable("LONGSHOT_PREPARE_ONLY");
    // the switch's start leaves no mark of its own
    CHECK(!start_with(nullptr, 16384, "start") &&
              load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "RX_VK_LOAD=start marked as a start the marker took");
    // the switch wins over both
    CHECK(!start_with("lacked", 16279, "start"), "RX_VK_LOAD=start lost to the RAM rule");
    CHECK(g_log.find("not followed") == std::string::npos, "RX_VK_LOAD=start, yet the marker logged as not followed");
    CHECK(start_with("waits", 16384, "create"), "RX_VK_LOAD=create lost to the waits' marker");
    std::remove(load_default::start_cost_path(g_marker).c_str());
    // Both writers use the real file: waits must win regardless of their order.
    std::remove(g_marker.c_str());
    census.load_pipes_cold = 501;
    programs_frames_note();
    CHECK(load_default::marker_kind(g_marker) == load_default::Marker::kLacked, "lacked marker not written");
    load_wait_note(3000LL * 1000000LL);
    CHECK(load_default::marker_kind(g_marker) == load_default::Marker::kWaits, "waits did not replace lacked");
    CHECK(load_default::marker_counts(load_default::marker_kind(g_marker), 32768), "waits not followed on 32 GB");
    std::remove(g_marker.c_str());
    wait_marked = false; lacked_marked = false; wait_long_ns = 0; wait_worst_ns = 0;
    load_wait_note(3000LL * 1000000LL);
    programs_frames_note();
    CHECK(load_default::marker_kind(g_marker) == load_default::Marker::kWaits, "lacked replaced waits");
    std::remove(g_marker.c_str());
    std::printf("load marker on small RAM: ok\n");
    return 0;
}
"""

PORTABLE_ENV = r"""
#include <cstring>
#ifdef _WIN32
static void setenv_portable(const char* k, const char* v) { _putenv_s(k, v); }
static void unsetenv_portable(const char* k) { _putenv_s(k, ""); }
#else
static void setenv_portable(const char* k, const char* v) { setenv(k, v, 1); }
static void unsetenv_portable(const char* k) { unsetenv(k); }
#endif
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    progs = (ROOT / "gpu/vk/vk_programs.cpp").read_text(encoding="utf-8")
    decide = block(progs, "void programs_load_decide(bool native_mesh) {")
    state = between(progs, "std::atomic<int64_t> wait_worst_ns", "void load_wait_note(int64_t ns) {")
    wait = block(progs, "void load_wait_note(int64_t ns) {")
    # (the lacked marker's log line says what the next start does on this PC's RAM, not start mode on every PC)
    note = block(progs, "void programs_frames_note() {")
    closed = block(progs, "void programs_start_closed() {")
    # (the brake: its state, and what precompile_run asks of it, with private_mb a stand-in)
    start_state = between(progs, "std::atomic<uint64_t> start_before_mb{0};", "}   // namespace")
    brake = "\n".join(block(progs, m) for m in ("bool programs_start_over() {", "void programs_start_brake() {",
                                                "void programs_start_measure(bool begin) {"))
    run = block((ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8"),
                "void precompile_run(void (*progress)(size_t done, size_t total)) {")
    # (precompile_run on the brake: the program read stops on it, no pipeline is taken after it, and a braked start writes
    # its cost and never says the notes were built whole, which would let create trust an unfinished cache)
    for need in ["}, plan.all, true, programs_start_over);", "bool braked = programs_start_over();",
                 "if (next.load() < total) next.store(total);", "if (braked) brake();",
                 "if (!braked && programs_start_over()) braked = true, brake();", "if (braked) programs_start_brake();",
                 "if (!gone_on && !braked && !prepare_stopped()) driver_env_note();",
                 "if (!gone_on && !braked && !prepare_stopped()) precompile_built_write(",
                 "if (!gone_on && !braked && !prepare_stopped() && (saved || pcache_in_file())) precompile_built_whole();"]:
        if need not in run:
            raise SystemExit("precompile_run does not brake a start that outgrew the RAM's room as it did: %r" % need)
    main_src = (ROOT / "gpu/vk/vk_main.cpp").read_text(encoding="utf-8")
    if "programs_start_closed();" not in block(main_src, "void mkwvk_close_asked(void) {"):
        raise SystemExit("mkwvk_close_asked does not tell a start closed before the title from one that died")
    if "marker_counts(load_default::Marker::kLacked, ram_total_mb())" not in note:
        raise SystemExit("programs_frames_note tells every PC its next start loads every listed program before the title")
    with tempfile.TemporaryDirectory(prefix="load-marker-ram-") as tmp:
        src = Path(tmp) / "decide.cpp"
        src.write_text(PRELUDE + PORTABLE_ENV + start_state + decide + "\n" + closed + "\n" + brake + "\n" + state + wait + "\n" +
                       note + "\n" + MAIN, encoding="utf-8")
        exe = Path(tmp) / "decide"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-pthread",
                        "-D_CRT_SECURE_NO_WARNINGS", "-I", str(ROOT / "gpu/vk"), str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe), tmp], check=True, timeout=60)
        for when in ("close-before-arm", "close-in-title", "close-in-brake", "close-keeps-brake"):
            subprocess.run([str(exe), tmp, when], check=True, timeout=60)


if __name__ == "__main__":
    main()
