// The load default against longshot_load_start.txt on a small-RAM PC (vk_programs.cpp programs_load_decide, the start's
// brake and the safety net; cut): a start that outgrew the RAM's room is braked and leaves no marker that loads it all again.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include "load_default.h"
#include "compute_gate.h"
#include "setting_text.h"
using mkwvk::setting_word;
// (the program_load setting as the game sets it from RX_VK_LOAD: create its Create (1), start its Start (2), else Auto)
struct { int program_load = 0; } g_settings;
static const auto& settings_start() {
    const char* e = std::getenv("RX_VK_LOAD");
    g_settings.program_load = e && !std::strcmp(e, "create") ? 1 : e && !std::strcmp(e, "start") ? 2 : 0;
    return g_settings;
}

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
// Linux's free RAM can collapse even before the process's own growth reaches its budget.
static uint64_t g_available_mb = UINT64_MAX;
static std::atomic<int64_t> g_clock_ns{0};
static std::atomic<unsigned> g_probe_count{0};
static std::atomic<bool> g_block_probe{false}, g_probe_entered{false}, g_probe_release{false};
uint64_t probe_load_ram_mb() {
    const unsigned n = ++g_probe_count;
    if (n == 1 && g_block_probe.load()) {
        g_probe_entered = true;
        while (!g_probe_release.load()) std::this_thread::yield();
    }
    return g_available_mb;
}
int64_t now_ns() { return g_clock_ns.load(); }
struct NewNothrow { ~NewNothrow() {} };

// (what runs on another thread as the render thread reads the private memory: the window's close, at that point)
static void (*g_on_sample)() = nullptr;
uint64_t private_mb() {
    if (void (*f)() = g_on_sample) g_on_sample = nullptr, f();
    return g_private_mb;
}
bool precompile_wanted() { return true; }
bool programs_load_at_create() { return load_mode.load() == 1; }
struct { std::atomic<long long> load_pipes_cold{0}, load_computes_cold{0}; } census;

#ifdef _WIN32
static void setenv_portable(const char* k, const char* v) { _putenv_s(k, v); }
static void unsetenv_portable(const char* k) { _putenv_s(k, ""); }
#else
static void setenv_portable(const char* k, const char* v) { setenv(k, v, 1); }
static void unsetenv_portable(const char* k) { unsetenv(k); }
#endif
#include "cut/load_marker_decide.inc"

