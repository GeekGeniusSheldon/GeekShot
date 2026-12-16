// The first start after a preparation with RX_VK_LOAD=create builds each noted pipeline into the cache and lets it go
// (warm_bounded.h, precompile_warm): every item once, never more alive than threads, a stop honoured, progress reported;
// the marker only from a play process that got through; and precompile_warm/precompile_run's order (#714).
#include "check.h"
#include "src_rules.h"
#include "std_all.h"
#include "gpu/vk/warm_bounded.h"

static void bounded(size_t n, unsigned threads) {
    CAPTURE(n);
    std::atomic<int> alive{0}, most{0};
    std::vector<std::atomic<int>> times(n);
    size_t last = 0, ticks = 0;
    bool back = false;
    const size_t done = warm_bounded::run(n, threads, [&](size_t i) {
        const int now = ++alive;
        int seen = most.load();
        while (now > seen && !most.compare_exchange_weak(seen, now)) {}
        std::this_thread::sleep_for(std::chrono::microseconds(200));
        times[i]++;
        --alive;
    }, [] { return false; }, [&](size_t d) { back |= d < last, last = d, ticks++; });
    CHECK(!back);
    CHECK(done == n);
    for (size_t i = 0; i < n; i++) CHECK(times[i] == 1);
    CHECK(most.load() <= (int)std::max(threads, 1u));
    CHECK((n == 0 || most.load() >= 1));
    CHECK(alive.load() == 0);
    CHECK((ticks >= 1 && last == n));
}

TEST_CASE("bounded work, a stop, the marker") {
    const std::pair<size_t, unsigned> runs[] = {{0, 8}, {1, 8}, {500, 1}, {2000, 6}, {300, 0}};   // (0 threads: one)
    for (auto [n, t] : runs) bounded(n, t);
    std::atomic<size_t> worked{0};
    std::atomic<bool> stop{false};
    const size_t done = warm_bounded::run(100000, 4, [&](size_t) { if (++worked == 50) stop = true; },
                                          [&] { return stop.load(); }, [](size_t) {});
    CHECK((done == worked.load() && done >= 50 && done < 100000));
    CHECK(warm_bounded::leaves_marker(false, true, false));
    CHECK(!warm_bounded::leaves_marker(true, true, false));    // (--prepare-shaders' own process)
    CHECK(!warm_bounded::leaves_marker(false, false, false));  // (not through)
    CHECK(!warm_bounded::leaves_marker(false, true, true));    // (the window closed)
    CHECK(!warm_bounded::leaves_marker(true, false, true));
}

TEST_CASE("precompile_warm builds, destroys and keeps nothing; precompile_run warms before a load at create") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const size_t at = src_at(draw, "void precompile_warm(void (*progress)(size_t done, size_t total)) {");
    const std::string warm = draw.substr(at, draw.find("\n}\n", at) - at);
    src_has_all(warm, {"warm_bounded::run(", "program_cache_borrow(", "program_cache_compute_keys()", "cached_compute(&ci, &made)",
                       "warm_bounded::leaves_marker(prepare_only, all, prepare_stopped())) precompile_built_write(total, compute_warm_plan().coverage());",
                       "static const bool prepare_only = env_on(\"LONGSHOT_PREPARE_ONLY\");",
                       "const size_t all_n = total + computes.size();", "progress(done.load(), all_n);",
                       "progress(total + computes_done.load(), all_n);", "precompile_save::in_file(pcache_save_outcome)"});
    src_lacks(warm, {"pipelines.emplace", "pipeline_keep_ready(", "programs[", "program_cache_load_some(", "progress(total, total)"});
    src_in_order(warm, {"build_graphics(", "vkDestroyPipeline(dev.device, made, nullptr);"});
    src_in_order(warm, {"prepare_saving_now.store(true", "pipeline_cache_save(true);", "prepare_saving_now.store(false"});
    src_in_order(warm, {"pipeline_cache_save(true);", "warm_bounded::leaves_marker("});
    CHECK(src_count(warm, "precompile_built_write(") == 2);
    CHECK(src_count(warm, "precompile_built_whole();") == 1);
    const size_t g = src_at(warm, "if (ended_inside >= 2) {");
    CHECK(!src_has(warm.substr(g, warm.find("crash_markers::begin(", g) - g), "precompile_built_whole"));
    const size_t r = src_at(draw, "void precompile_run(void (*progress)(size_t done, size_t total)) {");
    const std::string run = draw.substr(r, draw.find("const auto t0 = std::chrono::steady_clock::now();", r) - r);
    src_has_all(run, {"const bool warms = !precompile_covers_notes();", "if (warms) precompile_warm(progress ? start_steps::warm : nullptr);",
                      "if (prepare_stopped() || env_on(\"LONGSHOT_PREPARE_ONLY\")) return;",
                      "if (pcache_drop_stale() || pcache_file_rejected || pcache_files_unused()) remove(precompile_built_path().c_str());"});
    src_in_order(run, {"pcache_init();", "pcache_drop_stale()", "precompile_covers_notes()"});
}
