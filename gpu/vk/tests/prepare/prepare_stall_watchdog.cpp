// The --prepare-shaders run's watchdog (vk_main.cpp prepare_watchdog, cut; #2107, #2186): while nothing moves it says what it waits
// on, and after RX_VK_PREPARE_STALL_S it writes longshot_prepare_skipped and exits 4; a compile with a CPU at work gets three
// times the limit (twelve on Mesa's Intel driver), the pipeline cache's save twice when workers were left in the driver.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <filesystem>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
static void Sleep(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
#endif
// (the watchdog's clock, its CPU time and its look run this many times fast (cuts.toml's replace): every limit, sleep and
// bound below is in the watchdog's seconds, a quarter of real ones)
static constexpr int64_t kClockScale = 4;
static void sleep_ms(unsigned ms) { Sleep((unsigned)(ms / kClockScale)); }
struct MkwVkHost { void (*log)(const char*); void (*log_flush)(void); };
int64_t steady_ms();   // (cut/stall_log.inc, on the watchdog's clock)
// (each line says when, in the watchdog's ms after the case began: the check times a stop inside the case, not around its process)
static int64_t case_t0;
static void host_log(const char* s) { std::printf("[log %lld] %s\n", (long long)(steady_ms() - case_t0), s); std::fflush(stdout); }
static void host_flush() { std::fflush(stdout); }
static const MkwVkHost host_v{host_log, host_flush};
const MkwVkHost* host = &host_v;
static int faults;
static bool left, compiling, long_compiles, ends_when_asked;
int driver_faults() { return faults; }
bool prepare_left_workers() { return left; }
void prepare_compiled_seen();
static std::atomic<int> asked{0};
bool prepare_compiling() {
    if (ends_when_asked && compiling && ++asked == 3) prepare_compiled_seen(), compiling = false;
    return compiling;
}
bool prepare_long_compiles() { return long_compiles; }
static std::string case_name;
std::string skipped_path() { return std::string(std::getenv("FIXTURE_SKIPPED")) + "-" + case_name; }
#include "cut/stall_level.inc"
;
std::atomic<int64_t> last_log_ms{0};
#include "cut/stall_log.inc"
#include "cut/stall_watchdog.inc"

// (RX_VK_PREPARE_STALL_S=2, in the watchdog's fast seconds: parts stop at 2 s, a busy compile at 6 s (24 s on Intel), a risky save at 4 s)
static int run_case(const std::string& c) {
    case_name = c, case_t0 = steady_ms();
    if (c == "fault") faults = 1;
    if (c == "save-left") left = true;
    if (c == "stuck-compile" || c == "busy-compile" || c == "busy-compile-intel" || c == "ends-between-reads") compiling = true;
    if (c == "ends-between-reads") ends_when_asked = true;
    if (c == "busy-compile-intel") long_compiles = true;
    prepare_watchdog();
    std::atomic<bool> done{false};
    std::vector<std::thread> burn;   // (a CPU at work: the process's CPU time is what the watchdog reads)
    const auto spin = [&] { volatile uint64_t x = 0; while (!done.load(std::memory_order_relaxed)) x = x + 1; };
    const auto busy = [&](int n) { for (int i = 0; i < n; i++) burn.emplace_back(spin); };
    const auto end = [&](int code) { done = true; for (auto& t : burn) t.join(); return code; };
    if (c == "stuck" || c == "fault" || c == "stuck-compile") return prepare_moved(1, 5, 10), sleep_ms(10000), 8;   // (ended first)
    if (c == "moving") {
        for (size_t i = 1; i <= 12; i++) prepare_moved(0, i, 100), sleep_ms(250);
        return 0;
    }
    if (c == "compiling") {   // (the count stands, but the driver's compiles end: a compute program's variants, one worker each)
        prepare_moved(0, 5, 100);
        for (int i = 0; i < 16; i++) prepare_compiled_seen(), sleep_ms(250);
        return 0;
    }
    if (c == "ends-between-reads") return busy(4), prepare_moved(0, 5, 100), sleep_ms(4000), end(0);
    if (c == "busy-compile") return busy(4), prepare_moved(0, 5, 100), sleep_ms(12000), end(8);   // (ended at 6 s first)
    if (c == "busy-compile-intel") return busy(4), prepare_moved(0, 5, 100), sleep_ms(7000), end(0);   // (past busy-compile's 6 s)
    if (c == "save") return prepare_moved(3, 0, 0), sleep_ms(4000), 0;   // (a long save, nothing left in the driver: never stopped)
    if (c == "save-left") return prepare_moved(3, 0, 0), sleep_ms(10000), 8;   // (left in the driver: stopped at twice the limit)
    if (c == "end") prepare_end(0);   // (a run that left workers: done, ended at once)
    if (c == "busy-stuck" || c == "busy-moving") {   // (other lines every 200 ms, as the pipeline steps' own progress lines)
        std::thread([] { for (;;) logf("vk: predicted pipelines: progress line"), sleep_ms(200); }).detach();
        if (c == "busy-stuck") return prepare_moved(1, 5, 10), sleep_ms(10000), 8;   // (what it waits on is still said; it stops)
        for (size_t i = 1; i <= 12; i++) prepare_moved(1, i, 100), sleep_ms(250);   // (moving: the steps' own lines say it)
        std::fflush(stdout);
        std::_Exit(0);
    }
    return 9;
}

TEST_CASE("the watchdog: what it says, when it stops") {
    // (stop: the limit, in the watchdog's seconds, that a case ending 4 is stopped at)
    const struct { const char* name; int code, stop; std::vector<const char*> need, never; } cases[] = {
        {"stuck", 4, 2, {"waiting on the GPU driver or the disk", "the predicted pipelines (5 of 10)", "STOPPED: nothing moved for 2 s"}, {"faulted"}},
        {"fault", 4, 2, {"faulted 1 time so far", "waiting on the GPU driver, which faulted (above)", "after it faulted (above)", "STOPPED: nothing moved for 2 s"}, {}},
        {"moving", 0, 0, {"still working on the shader programs"}, {"STOPPED", "waiting:"}},
        {"compiling", 0, 0, {}, {"STOPPED", "waiting:"}},
        {"stuck-compile", 4, 2, {"Stopped at 2 s", "STOPPED: nothing moved for 2 s"}, {"a CPU busy", "Stopped at 6 s"}},   // (no CPU at work)
        {"busy-compile", 4, 6, {"Stopped at 6 s", "which is compiling (a CPU busy)", "STOPPED: nothing moved for 6 s"}, {"Stopped at 24 s"}},
        {"busy-compile-intel", 0, 0, {"Stopped at 24 s", "which is compiling (a CPU busy)"}, {"STOPPED"}},
        {"ends-between-reads", 0, 0, {"which is compiling (a CPU busy)"}, {"STOPPED"}},
        {"save", 0, 0, {"still writing the pipeline cache's save", "this is the disk"}, {"STOPPED", "(3 s)", "(4 s)"}},
        {"save-left", 4, 4, {"which still has pipelines it did not finish", "(2 s)", "Stopped at 4 s", "STOPPED: the pipeline cache's save waited 4 s"}, {}},
        {"end", 0, 0, {"@@done shaders"}, {"STOPPED"}},
        {"busy-stuck", 4, 2, {"waiting: nothing in the predicted pipelines has finished", "STOPPED: nothing moved for 2 s"}, {}},
        {"busy-moving", 0, 0, {"progress line"}, {"still working", "waiting:", "STOPPED"}}};
    TempDir tmp;
    ScopedEnv a("RX_VK_PREPARE_STALL_S", "2"), b("RX_VK_PREPARE_STATUS_S", "1"), d("FIXTURE_SKIPPED", (tmp / "skipped").c_str());
    const size_t n = std::size(cases);
    std::vector<SelfRun> runs(n);
    const auto run = [&](size_t i) { runs[i] = run_self(cases[i].name); };
    // (each case is its own process, the watchdog reads its own CPU time. The rest all at once; the three that keep 4 CPUs
    // busy one after another, after them: all together, on a CI runner's few CPUs, a busy one's CPU read as idle and the
    // others' watchdogs woke late)
    const auto keeps_cpus_busy = [&](size_t i) {
        const std::string c = cases[i].name;
        return c == "busy-compile" || c == "busy-compile-intel" || c == "ends-between-reads";
    };
    std::vector<std::thread> ts;
    for (size_t i = 0; i < n; i++)
        if (!keeps_cpus_busy(i)) ts.emplace_back(run, i);
    for (auto& t : ts) t.join();
    for (size_t i = 0; i < n; i++)
        if (keeps_cpus_busy(i)) run(i);
    for (size_t i = 0; i < n; i++) {
        const auto& c = cases[i];
        const SelfRun& r = runs[i];
        // (as text: doctest shows a const char* as its address, and a failure on a busy runner said only "lacks 0x...")
        const std::string name = c.name;
        CAPTURE(name);
        CHECK_MESSAGE(r.status == c.code, r.out);
        for (const char* s : c.need)
            CHECK_MESSAGE(r.out.find(s) != std::string::npos, (std::string("lacks \"") + s + "\" in what it said:\n" + r.out));
        for (const char* s : c.never)
            CHECK_MESSAGE(r.out.find(s) == std::string::npos, (std::string("has \"") + s + "\" in what it said:\n" + r.out));
        CHECK((c.code == 4) == std::filesystem::exists(tmp / (std::string("skipped-") + c.name)));
        if (c.code == 4) {   // (when it stopped, as the case timed it: its STOPPED line's [log <ms>]. Timed from out here, a process's
                             // start and end on a loaded runner came past these bounds; inside, only the watchdog's own wake counts)
            const size_t at = r.out.find("STOPPED:"), line = at == std::string::npos ? at : r.out.rfind("[log ", at);
            const double stopped = line == std::string::npos ? -1 : (double)std::atoll(r.out.c_str() + line + 5) / 1000.0;
            CHECK_MESSAGE(stopped >= c.stop, r.out);   // (not before its limit)
            CHECK_MESSAGE(stopped <= c.stop + 4, r.out);   // (nor long after: its look is every second)
        }
    }
}

TEST_CASE("the run's watchdog, its parts' progress and its ends in the source") {
    const std::string main = read_repo_file("gpu/vk/vk_main.cpp"), draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const size_t from = src_at(main, "if (prepare_only()) {");
    const std::string only = main.substr(from, src_at(main, "\n        return true;\n    }\n", from) - from);
    for (const char* need : {"prepare_watchdog();", "prepare_moved(part, done, total);"}) CHECK_MESSAGE(src_has(only, need), need);
    const size_t save = src_at(only, "pipeline_cache_save(true);");
    CHECK(src_at(only, "prepare_moved(3, 0, 0);") < save);
    CHECK((src_has(only.substr(save), "prepare_left_workers()") && src_has(only.substr(save), "prepare_end(0);")));
    std::string end = src_block(main, "[[noreturn]] void prepare_end(int code) {");
    CHECK(src_has(end, "TerminateProcess(GetCurrentProcess()"));
    for (size_t at; (at = end.find("_Exit(")) != std::string::npos;) end.erase(at, 6);
    CHECK(!src_has(end, "exit("));   // (exit() unloads the driver it waits on)
    const std::string watchdog = src_block(main, "void prepare_watchdog() {");
    CHECK((src_has(watchdog, "prepare_end(4);") && src_has(watchdog, "prepare_cpu_busy.store(cpu_busy")));
    CHECK(src_count(draw, "note_driver_fault();") >= 4);
    const std::string precompile = src_block(draw, "void precompile_run(");
    CHECK(src_count(precompile, "prepare_left_workers_note();") == 1);
    std::string flat;   // (whitespace folded)
    for (char ch : precompile) if (!std::isspace((unsigned char)ch) || (!flat.empty() && flat.back() != ' ')) flat += std::isspace((unsigned char)ch) ? ' ' : ch;
    CHECK(src_has(flat, "prepare_only_run && next.load() >= total && prepare_compiling() && prepare_compiler_busy() ? 0 : stall_s;"));
    CHECK(src_has(precompile, "static const bool prepare_only_run = env_on(\"LONGSHOT_PREPARE_ONLY\");"));   // (precompile_handoff.h wait)
    CHECK(!src_has(precompile, "900"));
    CHECK(src_has(src_block(draw, "bool prepare_long_compiles() {"), "return dev.driver_id == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA;"));
}

LS_SELF_MAIN(run_case)
