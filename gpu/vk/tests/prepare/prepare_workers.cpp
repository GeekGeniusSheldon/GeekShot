// The preparation's workers: the CPUs the process may use (vk_progcache.cpp usable_cpus, half_cpus, cut: a prepare started on
// 12 of 24 CPUs ran 24 threads), and prepare_workers.h's count: half the CPUs on the NT heap, every usable CPU the free memory
// allows on the segment heap (the game's manifest asks for it), and beside the builder's compile the room its gate holds.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/prepare_workers.h"
#include <algorithm>
#include <cctype>
#include <cstring>
typedef uintptr_t DWORD_PTR;
typedef void* HANDLE;
static unsigned fake_hw = 24;
static uint64_t fake_mask = 0;
static bool fake_ok = true;
static HANDLE GetCurrentProcess() { return (HANDLE)(intptr_t)-1; }
static int GetProcessAffinityMask(HANDLE, DWORD_PTR* proc, DWORD_PTR* sys) {
    *proc = (DWORD_PTR)fake_mask, *sys = ~(DWORD_PTR)0;
    return fake_ok;
}
#include "cut/prepare_usable_cpus.inc"
#include "cut/prepare_half_cpus.inc"

TEST_CASE("the CPUs the process may use") {
    const struct { unsigned hw; uint64_t mask; bool ok; unsigned usable, half; } cases[] = {
        {24, (1ull << 24) - 1, true, 24, 12},           // (every CPU: as before)
        {24, 0x3Full | 0x3Full << 12, true, 12, 12},    // (one core complex of a 7900X)
        {24, 0x3F, true, 6, 6}, {24, 1ull << 7, true, 1, 1},
        {24, 0, true, 24, 12}, {24, 0xF, false, 24, 12},   // (no mask, or the call failed: every CPU)
        {128, ~0ull, true, 128, 64},                    // (a mask is one processor group of 64)
        {4, 0xFF, true, 4, 2}, {0, 0xFF, true, 1, 1}};  // (never more than the count)
    for (const auto& c : cases) {
        fake_hw = c.hw, fake_mask = c.mask, fake_ok = c.ok;
        CAPTURE(c.hw);
        CAPTURE(c.mask);
        CHECK(usable_cpus() == c.usable);
        CHECK(half_cpus() == c.half);
    }
}

TEST_CASE("prepare_workers.h: half on the NT heap, as many as memory allows on the segment heap") {
    using namespace prepare_workers;
    CHECK(count(6, 12, 64 * 1024, false) == 6);
    CHECK(count(6, 12, 0, false) == 6);
    CHECK(count(0, 1, 64 * 1024, false) == 1);
    CHECK(count(40, 80, 1 << 20, false) == kMaxWorkers);
    CHECK(count(6, 12, 10 * 1024, true) == 12);   // (a 6-core, 12-thread Ryzen with ~10 GB free)
    for (uint64_t free_mb : std::initializer_list<uint64_t>{kReserveMB, kReserveMB - 1, 0, kReserveMB + kPerWorkerMB - 1}) CHECK(count(6, 12, free_mb, true) == 6);
    CHECK(count(6, 12, kReserveMB + kPerWorkerMB, true) == 7);
    CHECK(count(6, 12, kReserveMB + 3 * kPerWorkerMB, true) == 9);
    CHECK(count(6, 12, 1 << 30, true) == 12);
    CHECK(count(6, 6, 1 << 30, true) == 6);
    CHECK(count(6, 4, 1 << 30, true) == 6);
    CHECK(count(16, 64, 1 << 30, true) == kMaxWorkers);
    CHECK(count(0, 8, 1 << 30, true) == 8);
    unsigned char heap[32]{};
    std::memcpy(heap + 16, "\xEE\xDD\xEE\xDD", 4);
    CHECK(segment_heap_signature(heap));
    std::memcpy(heap + 16, "\xEE\xFF\xEE\xFF", 4);   // (the NT heap's)
    CHECK(!segment_heap_signature(heap));
    CHECK(!segment_heap_signature(nullptr));
}