#define NEED(c, why) do { if (!(c)) { std::fprintf(stderr, "FAIL: %s\n", why); std::exit(1); } } while (0)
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
        NEED(!start_with("waits", 16384, nullptr, 900), "the waits' marker not followed with a 900 MB start");
        NEED(cost_now() == 900, "a start armed after the close: its 0 left for the next start");
        NEED(!start_with("waits", 16384, nullptr), "the waits' marker not followed with no start measured");
        NEED(cost_now() == load_default::kCostNone, "a first start armed after the close: its 0 left for the next start");
        g_private_mb = 2000;
        programs_start_measure(true);
        g_private_mb = 2500;
        programs_start_measure(false);   // (the title reached after the close: a part of the loads, not a start's cost)
        NEED(cost_now() == load_default::kCostNone, "the title after the close wrote what a part of the loads took");
    } else if (when == "close-in-title") {   // (the close between the title's read of the private memory and its write)
        NEED(!start_with("waits", 16384, nullptr, 900) && cost_now() == load_default::kCostDied, "the start not armed");
        g_private_mb = 2000;
        programs_start_measure(true);
        g_private_mb = 2500;
        g_on_sample = close_on_window_thread;
        programs_start_measure(false);
        NEED(cost_now() == 900, "the title wrote over what the close put back");
    } else if (when == "close-in-brake") {   // (the same against the brake's)
        NEED(!start_with("waits", 16384, nullptr, 900) && cost_now() == load_default::kCostDied, "the start not armed");
        g_private_mb = 2000;
        programs_start_measure(true);
        g_private_mb = 3100;
        NEED(programs_start_over(), "not braked past the RAM's room");
        g_on_sample = close_on_window_thread;
        programs_start_brake();
        NEED(cost_now() == 900, "the brake wrote over what the close put back");
    } else if (when == "close-keeps-brake") {   // (the loads the close waits for, up to 10 s, still stop at the RAM's room)
        NEED(!start_with("waits", 16384, nullptr, 900) && cost_now() == load_default::kCostDied, "the start not armed");
        g_private_mb = 2000;
        programs_start_measure(true);
        close_on_window_thread();
        g_private_mb = 3100;
        NEED(programs_start_over(), "a close let the loads it waits for run past the RAM's room");
        programs_start_brake();
        NEED(cost_now() == 900, "the brake wrote over what the close put back");
    } else {
        return 2;
    }
    std::printf("load marker on small RAM, %s: ok\n", when.c_str());
    return 0;
}
static int fixture_main(int argc, char** argv) {
    if (argc != 2 && argc != 3) return 2;
    g_marker = std::string(argv[1]) + "/longshot_load_start.txt";
    unsetenv_portable("RX_VK_PROGRAM_CACHE_ZSTD");
    if (argc == 3) return race(argv[2]);
    NEED(start_with(nullptr, 16279, nullptr), "no marker: not create");
    // the bug: a settings change's marker on a 16 GB PC took every later start to start mode
    NEED(start_with("lacked", 16279, nullptr),
          "a marker left by loads that found listed pipelines in no cache took a 16 GB PC's start to start mode");
    NEED(g_log.find("not followed: 16279 MB of RAM") != std::string::npos, "the marker not followed, and not logged");
    NEED(start_with("lacked", 8192, nullptr), "the same on 8 GB");
    NEED(start_with("lacked", 20480, nullptr), "the same on 20 GB");
    NEED(start_with("lacked", 24576, nullptr), "the same on 24 GB, with no start measured");
    // with room for start, or with the RAM not known, it is followed as before
    NEED(!start_with("lacked", 32768, nullptr), "the lacked marker not followed on 32 GB");
    NEED(g_log.find("not followed") == std::string::npos, "the lacked marker followed, but logged as not followed");
    NEED(!start_with("lacked", 0, nullptr), "the lacked marker not followed where the RAM is not known");
    // ... and with what this PC's own start took: 900 MB fits 16 GB, the RTX 5080's 11.7 GB fits 32 GB and not 24
    NEED(!start_with("lacked", 16384, nullptr, 900), "a small measured start not followed on 16 GB");
    NEED(start_with("lacked", 24576, nullptr, 11700), "an 11.7 GB start followed on 24 GB");
    NEED(g_log.find("11700 MB at this install's last such start") != std::string::npos, "the measured start not logged");
    NEED(!start_with("lacked", 32768, nullptr, 11700), "an 11.7 GB start not followed on 32 GB");
    // the waits' marker with no start measured: followed once, which says so first
    NEED(!start_with("waits", 16384, nullptr), "the waits' marker not followed on 16 GB with no start measured");
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostDied,
          "a start the marker took left no mark before it began");
    // ... and its loads are braked at the RAM's room (programs_start_over): 16384 - 15360 MB
    NEED(start_by_marker && start_room_mb == 1024, "a start the marker took is not braked at the RAM's room");
    // closed in order before the title (the review of #3370): not a start that died; no cost found at its start, none after
    programs_start_closed();
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "a start closed before the title left the mark of one that died");
    NEED(!start_with("waits", 16384, nullptr), "the waits' marker not followed again after a start closed before the title");
    // ... and with a cost found at its start, that cost again
    NEED(!start_with("waits", 16384, nullptr, 900), "a small measured start not followed on 16 GB");
    programs_start_closed();
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 900,
          "a start closed before the title did not put back the cost found at its start");
    programs_start_closed();   // (once: a second close changes nothing)
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 900, "a second close changed the cost");
    NEED(!start_with("waits", 16384, nullptr), "the waits' marker with no start measured");
    // that start died before the title (a 16 GB laptop ran out of memory): the next is create, and says why
    NEED(start_with("waits", 16384, nullptr, 0), "the waits' marker followed again after a start that died");
    NEED(g_log.find("did not reach the title") != std::string::npos, "the start that died not logged");
    // ... but where the RAM has room for start (kStartMb), a start that died there was not short of memory (a driver's
    // crash, a power cut): followed again (the review of #3370), as where the RAM is not known
    NEED(!start_with("waits", 65536, nullptr, 0), "a start that died on 64 GB: the marker never followed again");
    // closed before the title, that retried start puts the death back, not its number (UINT32_MAX MB, which no RAM has
    // room for: the marker never followed again)
    programs_start_closed();
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostDied,
          "a close after a retried start that died did not put the death back");
    NEED(load_default::marker_counts(load_default::Marker::kWaits, 65536,
                                      load_default::start_cost_read(load_default::start_cost_path(g_marker))),
          "after that close, the marker never followed again on 64 GB");
    NEED(!start_with("lacked", 32768, nullptr, 0), "a start that died on 32 GB: the lacked marker never followed again");
    NEED(!start_with("waits", 0, nullptr, 0), "a start that died, the RAM not known: the marker never followed again");
    NEED(start_with("lacked", 24576, nullptr, 0), "a start that died on 24 GB (no room for kStartMb) followed again");
    // measured: where it fits
    NEED(!start_with("waits", 16384, nullptr, 900), "a small measured start not followed on 16 GB");
    NEED(start_with("waits", 16384, nullptr, 11700), "an 11.7 GB start followed on 16 GB");
    NEED(!start_with("waits", 65536, nullptr), "the waits' marker not followed on 64 GB");
    // Windows (the review of #3370): a start past the RAM spills into the page file, where Linux's OOM killer ends the
    // process (an RX 6600 with 16 GB held 19 GB of private memory at the title, and played). The waits' marker (an RX 580
    // with 16 GB, whose loads at create wait seconds) is followed there on any RAM, a cost measured or not, and not braked
    on_windows = true;
    NEED(!start_with("waits", 16279, nullptr, 920), "Windows, 16 GB: the waits' marker not followed after a braked start");
    NEED(!start_by_marker, "Windows: a start the waits' marker took is braked at the RAM's room");
    NEED(!start_with("waits", 16279, nullptr, 0), "Windows, 16 GB: the waits' marker not followed after a start that died");
    NEED(!start_with("waits", 16279, nullptr), "Windows, 16 GB: the waits' marker not followed with no start measured");
    NEED(!start_by_marker, "Windows: a first start the waits' marker took is braked");
    // ... the lacked marker (a settings change; an Arc A750 at 16 GB stayed minutes on its start-up screen) as on Linux
    NEED(start_with("lacked", 16279, nullptr), "Windows, 16 GB: the lacked marker followed with no room");
    NEED(!start_with("lacked", 32768, nullptr) && start_by_marker && start_room_mb == 17408,
          "Windows, 32 GB: a start the lacked marker took is not braked at the RAM's room");
    on_windows = false;
    NEED(start_with("waits", 16279, nullptr, 920), "Linux, 16 GB: the waits' marker followed after a braked start");
    // the brake (programs_start_over, programs_start_brake; precompile_run stops its loads on them): a first start the waits'
    // marker took on 16 GB, 1024 MB of room
    NEED(!start_with("waits", 16384, nullptr) && start_by_marker && start_room_mb == 1024, "the brake not armed");
    g_private_mb = 2000;
    programs_start_measure(true);
    g_private_mb = 3024;
    NEED(!programs_start_over(), "braked at the room, not past it");
    g_private_mb = 3025;
    NEED(programs_start_over(), "not braked past the RAM's room");
    // once past it, past it: memory let go after the stop (a large temporary buffer freed as the loading threads join) must
    // not make precompile_run take a stopped load for a whole one (the review of #3370)
    g_private_mb = 2900;
    NEED(programs_start_over(), "the brake let go when private memory fell back under the room");
    programs_start_brake();
    // (what start would have taken is more than the room: at least room + 1, whatever the private memory says now)
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 1025, "the brake's cost not room + 1");
    programs_start_closed();
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 1025, "a close after the brake undid it");
    programs_start_measure(false);   // (the title, pipeline_cache_play: the braked start already wrote its cost)
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 1025, "the title overwrote the brake's cost");
    // ... a new start begins with nothing past the room
    NEED(!start_with("waits", 16384, nullptr), "the brake not armed again");
    g_private_mb = 2000;
    programs_start_measure(true);
    NEED(!programs_start_over(), "a new start begun past the room");
    g_private_mb = 9000;
    NEED(programs_start_over(), "not braked past the RAM's room");
    programs_start_brake();
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 7000, "the brake's cost not what it took");
    // Another process, the desktop, or the driver's allocations can exhaust available RAM
    // while the game's private growth is still inside the nominal startup budget.
    NEED(!start_with("lacked", 32768, nullptr, 12000), "32 GB: the preload marker not followed");
    g_private_mb = 10000;
    g_available_mb = 20000;
    programs_start_measure(true);
    NEED(!programs_start_over(), "healthy headroom should not brake");
    g_available_mb = compute_gate::kReserveMB;
    g_clock_ns += 250000000;
    NEED(!programs_start_over(), "exactly the compiler reserve should not brake");
    g_available_mb = UINT64_MAX;
    g_clock_ns += 250000000;
    NEED(!programs_start_over(), "unknown headroom should not brake");
    g_private_mb = 18000;  // 8 GB growth < 17 GB budget
    g_available_mb = 3072;
    g_clock_ns += 250000000;
    g_probe_count = 0;
    g_block_probe = true;
    g_probe_entered = false;
    g_probe_release = false;
    // Hold the first cache reader in the OS probe, then advance the clock past the old throttle deadline.
    // The other 15 readers must not begin another probe while the first one owns it.
    std::atomic<bool> owner_returned{false};
    std::thread owner([&] {
        (void)programs_start_over();
        owner_returned = true;
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!g_probe_entered.load() && !owner_returned.load() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
    if (!g_probe_entered.load()) {
        // A missing probe must fail the fixture instead of leaving it waiting for a thread that already returned.
        NEED(owner_returned.load(), "timed out waiting for the first cache reader's RAM probe");
        owner.join();
        NEED(false, "first cache reader returned without making a RAM probe");
    }
    g_clock_ns += 250000000;
    std::vector<std::thread> readers;
    for (unsigned i = 1; i < 16; ++i) readers.emplace_back([] { (void)programs_start_over(); });
    for (auto& reader : readers) reader.join();
    const unsigned probes = g_probe_count.load();
    g_probe_release = true;
    owner.join();
    g_block_probe = false;
    NEED(probes == 1 && g_probe_count == 1, "concurrent cache readers must make one RAM probe even after its deadline");
    NEED(programs_start_over(), "Linux startup kept preloading under low system RAM");
    g_available_mb = 16000;
    NEED(programs_start_over(), "the pressure brake did not stay latched");
    programs_start_brake();
    NEED(cost_now() == 12000, "temporary pressure overwrote the last measured startup cost");
    NEED(start_with("lacked", 32768, "create", (long)cost_now()), "explicit create was not respected");
    setenv_portable("RX_VK_PROGRAM_CACHE_ZSTD", "1");
    NEED(!start_with("lacked", 32768, nullptr, (long)cost_now()) && start_by_marker,
         "compressed cache should preserve the marker and its brake");
    programs_start_closed();
    unsetenv_portable("RX_VK_PROGRAM_CACHE_ZSTD");
    NEED(start_with("lacked", 32768, nullptr, (long)cost_now()), "next automatic startup did not skip preload");
    NEED(!start_with("lacked", 32768, nullptr, (long)cost_now()), "later healthy startup still cannot reconsider preload");
    programs_start_closed();
    // The first-ever measurement must also remain absent after a temporary pressure stop.
    NEED(!start_with("lacked", 32768, nullptr), "unmeasured automatic preload not followed");
    g_private_mb = 2000;
    g_available_mb = 3072;
    programs_start_measure(true);
    NEED(programs_start_over(), "low initial headroom did not brake");
    programs_start_brake();
    NEED(cost_now() == load_default::kCostNone, "temporary pressure wrote a cost where none was measured");
    NEED(start_with("lacked", 32768, nullptr), "unmeasured pressure stop did not skip the next start");
    NEED(!start_with("lacked", 32768, nullptr), "unmeasured pressure stop disabled later preload");
    programs_start_closed();
    g_available_mb = UINT64_MAX;
    // a start that reaches the title writes what its loads took (at least 1 MB)
    NEED(!start_with("waits", 65536, nullptr), "the waits' marker not followed on 64 GB");
    g_private_mb = 2000;
    programs_start_measure(true);
    g_private_mb = 14000;
    NEED(!programs_start_over(), "braked inside 50 GB of room");
    programs_start_measure(false);
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 12000, "the start's cost not measured");
    programs_start_closed();
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 12000, "a close after the title undid it");
    NEED(!start_with("waits", 65536, nullptr), "the waits' marker not followed on 64 GB");
    g_private_mb = 2000;
    programs_start_measure(true);
    g_private_mb = 1900;
    programs_start_measure(false);
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == 1, "a start that let memory go not 1 MB");
    // a close during the loads, then the render thread reaching the title while the close waits for them: the title must
    // not write a part of the loads over what the close put back
    NEED(!start_with("waits", 65536, nullptr, 0), "a start that died on 64 GB not followed again");
    g_private_mb = 2000;
    programs_start_measure(true);
    g_private_mb = 9000;
    programs_start_closed();
    programs_start_measure(false);
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostDied,
          "the title after a close wrote over the death it put back");
    // create measures nothing
    NEED(start_with(nullptr, 16384, nullptr), "no marker: not create");
    programs_start_measure(true);
    g_private_mb = 9000;
    programs_start_measure(false);
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "create wrote a start's cost");
    // a --prepare-shaders run (LONGSHOT_PREPARE_ONLY) with the marker there, which it removes (state_list_prepare): the
    // marker left aside, as the preparation's own process is in precompile_run. Taken, it braked the preparation's own loads
    // at the RAM's room and published an unfinished cache (the review of #3370)
    setenv_portable("LONGSHOT_PREPARE_ONLY", "1");
    NEED(start_with("waits", 16384, nullptr), "a preparation took the waits' marker");
    NEED(!start_by_marker, "a preparation braked at the RAM's room");
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "a preparation marked a start before the title");
    NEED(start_with("lacked", 65536, nullptr), "a preparation took the lacked marker");
    // ... and where the compressed cache takes it to start all the same, it marks no start before the title
    setenv_portable("RX_VK_PROGRAM_CACHE_ZSTD", "1");
    start_with("waits", 65536, nullptr);
    unsetenv_portable("RX_VK_PROGRAM_CACHE_ZSTD");
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "a preparation with RX_VK_PROGRAM_CACHE_ZSTD marked a start before the title");
    // ... and with RX_VK_LOAD=start, its loads are not a start's: nothing measured
    NEED(!start_with(nullptr, 16384, "start"), "RX_VK_LOAD=start lost in a preparation");
    g_private_mb = 2000;
    programs_start_measure(true);
    g_private_mb = 15000;
    programs_start_measure(false);
    NEED(load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "a preparation's loads measured as a start's cost");
    unsetenv_portable("LONGSHOT_PREPARE_ONLY");
    // the switch's start leaves no mark of its own
    NEED(!start_with(nullptr, 16384, "start") &&
              load_default::start_cost_read(load_default::start_cost_path(g_marker)) == load_default::kCostNone,
          "RX_VK_LOAD=start marked as a start the marker took");
    // the switch wins over both
    NEED(!start_with("lacked", 16279, "start"), "RX_VK_LOAD=start lost to the RAM rule");
    NEED(g_log.find("not followed") == std::string::npos, "RX_VK_LOAD=start, yet the marker logged as not followed");
    NEED(start_with("waits", 16384, "create"), "RX_VK_LOAD=create lost to the waits' marker");
    std::remove(load_default::start_cost_path(g_marker).c_str());
    // Both writers use the real file: waits must win regardless of their order.
    std::remove(g_marker.c_str());
    census.load_pipes_cold = 501;
    programs_frames_note();
    NEED(load_default::marker_kind(g_marker) == load_default::Marker::kLacked, "lacked marker not written");
    load_wait_note(3000LL * 1000000LL);
    NEED(load_default::marker_kind(g_marker) == load_default::Marker::kWaits, "waits did not replace lacked");
    NEED(load_default::marker_counts(load_default::marker_kind(g_marker), 32768), "waits not followed on 32 GB");
    std::remove(g_marker.c_str());
    wait_marked = false; lacked_marked = false; wait_long_ns = 0; wait_worst_ns = 0;
    load_wait_note(3000LL * 1000000LL);
    programs_frames_note();
    NEED(load_default::marker_kind(g_marker) == load_default::Marker::kWaits, "lacked replaced waits");
    std::remove(g_marker.c_str());
    std::printf("load marker on small RAM: ok\n");
    return 0;
}


