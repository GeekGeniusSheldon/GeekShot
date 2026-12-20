// The --prepare-shaders run (vk_main.cpp, cut) with stubbed steps: FSR 4's shaders first, the prediction only where it has not
// completed (a Most to All upgrade runs it; zero keys count as complete), the state list imported into the bar, the cache saved;
// and the predicted keys' reader (vk_draw.cpp, cut) refuses a damaged record before allocating its declared size.
#include "self_run.h"
#include "gpu/vk/vk_progress.h"
#include "gpu/vk/crash_markers.h"
#include "gpu/vk/precompile_save.h"
#include <cstring>
#include <map>
#include <functional>
#include <set>
using namespace mkwvk;
void* operator new(size_t n) { if (n > (1u << 20)) std::abort(); if (void* p = std::malloc(n ? n : 1)) return p; std::abort(); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
std::string keys_path;
std::string predicted_keys_path() { return keys_path; }
uint64_t program_cache_stamp() { return 42; }
bool pipelines_stamp_ok(uint64_t stamp) { return stamp == program_cache_stamp(); }
#include "cut/predicted_readers.inc"
std::vector<int> calls;   // (7 fsr4, 1 prepare, 6 state list, 5 predict, 2 precompile, 3 save, 8 publish, 4 remove)
bool empty_states = false, fresh_seed = true, pending = false, all_mode = true;
bool actor = false;
bool turf_listed() { return actor; }
bool want_turf(uint64_t key) { return key == 11; }
bool seed_is_compute(size_t k) { return k == 1; }
bool stop_on_save = false, stopped = false;
bool prepare_stopped() { return stopped; }
std::string precompile_built_path() { return keys_path + ".built"; }
struct Program { size_t variant; uint64_t key = 11; };
size_t added_variants = 0, warmed_variants = 0, saved_variants = 0;
bool fail_warm = false;
bool fail_save = false, pcache_file_rejected = false;
size_t pcache_saved_size = 64, publications = 0;
bool skip_write = false;
precompile_save::Outcome pcache_save_outcome;
void pipeline_cache_save(bool force);
bool precompile_covers_notes() {
    FILE* f = fopen(precompile_built_path().c_str(), "rb");
    if (!f) return false;
    uint64_t record[3]{};
    const bool all = fread(record, 8, 3, f) == 3 && pipelines_stamp_ok(record[0]) && record[2] == 1;
    fclose(f);
    return all;
}
void pcache_init() {}
bool warm_variant(Program& p) {
    if (p.variant != warmed_variants++) std::exit(14);
    return !fail_warm;
}
void spv_profile_lines(const Program&, int) {}   // (longshot: RX_VK_SPV_PROFILE, off here)
void program_cache_save(Program&, int) {
    // A shutdown here can leave the program on disk without the driver pipeline.
    if (precompile_covers_notes()) std::exit(30);
    saved_variants++;
}
void seed_compute(size_t k, size_t cap, const std::function<void(Program&)>& made, bool (*select)(uint64_t),
                  const std::function<bool(Program&)>& before_save) {
    if (k != 1 || cap != 64 || !select(11) || select(12)) std::exit(13);
    calls.push_back(9);
    std::set<size_t> variants;
    struct { bool failed = false; size_t variants = 0; } r;
    for (size_t i = 0; i < added_variants; ++i) {
        Program p{i};
        struct { Program* p; int spirv; } t{&p, 0};
#include "cut/seed_compute_save.inc"
    }
}
void seed_close() { calls.push_back(10); }
void state_list_prepare(void (*progress)(size_t, size_t), bool open_seed = false) {
    if (open_seed == actor || !progress) std::exit(7);
    calls.push_back(6);
    if (!empty_states) progress(1, 4), progress(4, 4);
}
int seed_open() { if (!actor) std::exit(8); return 3; }
void logf(const char*, ...) { if (!fail_warm && !fail_save) std::exit(9); }
bool warm_libraries(void (*)(size_t, size_t)) { std::exit(10); }
struct PreparedFor { int warmed = 1; };
void prepared_write(const std::string&, PreparedFor) { std::exit(11); }
enum class PrepareWhy { None };
bool reuse_seed(void (*progress)(size_t, size_t), bool background, bool refresh_states) {
    const PrepareWhy why = PrepareWhy::None;
    PreparedFor prepared_for{};
    const int warmed = prepared_for.warmed;
    const bool libraries = false;
    const std::string warming = keys_path + ".warming", path = "prepared";
#include "cut/prepare_already.inc"
    std::abort();
}
bool prepare_run(void (*progress)(size_t, size_t), bool background = false, bool refresh_states = false) {
    if (background || !refresh_states) std::exit(3);
    calls.push_back(1);
    return fresh_seed || reuse_seed(progress, background, refresh_states);
}
void predict_run(void (*)(size_t, size_t)) { calls.push_back(5); }
bool predict_pending() { return pending; }
bool compile_all() { return all_mode; }
void precompile_run(void (*progress)(size_t, size_t)) { calls.push_back(2), progress(1, 2); }
void pipeline_cache_save(bool force) {
    if (!force) std::exit(2);
    if (actor && precompile_covers_notes()) std::exit(31);
    stopped = stop_on_save;
    using Outcome = precompile_save::Outcome;
    // The driver replaced bytes without growing the cache.
    if (skip_write || pcache_saved_size == 64) pcache_save_outcome.what = Outcome::kSame;
    else if (fail_save) pcache_save_outcome.what = Outcome::kWriteFailed;
    else {
        pcache_saved_size = 64;
        ++publications;
        pcache_save_outcome.what = Outcome::kWritten;
    }
    calls.push_back(3);
}
void log_rgba16f_preparation_status() { if (calls.empty() || calls.back() != 3) std::abort(); }
void program_cache_publish() { calls.push_back(8); }
std::string skipped_path() { return "sentinel"; }
void fsr4_prepare_shaders() { calls.push_back(7); }
void prepare_watchdog() {}
void prepare_moved(int, size_t, size_t) {}
bool prepare_left_workers() { return false; }
int driver_faults() { return 0; }
[[noreturn]] void prepare_end(int) { std::exit(12); }
void prepare_guess(size_t out[3]) { out[0] = out[1] = out[2] = 1; }
bool prepare_only() { return true; }
int fake_remove(const char*) { calls.push_back(4); return 0; }
#define remove fake_remove
bool run() {
#include "cut/prepare_only_run.inc"
    return false;
}
#undef remove

static int run_case(const std::string& c) {   // ("mode level predicts complete"; KEYS: the predicted keys' file)
    char mode[32], level[8];
    int predicts = 0, complete = 0;
    std::sscanf(c.c_str(), "%31[^:]:%7[^:]:%d:%d", mode, level, &predicts, &complete);
    keys_path = getenv("KEYS");
    if (!std::strcmp(mode, "recheck")) {   // (missing, then a valid zero, then truncated, in one process: no cached absence)
        if (predicted_complete()) return 20;
        const uint64_t head[2] = {42, 0};
        write_file(keys_path, head, 16);
        if (!predicted_complete()) return 22;
        write_file(keys_path, head, 7);
        return predicted_complete() ? 24 : 0;
    }
    if (predicted_complete() != (bool)complete) return 25;
    const auto& keys = predicted_keys();
    if (keys.size() != (complete && !std::strcmp(mode, "nonzero") ? 2u : 0u)) return 26;
    fresh_seed = !std::strcmp(mode, "fresh"), empty_states = !std::strcmp(mode, "empty"), pending = !std::strcmp(mode, "pending");
    all_mode = !std::strcmp(level, "all");
    std::vector<int> want{7, 1};
    if (!fresh_seed) want.push_back(6);
    if (predicts) want.push_back(5);
    for (int call : {2, 3, 8, 4}) want.push_back(call);
    if (!run() || calls != want) return 2;
    calls.clear();
    if (reuse_seed(nullptr, false, false) || !calls.empty()) return 3;
    actor = true;
    if (reuse_seed(nullptr, false, false) || !calls.empty()) return 4;
    // A previous play warmed All. No graphics notes change. Only new alternates need a driver call.
    const uint64_t built[] = {42, 3, 1, 0x454c4f4857544c42ULL};
    write_file(precompile_built_path(), built, sizeof built);
    if (reuse_seed([](size_t, size_t) {}, false, true)) return 5;
    if (calls != std::vector<int>{9, 6, 10}) return 7;
    if (!precompile_covers_notes() || warmed_variants) return 8;
    calls.clear();
    added_variants = 4;
    const std::string warming = keys_path + ".warming";
    write_file(warming, "1", 1);
    if (reuse_seed([](size_t, size_t) {}, false, true) || warmed_variants || saved_variants) return 16;
    if (remove(warming.c_str())) return 17;   // the failed run's marker was left alone
    calls.clear();
    fail_warm = true;
    if (reuse_seed([](size_t, size_t) {}, false, true) || warmed_variants != 4 || saved_variants) return 15;
    calls.clear();
    fail_warm = false;
    warmed_variants = 0;
    if (reuse_seed([](size_t, size_t) {}, false, true)) return 9;
    if (!precompile_covers_notes() || warmed_variants != 4 || saved_variants != 4 || publications != 1) return 10;
    if (calls != std::vector<int>{9, 3, 6, 10}) return 11;   // one forced save for all four
    // None of these refreshes can leave a completion record, even when the file write succeeded.
    for (bool* fault : {&fail_save, &stop_on_save, &pcache_file_rejected, &skip_write}) {
        pcache_saved_size = 64;
        write_file(precompile_built_path(), built, sizeof built);
        warmed_variants = saved_variants = 0;
        *fault = true;
        if (reuse_seed([](size_t, size_t) {}, false, true) || precompile_covers_notes() || saved_variants != 4) return 32;
        *fault = stopped = false;
    }
    calls.clear();
    saved_variants = 0;
    if (reuse_seed([](size_t, size_t) {}, false, true) || warmed_variants != 4 || saved_variants != 4) return 12;
    return calls == std::vector<int>{9, 6, 10} ? 0 : 6;
}

static std::string le(std::initializer_list<uint64_t> words) {
    std::string b;
    for (uint64_t w : words) b.append((const char*)&w, 8);
    return b;
}
static SelfRun check(const std::string& mode, const char* level, const char* record, bool predicts) {
    static const std::map<std::string, std::string> records = {
        {"zero", le({42, 0})}, {"nonzero", le({42, 2, 7, 9})}, {"empty", ""}, {"header", le({42})}, {"wrong-stamp", le({43, 0})},
        {"oversized", le({42, (64u << 20) + 1})}, {"payload", le({42, 2, 7})}, {"zero-trailing", le({42, 0}) + "x"},
        {"count-short", le({42, 1, 7, 9})}, {"large-short", le({42, 64u << 20})}};
    TempDir dir;
    const std::string keys = dir / "predicted.keys";
    if (records.count(record)) write_file(keys, records.at(record).data(), records.at(record).size());
    ScopedEnv k("KEYS", keys.c_str()), a("RX_VK_SEED_CHECK", nullptr), b("RX_VK_PREPARE_AGAIN", nullptr);
    const bool complete = !std::strcmp(record, "zero") || !std::strcmp(record, "nonzero");
    const SelfRun r = run_self(mode + ":" + level + ":" + (predicts ? "1" : "0") + ":" + (complete ? "1" : "0"));
    CHECK_MESSAGE(r.status == 0, mode, " ", level, " ", record);
    return r;
}

TEST_CASE("the prediction runs only where it has not completed; the import and the save as before") {
    check("refresh", "all", "missing", true);   // (the Most to All upgrade: no completion record)
    for (const char* record : {"missing", "zero", "nonzero", "empty", "header", "wrong-stamp", "oversized", "payload", "zero-trailing",
                               "count-short", "large-short"}) {
        const bool done = !std::strcmp(record, "zero") || !std::strcmp(record, "nonzero");
        const std::string mode = !std::strcmp(record, "nonzero") ? "nonzero" : "refresh";
        check(mode, "all", record, !done);
        check(mode, "most", record, false);
    }
    for (const char* mode : {"fresh", "pending"})
        for (const char* record : {"missing", "zero"})
            for (const char* level : {"all", "most"}) check(mode, level, record, !std::strcmp(level, "all"));
    check("recheck", "all", "missing", false);
}

TEST_CASE("the bar: Most leaves the prediction out of the total from the start (#1618)") {
    const struct { const char* mode; const char* level; std::vector<std::string> bar; } cases[] = {
        {"fresh", "all", {"0.714"}}, {"fresh", "most", {"0.600"}}, {"refresh", "all", {"0.125", "0.500", "0.750"}},
        {"refresh", "most", {"0.166", "0.666", "0.750"}}, {"empty", "all", {"0.500"}}, {"empty", "most", {"0.500"}}};
    for (const auto& c : cases) {
        const SelfRun r = check(c.mode, c.level, "zero", !std::strcmp(c.mode, "fresh") && !std::strcmp(c.level, "all"));
        std::vector<std::string> bar;
        for (size_t at = r.out.find("@@progress "); at != std::string::npos; at = r.out.find("@@progress ", at + 1))
            bar.push_back(r.out.substr(at + 11, r.out.find_first_of(" \n", at + 11) - at - 11));
        CHECK_MESSAGE(bar == c.bar, c.mode, " ", c.level);
    }
}

LS_SELF_MAIN(run_case)
