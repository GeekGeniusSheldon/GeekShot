// predict_run (vk_draw.cpp, cut) under a driver that stops answering (#2107): every predicted pipeline built, the first alone;
// once nothing finishes for RX_VK_PREDICT_STALL_S it goes on, after a driver fault or with only stragglers left; a slow driver,
// or one stuck early with no fault, is waited for (the watchdog's to end). Each case a child: its workers stay in the "driver".
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "gpu/vk/crash_markers.h"
#include "self_run.h"
#include "std_all.h"
#include <filesystem>
#define EXPECT(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::fflush(stdout); std::_Exit(7); } } while (0)
using VkPipeline = uintptr_t;
using VkPrimitiveTopology = int;
struct NvnState { int unused = 0; };
struct Targets {};
struct PipeNote { uint64_t key, prog, variant; uint32_t topo; NvnState s; };
struct Program { uint64_t key; uint64_t variant; bool mesh = false, fallback = false; };
struct BorrowTplGuard { const Program& p; ~BorrowTplGuard() {} };   // (vk_draw.cpp: a borrowed program's descriptor templates let go, none made here)
struct PredictCounts { size_t vertex_types = 0, output_types = 0, variants_unfit = 0, notes_unfit = 0, refit = 0; };
std::string predict_pending_path() {
    static const std::string path = (std::filesystem::temp_directory_path() /
                                     ("longshot-prepare-stall-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".predicting")).string();   // (one per child: they run at once)
    return path;
}
void predicted_sample_write(const std::vector<std::unique_ptr<PipeNote>>&) {}
void predicted_keys_write(std::vector<uint64_t>) {}
void driver_cache_log(const char*) {}
void driver_env_note() {}
unsigned usable_cpus() { return std::max(1u, std::thread::hardware_concurrency()); }
inline uint64_t mix(uint64_t h, uint64_t v) { return (h ^ v) * 0x100000001b3ull; }
struct { uintptr_t device = 1; } dev;
thread_local bool driver_cache_only = false;
static bool env_on(const char* n) { const char* v = std::getenv(n); return v && *v && std::strcmp(v, "0"); }   // (a stand-in for compat/longshot_env.h)
static int mode;
static int programs_n = 40, per_program = 3;
static constexpr uint64_t kStuck = 7;
static std::atomic<int> built{0}, destroyed{0}, inside{0}, faults{0};
static std::atomic<bool> first_was_alone{true}, first_seen{false}, left_noted{false};
static std::string logged;
static std::mutex log_mu;
void logf(const char* f, ...) {
    char b[2048];
    va_list a;
    va_start(a, f);
    std::vsnprintf(b, sizeof b, f, a);
    va_end(a);
    std::lock_guard lk(log_mu);
    logged += b;
    logged += "\n";
}
bool prepare_stopped() { return false; }
int driver_faults() { return faults.load(); }
void prepare_left_workers_note() { left_noted = true; }
void prepare_progress_log(const char*, size_t, size_t, std::chrono::steady_clock::time_point, std::chrono::steady_clock::time_point&) {}
void ub_thread_off() {}
struct IntelPrepareLane { explicit IntelPrepareLane(bool = true) {} };
unsigned prepare_pipeline_threads(unsigned want, const char*) { return want; }
void Sleep(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
std::vector<std::unique_ptr<PipeNote>> pipe_notes_read() {
    std::vector<std::unique_ptr<PipeNote>> v;
    v.push_back(std::make_unique<PipeNote>(PipeNote{1, 1, 0, 3, {}}));
    return v;
}
std::vector<std::unique_ptr<PipeNote>> predict_pipelines(const std::vector<std::unique_ptr<PipeNote>>&, size_t* programs,
                                                         PredictCounts*) {
    std::vector<std::unique_ptr<PipeNote>> v;
    for (int p = 1; p <= programs_n; p++)
        for (int k = 0; k < per_program; k++) v.push_back(std::make_unique<PipeNote>(PipeNote{0, (uint64_t)p, 0, 3, {}}));
    v.push_back(std::make_unique<PipeNote>(PipeNote{0, 2, 99, 3, {}}));   // (a variant no kept program answers)
    *programs = (size_t)programs_n;
    return v;
}
void program_cache_borrow(uint64_t key, const std::function<void(Program&)>& fn) {
    Program p{key, 0};
    fn(p);
}
void ensure_layout(Program&) {}
Targets note_targets(const PipeNote&) { return {}; }
uint64_t pipeline_key(const Program&, const NvnState& s, const Targets&, VkPrimitiveTopology) { return (uint64_t)(uintptr_t)&s; }
VkPipeline build_graphics(const Program& p, const NvnState&, const Targets&, VkPrimitiveTopology) {
    EXPECT(driver_cache_only);
    ++inside;
    const bool first = !first_seen.exchange(true);
    const bool stuck = !first && ((mode == 1 && p.key == kStuck) || mode == 3 || mode == 4);
    if (stuck) {
        if (mode == 3) faults++;   // (caught in the driver: "the driver faulted compiling")
        for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(mode == 2 ? 300 : first ? 200 : 1));
    if (first && inside.load() != 1) first_was_alone = false;   // (another began while the first was being built)
    --inside;
    return (VkPipeline)(0x100 + ++built);
}
VkPrimitiveTopology pipeline_topology(const Program&, VkPrimitiveTopology t) { return t; }
void vkDestroyPipeline(uintptr_t, VkPipeline, const void*) { ++destroyed; }
static std::atomic<size_t> last_done{0}, last_total{0};
void progress(size_t done, size_t total) {
    EXPECT(done <= total);
    last_done = done, last_total = total;
}
#include "cut/stall_predict_run.inc"

static int run_case(const std::string& c) {
    mode = std::atoi(c.c_str());
    if (mode == 2) programs_n = 6, per_program = 5;   // (each program 1.5 s, past the 1 s stall: only per pipeline counts)
    if (mode >= 3) programs_n = 400;   // (more programs than workers: the run is stuck before every one is handed out)
    const auto t0 = std::chrono::steady_clock::now();
    if (mode == 4) {   // (stuck early with no fault: waited for, the watchdog's to end; given up within 2 s, twice the stall, it is not)
        std::atomic<bool> returned{false};
        std::thread([&] { predict_run(progress); returned = true; }).detach();
        std::this_thread::sleep_for(std::chrono::seconds(2));
        std::fflush(stdout);
        std::_Exit(returned ? 1 : 0);
    }
    predict_run(progress);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const int all = programs_n * per_program;
    std::printf("%s", logged.c_str());
    EXPECT(last_total == (size_t)all + 1 && last_done == last_total);   // (the bar full, what was given up included)
    EXPECT(first_was_alone);
    if (mode == 1 || mode == 3) {
        EXPECT(logged.find("nothing finished for 1 s") != std::string::npos);
        EXPECT(logged.find(mode == 1 ? "the last ones stuck in the driver" : "the driver faulted, and is stuck since") !=
              std::string::npos);
        EXPECT(logged.find("gone on without the pipelines the driver did not finish") != std::string::npos);
        EXPECT(left_noted);
        EXPECT(secs < 20);
        if (mode == 1 && std::thread::hardware_concurrency() > 1)   // (only the stuck program's left: its first, if it was first)
            EXPECT(built >= all - per_program && built <= all - per_program + 1);
        std::fflush(stdout);
        std::_Exit(0);   // (its workers are still in the "driver")
    }
    EXPECT(logged.find("nothing finished") == std::string::npos && !left_noted);
    EXPECT(built == all && destroyed == all);
    return 0;
}

TEST_CASE("predict_run goes on, or waits, as the driver stops answering") {
    ScopedEnv stall("RX_VK_PREDICT_STALL_S", "1");
    const char* cases[] = {"0", "1", "2", "3", "4"};
    SelfRun runs[5];
    std::vector<std::thread> ts;   // (all at once: each a child, sleeping in its "driver")
    for (int i = 0; i < 5; i++) ts.emplace_back([&, i] { runs[i] = run_self(cases[i]); });
    for (auto& t : ts) t.join();
    for (int i = 0; i < 5; i++) CHECK_MESSAGE(runs[i].status == 0, "case ", cases[i], ": ", runs[i].out);
}

LS_SELF_MAIN(run_case)
