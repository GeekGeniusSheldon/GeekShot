// The record of the pipelines this install's play drew (vk_draw.cpp pipeline_drawn, drawn_read, cut): a start keeps alive only
// those (each alive holds ~28 KB of VRAM on NVIDIA, +1.1 GB for ~39,000), and keeps every one without a record of keys, in a
// preparation, without pipelineCreationCacheControl or with RX_VK_START_KEEP_DRAWN=0. Each run a fresh process (a session).
#include "self_run.h"
#include "source_text.h"
#include "gpu/vk/compat/longshot_env.h"
#include "std_all.h"
static std::string cache_path(const char* name) { return std::string(getenv("DRAWN_DIR")) + "/" + name; }
inline void logf(const char*, ...) {}
#include "cut/drawn_record.inc"

static int run_case(const std::string& c) {   // ("open", "draw:11:22", "keeps:1", "read")
    std::vector<std::string> a;
    for (size_t at = 0, next; at != std::string::npos; at = next == std::string::npos ? next : next + 1)
        next = c.find(':', at), a.push_back(c.substr(at, next == std::string::npos ? next : next - at));
    std::unordered_set<uint64_t> keys;
    if (a[0] == "open") pipelines_drawn_open();
    else if (a[0] == "draw")
        for (size_t i = 1; i < a.size(); i++) pipeline_drawn(std::strtoull(a[i].c_str(), nullptr, 10));
    else if (a[0] == "keeps") std::printf("%s %zu", start_keeps_drawn_only(a[1] == "1", keys) ? "drawn-only" : "all", keys.size());
    else {
        const bool known = drawn_read(keys);
        std::vector<uint64_t> sorted(keys.begin(), keys.end());
        std::sort(sorted.begin(), sorted.end());
        std::printf("%s", known ? "known" : "none");
        for (const uint64_t k : sorted) std::printf(" %llu", (unsigned long long)k);
    }
    return 0;
}

static std::string run(const TempDir& dir, const char* c, const char* var = nullptr, const char* value = nullptr) {
    ScopedEnv d("DRAWN_DIR", dir.path.string().c_str()), a("RX_VK_NO_PROGRAM_CACHE", nullptr), b("RX_VK_START_KEEP_DRAWN", nullptr),
        p("LONGSHOT_PREPARE_ONLY", nullptr);
    std::unique_ptr<ScopedEnv> set(var ? new ScopedEnv(var, value) : nullptr);
    const SelfRun r = run_self(c);
    REQUIRE(r.status == 0);
    return r.out;
}

TEST_CASE("a session's draws are written once each and read back by the next") {
    TempDir game;
    const std::string record = game / "longshot_pipelines_drawn.bin";
    auto size = [&] { return std::filesystem::file_size(record); };
    CHECK(run(game, "read") == "none");
    run(game, "draw:11:22:11");
    CHECK(run(game, "read") == "known 11 22");
    CHECK(size() == 8 + 2 * 8);
    run(game, "draw:33:11:22");   // (only the key this session is the first to draw is added)
    CHECK(run(game, "read") == "known 11 22 33");
    CHECK(size() == 8 + 3 * 8);
    std::ofstream(record, std::ios::binary | std::ios::app) << "\x01\x02\x03";   // (a full disk: part of a key at the end)
    run(game, "draw:44");
    CHECK(run(game, "read") == "known 11 22 33 44");
    CHECK(size() == 8 + 4 * 8);
    std::ofstream(record, std::ios::binary) << "not a record of keys";
    CHECK(run(game, "read") == "none");
    run(game, "draw:55");
    CHECK(run(game, "read") == "known 55");
    TempDir fresh, opened, off;
    CHECK(run(fresh, "keeps:1") == "all 0");
    run(opened, "open");   // (opened before play, a start killed before its first draw: a record of no key)
    CHECK(run(opened, "read") == "known");
    CHECK(run(opened, "keeps:1") == "all 0");
    CHECK(run(game, "keeps:1") == "drawn-only 1");
    CHECK(run(game, "keeps:0").rfind("all", 0) == 0);   // (no pipelineCreationCacheControl)
    CHECK(run(game, "keeps:1", "LONGSHOT_PREPARE_ONLY", "1").rfind("all", 0) == 0);
    CHECK(run(game, "keeps:1", "RX_VK_START_KEEP_DRAWN", "0").rfind("all", 0) == 0);
    CHECK(run(game, "keeps:1", "RX_VK_START_KEEP_DRAWN", "1").rfind("drawn-only", 0) == 0);
    CHECK(run(game, "keeps:1", "RX_VK_NO_PROGRAM_CACHE", "1").rfind("all", 0) == 0);
    run(off, "open", "RX_VK_NO_PROGRAM_CACHE", "1");
    run(off, "draw:66", "RX_VK_NO_PROGRAM_CACHE", "1");
    CHECK(!std::filesystem::exists(off / "longshot_pipelines_drawn.bin"));
}

TEST_CASE("precompile_run asks before its workers, then opens the record") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const size_t from = src_at(draw, "pre->notes = std::move(notes), pre->computes = std::move(computes)");
    const std::string run = draw.substr(from, src_at(draw, "const auto worker = [pre, total] {", from) - from);
    CHECK(src_at(run, "pre->drawn_only = start_keeps_drawn_only(") < src_at(run, "pipelines_drawn_open()"));
}

LS_SELF_MAIN(run_case)