static int run_case(const char* arg) {   // (folder, or folder|when)
    std::string a = arg, b;
    if (a.find(',') != std::string::npos) b = a.substr(a.find(',') + 1), a = a.substr(0, a.find(','));
    char* argv[] = {nullptr, a.data(), b.data()};
    return fixture_main(b.empty() ? 2 : 3, argv);
}

TEST_CASE("the load default against the marker on a small-RAM PC, and a start closed early") {
    for (const char* when : {"", "close-before-arm", "close-in-title", "close-in-brake", "close-keeps-brake"}) {
        CAPTURE(when);
        TempDir tmp;
        const SelfRun r = run_self(tmp.path.string() + (*when ? std::string(",") + when : ""));
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("precompile_run brakes a start that outgrew the RAM's room; a close before the title is told apart") {
    const std::string run = src_block(read_repo_file("gpu/vk/vk_draw.cpp"), "void precompile_run(void (*progress)(size_t done, size_t total)) {");
    for (const char* h : {"}, plan.all, true, programs_start_over);", "bool braked = programs_start_over();", "if (next.load() < total) next.store(total);",
                          "if (braked) brake();", "if (!braked && programs_start_over()) braked = true, brake();", "if (braked) programs_start_brake();",
                          "if (!gone_on && !braked && !prepare_stopped()) driver_env_note();",
                          "if (!gone_on && !braked && !prepare_stopped()) precompile_built_write(",
                          "if (!gone_on && !braked && !prepare_stopped() && (saved || pcache_in_file())) precompile_built_whole();"})
        CHECK_MESSAGE(src_has(run, h), "lacks ", h);
    CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_main.cpp"), "void mkwvk_close_asked(void) {"), "programs_start_closed();"));
    CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_programs.cpp"), "void programs_frames_note() {"),
                  "marker_counts(load_default::Marker::kLacked, ram_total_mb())"));
}

LS_SELF_MAIN(run_case)
