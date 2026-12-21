// The first start after a preparation with RX_VK_LOAD=create builds each noted pipeline into the cache and lets it go
// (warm_bounded.h, precompile_warm): every item once, never more alive than threads, a stop honoured, progress reported;
// the marker only from a warm that got through (the preparation's own process too, its cache saved, unless
// RX_VK_PREPARE_LEAVES_MARKER=0); and precompile_warm/precompile_run's order (#714).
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
    // (prepare_only, prepare_leaves (RX_VK_PREPARE_LEAVES_MARKER), got_to_the_end, stopped, saved, owed: programs left out
    // for the preparation alone, or pipelines not made for a passing reason)
    CHECK(warm_bounded::leaves_marker(false, true, true, false, true, false));
    CHECK(warm_bounded::leaves_marker(false, true, true, false, false, false));    // (a play process: its memory holds them)
    CHECK(warm_bounded::leaves_marker(false, false, true, false, true, false));    // (the switch is the preparation's alone)
    CHECK(warm_bounded::leaves_marker(false, true, true, false, true, true));      // (left out: a preparation's alone)
    CHECK(warm_bounded::leaves_marker(true, true, true, false, true, false));      // (--prepare-shaders' own process, its cache saved)
    CHECK(!warm_bounded::leaves_marker(true, true, true, false, false, false));    // (its cache not in the file: that process ends)
    CHECK(!warm_bounded::leaves_marker(true, true, true, false, true, true));      // (programs left out for this preparation only)
    CHECK(!warm_bounded::leaves_marker(true, false, true, false, true, false));    // (RX_VK_PREPARE_LEAVES_MARKER=0: none, as before)
    CHECK(!warm_bounded::leaves_marker(false, true, false, false, true, false));   // (not through)
    CHECK(!warm_bounded::leaves_marker(true, true, false, false, true, false));    // (a preparation not through)
    CHECK(!warm_bounded::leaves_marker(false, true, true, true, true, false));     // (the window closed)
    CHECK(!warm_bounded::leaves_marker(true, true, true, true, true, false));      // (a preparation stopped)
}

TEST_CASE("a pipeline not made: passing failures refuse a preparation's marker, permanent ones do not") {
    // (Vulkan's values, as vk_draw.cpp's static_assert holds them to)
    constexpr int kSuccess = 0, kErrorUnknown = -13, kInitializationFailed = -3, kDriverFault = -77, kPrepareSkip = -78;
    for (int r : {-1, -2, -4, 1000297000}) {   // (host and device memory, the device lost, a compiler gate busy)
        CAPTURE(r);
        CHECK(warm_bounded::failure_passes(r));
    }
    // (the same at every try, and in play: a marker refused for them would cost every first start a full warm)
    for (int r : {kSuccess, kErrorUnknown, kInitializationFailed, kDriverFault, kPrepareSkip}) {
        CAPTURE(r);
        CHECK(!warm_bounded::failure_passes(r));
    }
}

TEST_CASE("a preparation's record is told from a play process's, by every build") {
    constexpr uint64_t whole = 0x454c4f4857544c42ull;   // (pcache_stamp.h kBuiltWhole)
    const uint64_t prepared[6] = {42, 3, 1, whole, warm_bounded::kByPreparation, 0};
    CHECK(warm_bounded::by_preparation(prepared, 5, whole));
    CHECK(!warm_bounded::by_preparation(prepared, 4, whole));   // (a play process's whole record)
    CHECK(!warm_bounded::by_preparation(prepared, 3, whole));   // (a play process's, or one a build before the fourth word left)
    CHECK(!warm_bounded::by_preparation(prepared, 6, whole));   // (longer: no preparation's)
    const uint64_t not_whole[5] = {42, 3, 1, 0, warm_bounded::kByPreparation};
    CHECK(!warm_bounded::by_preparation(not_whole, 5, whole));
    // (builds before it read three words, or four with the fourth kBuiltWhole: the record they find there is what they expect)
    CHECK((prepared[3] == whole && warm_bounded::kPreparedWords > 4));
}