TEST_CASE("prepare_workers.h: beside the builder's compile, a worker past half only for its room past kBaseMB") {
    using namespace prepare_workers;
    // (none held: the free memory alone, as after the build)
    CHECK(count(6, 12, 1 << 30, true, 0) == 12);
    // (the base's room and no more, or less: half, whatever is free)
    for (uint64_t held : {kBaseMB, kBaseMB - 1, (uint64_t)1}) CHECK(count(6, 12, 1 << 30, true, held) == 6);
    CHECK(count(6, 12, 1 << 30, true, kBaseMB + kPerWorkerMB - 1) == 6);
    CHECK(count(6, 12, 1 << 30, true, kBaseMB + 2 * kPerWorkerMB) == 8);
    // (the builder's need on 12 threads: half and 6 more at kPerWorkerMB, all of them)
    CHECK(count(6, 12, 1 << 30, true, kBaseMB + 6 * kPerWorkerMB) == 12);
    // (the free memory the less of the two)
    CHECK(count(6, 12, kReserveMB + kPerWorkerMB, true, kBaseMB + 6 * kPerWorkerMB) == 7);
    // (the NT heap keeps half, held or not)
    CHECK(count(6, 12, 1 << 30, false, kBaseMB + 6 * kPerWorkerMB) == 6);
}

/// A number the builder's shaders.rs gives a constant (`<marker><digits, '_' between>`)
static uint64_t builder_number(const std::string& shaders, const char* marker) {
    const size_t at = src_at(shaders, marker) + strlen(marker);
    uint64_t n = 0;
    for (size_t i = at; i < shaders.size() && (isdigit((unsigned char)shaders[i]) || shaders[i] == '_'); i++)
        if (shaders[i] != '_') n = n * 10 + (uint64_t)(shaders[i] - '0');
    return n;
}

TEST_CASE("the builder's numbers are prepare_workers.h's: the room it holds is what the game counts its workers by") {
    const std::string shaders = read_repo_file("builder/crates/build-driver/src/shaders.rs");
    CHECK(builder_number(shaders, "pub const PREPARE_MB: u64 = ") == prepare_workers::kBaseMB);
    CHECK(builder_number(shaders, "const PER_WORKER_MB: u64 = ") == prepare_workers::kPerWorkerMB);
    CHECK(builder_number(shaders, "const MAX_WORKERS: usize = ") == prepare_workers::kMaxWorkers);
    CHECK(src_has(shaders, "pub const ROOM_VAR: &str = \"LONGSHOT_PREPARE_MB\";"));
}

TEST_CASE("the preparation's pools are sized by them") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), cache = read_repo_file("gpu/vk/vk_progcache.cpp");
    const std::string sizing = src_block(cache, "unsigned prepare_cpus() {");
    CHECK((src_has(sizing, "prepare_workers::count(half_cpus(), usable_cpus()") && src_has(sizing, "segment_heap()") &&
           src_has(sizing, "prepare_reserved_mb()")));
    // (the builder's room is read in a --prepare-shaders run alone: a start that goes on to play keeps the memory free's rule)
    CHECK(src_has(src_block(cache, "uint64_t prepare_reserved_mb() {"),
                  "env_on(\"LONGSHOT_PREPARE_ONLY\") ? getenv(\"LONGSHOT_PREPARE_MB\") : nullptr"));
    const std::pair<const char*, const char*> pools[] = {{"bool prepare_run(", "prepare_cpus()"}, {"void state_list_prepare(", "half_cpus()"},
        {"bool warm_libraries(", "half_cpus()"}, {"void predict_run(", "usable_cpus()"}, {"void precompile_run(", "usable_cpus()"}};
    for (const auto& [fn, need] : pools) {
        const std::string text = src_block(draw, fn);
        CHECK_MESSAGE((src_has(text, need) && !src_has(text, "const unsigned cpus = std::max(1u, std::thread::hardware_concurrency());")), fn);
    }
    for (const char* fn : {"size_t program_cache_load_some(", "void program_cache_each("})
        CHECK_MESSAGE(src_has(src_block(cache, fn), "const unsigned cpus = usable_cpus();"), fn);
    const std::string run = src_block(draw, "bool prepare_run(void (*progress)(size_t done, size_t total), bool background, bool refresh_states) {");
    const size_t pool = src_at(run, "const unsigned cpus = usable_cpus();");   // (in play, behind the game: its quarter)
    CHECK(src_has(run.substr(pool, src_at(run, "threads.emplace_back(worker)", pool) - pool),
                  "background ? std::min(dev.policy.program_workers_in_play, cpus) : prepare_cpus()"));
    const std::string policy = read_repo_file("gpu/vk/device_policy.h");
    CHECK(src_has(src_block(policy, "inline unsigned program_workers_in_play(unsigned cpus, unsigned usable) {"),
                  "return std::min(std::clamp(std::max(1u, cpus) / 4, 2u, 4u), usable);"));
}
