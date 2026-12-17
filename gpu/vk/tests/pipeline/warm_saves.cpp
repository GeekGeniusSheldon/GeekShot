// A warm writes the pipeline cache every ten minutes, not only at its end (vk_draw.cpp warm_save_due/warm_save_tick): an
// hours-long cold preparation killed before its end kept nothing. The loops that build for minutes tick it, in the background.
#include "check.h"
#include "src_rules.h"
#include <chrono>
#include "cut/warm_save_due.inc"

TEST_CASE("saves at 10, 20, 33 and 43 minutes of ticks every few seconds") {
    using namespace std::chrono;
    const steady_clock::time_point t0 = steady_clock::now();
    steady_clock::time_point next{};
    const std::pair<int, bool> steps[] = {{0, false}, {1, false}, {300, false}, {599, false}, {600, true}, {601, false},
                                          {1199, false}, {1200, true}, {1980, true}, {1981, false}, {2579, false}, {2580, true}};
    for (auto [at, want] : steps) {
        const int s = at;
        CAPTURE(s);
        CHECK(warm_save_due(t0 + seconds(at), next) == want);
    }
}

TEST_CASE("the long loops tick the save; the tick does not force it") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    src_has_all(src_block(draw, "void precompile_warm(void (*progress)(size_t done, size_t total))"),
                {"prepare_progress_log(\"noted pipelines\", done.load(), total, t0, log_at);\n        warm_save_tick(save_at);",
                 "prepare_progress_log(\"compute pipelines\", computes_done.load(), computes.size(), c0, log_at);\n        warm_save_tick(save_at);"});
    CHECK(src_has(src_block(draw, "void precompile_run(void (*progress)(size_t done, size_t total))"),
                  "prepare_progress_log(\"noted pipelines\", done.load(), total, built0, log_at);\n            warm_save_tick(save_at);"));
    const std::string tick = src_block(draw, "void warm_save_tick(std::chrono::steady_clock::time_point& next)");
    CHECK(src_has(tick, "pipeline_cache_save(false)"));
    CHECK(!src_has(tick, "pipeline_cache_save(true)"));
}
