// The load default's safety net under memory pressure (vk_programs.cpp load_wait_note and its state, cut) with a fixture
// clock and log: a wait ending with a fresh low-RAM sample counts toward neither the marker nor the strike, said once; with
// RAM to spare or no fresh sample a long session still leaves the marker. Each case in a fresh folder and process.
#include "self_run.h"
#include "std_all.h"

#include "gpu/vk/load_default.h"
#ifdef __linux__
#include "gpu/vk/compute_gate.h"
#endif

#define NEED(c) do { if (!(c)) { std::fprintf(stderr, "CHECK failed line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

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
#include "cut/load_wait_note.inc"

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

static int fixture_main(int argc, char** argv) {
    NEED(argc == 2);
    const std::string c = argv[1];
    NEED(!marker() && !strike());
    if (c == "short") {
        // 3 s of long waits, every one under the reserve (a session played while other programs held the RAM: waits 17-30
        // times longer, 2,034 ms of them in one session on a 32 GB PC): no marker, no strike, one line with the figures
        sample_ram(kShortMb);
        waits(30, 100);
        NEED(!marker() && !strike());
        NEED(wait_short_ns == 3000000000LL && wait_unfiltered_ns == 3000000000LL);
        char want[128];
        std::snprintf(want, sizeof want, "%llu MB of RAM available", (unsigned long long)kShortMb);
        NEED(lines.size() == 1 && lines_with(want) == 1);
        std::snprintf(want, sizeof want, "under %llu MB", (unsigned long long)kReserveMb);
        NEED(lines_with(want) == 1 && lines_with("not counted") == 1);
        // Sub-20 ms waits leave both totals unchanged and skip the sample.
        const int reads = clock_reads;
        waits(50, 10);
        NEED(clock_reads == reads && !marker() && !strike());
        NEED(wait_short_ns == 3000000000LL && wait_unfiltered_ns == 3000000000LL);
    } else if (c == "room") {
        // the same waits with RAM to spare: the strike past kStrikeMs, the marker past kNowMs in this one session
        sample_ram(kRoomMb);
        waits(6, 100);
        NEED(strike() && !marker());
        waits(15, 100);
        NEED(marker() && lines_with("longshot_load_start.txt") == 1 && lines_with("not counted") == 0);
    } else if (c == "unknown") {
        // Missing and failed samples both leave the waits eligible.
        waits(1, 100);
        sample_ram(kShortMb);
        sample_ram(UINT64_MAX);
        waits(20, 100);
        NEED(marker() && lines_with("not counted") == 0);
    } else if (c == "stale") {
        sample_ram(0);
        clock_ms += 500;
        waits(1, 100);
        NEED(wait_short_ns == 100000000LL);
        ++clock_ms;
        waits(21, 100);
        NEED(marker() && wait_short_ns == 100000000LL);
    } else if (c == "mixed") {
        // waits while RAM was short add nothing to the ones that count, nor to the longest: 1.6 s short, then 1.5 s with room
        // is a strike only
        sample_ram(kShortMb);
        waits(4, 400);
        sample_ram(kRoomMb);
        waits(15, 100);
        NEED(strike() && !marker());
        waits(6, 100);   // (2.1 s with room: the marker, its line saying what counted)
        NEED(marker() && lines_with("for 2100 ms") == 1 && lines_with("the longest 100 ms") == 2 && lines_with("not counted") == 1);
    } else if (c == "edge") {
        // just under the reserve is short; at it, there is room
        sample_ram(kReserveMb - 1);
        waits(21, 100);
        NEED(!marker() && !strike());
        sample_ram(kReserveMb);
        waits(21, 100);
        NEED(marker());
    } else if (c == "struck") {
        // the session before this one left a strike: short waits past kStrikeMs still leave nothing
        struck_last_session = true;
        sample_ram(kShortMb);
        waits(10, 100);
        NEED(!marker());
        sample_ram(kRoomMb);
        waits(6, 100);
        NEED(marker());
#ifdef __linux__
    } else if (c == "cache-heavy" || c == "cgroup-short") {
        const bool cache_heavy = c == "cache-heavy";
        using compute_gate::CgroupRoom;
        const auto raw = compute_gate::cgroup_memory("membership", "cgroups");
        const auto adjusted = compute_gate::cgroup_memory("membership", "cgroups", CgroupRoom::ReclaimFileCache);
        NEED(raw.limit_mb == 16384 && raw.available_mb == 1024);
        NEED(adjusted.available_mb == (cache_heavy ? 3048u : 1160u));
        sample_ram(adjusted.available_mb);
        waits(21, 100);
        NEED(marker() == cache_heavy);
        NEED(strike() == cache_heavy);
#endif
    } else {
        NEED(!"a known case");
    }
    std::printf("load_wait_pressure %s: ok\n", c.c_str());
    return 0;
}

static int run_case(const char* arg) {   // (case|folder: run in the folder)
    std::string a = arg;
    const std::string folder = a.substr(a.find(',') + 1);
    a = a.substr(0, a.find(','));
    std::filesystem::current_path(folder);
    char* argv[] = {nullptr, a.data()};
    return fixture_main(2, argv);
}

static void cgroups(const std::filesystem::path& f, bool cache_heavy) {   // (a game slice inside a slice, file cache to reclaim)
    write_file((f / "membership").string(), "0::/slice/game\n", 15);
    const uint64_t mib = 1ull << 20;
    struct G { const char* name; uint64_t limit, used, active, inactive; };
    for (const G& g : {G{"slice", 32768, 31744, cache_heavy ? 2048u : 128u, cache_heavy ? 3072u : 32u},
                       G{"slice/game", 16384, cache_heavy ? 15360u : 14336u, cache_heavy ? 1024u : 32u, cache_heavy ? 1024u : 16u}}) {
        const auto p = f / "cgroups" / g.name;
        std::filesystem::create_directories(p);
        auto put = [&](const char* name, const std::string& t) { write_file((p / name).string(), t.data(), t.size()); };
        put("memory.max", std::to_string(g.limit * mib) + "\n");
        put("memory.current", std::to_string(g.used * mib) + "\n");
        put("memory.stat", "active_file " + std::to_string(g.active * mib) + "\ninactive_file " + std::to_string(g.inactive * mib) +
                               "\nfile_dirty " + std::to_string(16 * mib) + "\nfile_writeback " + std::to_string(8 * mib) + "\n");
    }
}

TEST_CASE("load_wait_note under memory pressure") {
    TempDir tmp;
    std::vector<std::string> cases = {"short", "room", "unknown", "stale", "mixed", "struck", "edge"};
#ifdef __linux__
    cases.push_back("cache-heavy"), cases.push_back("cgroup-short");
#endif
    for (const std::string& c : cases) {
        CAPTURE(c);
        const auto folder = tmp.path / c;
        std::filesystem::create_directories(folder);
        if (c == "cache-heavy" || c == "cgroup-short") cgroups(folder, c == "cache-heavy");
        const SelfRun r = run_self(c + "," + folder.string());
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)