TEST_CASE("precompile_warm builds, destroys and keeps nothing; precompile_run warms before a load at create") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const size_t at = src_at(draw, "void precompile_warm(void (*progress)(size_t done, size_t total)) {");
    const std::string warm = draw.substr(at, draw.find("\n}\n", at) - at);
    src_has_all(warm, {"warm_bounded::run(", "program_cache_borrow(", "program_cache_compute_keys()", "cached_compute(&ci, &made)",
                       "static const bool prepare_only = env_on(\"LONGSHOT_PREPARE_ONLY\");",
                       "static const bool prepare_leaves = env_on_or(\"RX_VK_PREPARE_LEAVES_MARKER\", 1);",
                       "const size_t all_n = total + computes.size();", "progress(done.load(), all_n);",
                       "progress(total + computes_done.load(), all_n);"});
    src_lacks(warm, {"pipelines.emplace", "pipeline_keep_ready(", "programs[", "program_cache_load_some(", "progress(total, total)"});
    src_in_order(warm, {"build_graphics(", "vkDestroyPipeline(dev.device, made, nullptr);"});
    src_in_order(warm, {"prepare_saving_now.store(true", "pipeline_cache_save(true);", "prepare_saving_now.store(false"});
    // (the marker after the save, by the one rule, the preparation's own write said as its (prepared: its whole record at
    // once); a play process's whole word only for a cache in its file; none where programs were left out for this preparation)
    src_in_order(warm, {"pipeline_cache_save(true);", "const bool saved = precompile_save::in_file(pcache_save_outcome);",
                        "const size_t left_out = prepare_only ? journal_left_out_for_now() : 0;",
                        "const bool owed = left_out != 0 || passing != 0;",
                        "if (warm_bounded::leaves_marker(prepare_only, prepare_leaves, all, prepare_stopped(), saved, owed)) {",
                        "precompile_built_write(total, warm_coverage(), prepare_only);",
                        "if (saved && !prepare_only) precompile_built_whole();"});
    CHECK(src_count(warm, "precompile_built_write(") == 2);
    CHECK(src_count(warm, "precompile_built_whole(") == 1);
    // (each pipeline the warm could not make counted as passing by why it failed: a graphics one by what build_graphics came to on
    // this thread, a compute one by cached_compute's answer)
    src_in_order(warm, {"service_skipped = false;", "build_graphics(p, note->s,", "(made ? built : failed)++;",
                        "if (!made && (warm_bounded::failure_passes(build_graphics_result) || service_skipped)) passing++;",
                        "const VkResult r = cached_compute(&ci, &made);", "computes_failed++;",
                        "if (warm_bounded::failure_passes(r) || service_skipped) passing++;"});
    // (and a compute variant whose module the driver did not make, which the borrow left out: program_cache_module_missed)
    src_in_order(warm, {"program_cache_module_missed = false;", "program_cache_borrow(computes[i],",
                        "if (warm_bounded::failure_passes(r) || service_skipped) passing++;",
                        "if (program_cache_module_missed) passing++;", "computes_done++;"});
    const std::string build = src_block(draw, "VkPipeline build_graphics(const Program& p, const NvnState& s, const Targets& at, "
                                              "VkPrimitiveTopology topo, int part, bool* cold) {");
    src_in_order(build, {"build_graphics_result = VK_ERROR_UNKNOWN;", "if (at.n < 0 || at.n > 8) return VK_NULL_HANDLE;",
                         "if (program_modules_dropped(p)) return build_graphics_result = VK_ERROR_OUT_OF_HOST_MEMORY, VK_NULL_HANDLE;",
                         "fault_quarantine().begin(", "VkResult r = graphics_with(cache, &ci, &pl);", "build_graphics_result = r;",
                         "fault_quarantine().end("});
    // (after the AMD retry: the result is the last try's)
    if (src_has(build, "recovered with optimization disabled"))
        CHECK(src_at(build, "recovered with optimization disabled") < src_at(build, "build_graphics_result = r;"));
    // (the programs left out are those play still hands to the driver: not a crash's that the faults' list took)
    const std::string left = src_block(draw, "size_t journal_left_out_for_now() {");
    src_has_all(left, {"if (!journal_wanted()) return 0;", "journal().asked.skip",
                       "if (!driver_faults_on() || !fault_quarantine().contains(k)) n++;"});
    // (the warm that gave up after two crashes in it: a record of the play process's alone, never the whole word)
    const size_t g = src_at(warm, "if (ended_inside >= 2) {");
    const std::string gave_up = warm.substr(g, warm.find("crash_markers::begin(", g) - g);
    CHECK(!src_has(gave_up, "precompile_built_whole"));
    CHECK(src_has(gave_up, "precompile_built_write(refs.size(), compute_warm_plan().coverage());"));
    const size_t r = src_at(draw, "void precompile_run(void (*progress)(size_t done, size_t total)) {");
    const std::string run = draw.substr(r, draw.find("const auto t0 = std::chrono::steady_clock::now();", r) - r);
    src_has_all(run, {"const bool prepare_rgba16f = env_on(\"LONGSHOT_PREPARE_ONLY\") && scene_targets_rgba16f();",
                      "if (programs_load_at_create() || prepare_rgba16f) {",
                      "const bool warms = !precompile_covers_notes() || (prepare_rgba16f && !precompile_marker_by_preparation());",
                      "if (warms) precompile_warm(progress ? start_steps::warm : nullptr);",
                      "if (precompile_covers_notes() && !(warms && env_on(\"LONGSHOT_PREPARE_ONLY\"))) {",
                      "if (prepare_stopped() || env_on(\"LONGSHOT_PREPARE_ONLY\")) return;",
                      "if (pcache_drop_stale() || pcache_file_rejected || pcache_files_unused()) remove(precompile_built_path().c_str());"});
    src_in_order(run, {"pcache_init();", "pcache_drop_stale()", "precompile_covers_notes()"});
}
