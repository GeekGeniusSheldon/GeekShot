// The shader preparation's progress (vk_progress.h): the real counts the builder shows ("5,000 of 65,000 programs"), a program
// done at its third step in any order, and the bar's work, which counts a compute program at its driver compiles' cost (#1522:
// 0% after 43 minutes on an Arc A730); and the wiring in prepare_run and the two starts.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/vk_progress.h"
#include <cstring>
using namespace mkwvk;

TEST_CASE("the counts line: when it is said, and what") {
    PrepareCountsLine c;
    CHECK(!c.due(0, 0, 0, 0.0));        // (no total yet)
    CHECK(c.due(0, 0, 65000, 0.0));     // (the first of a part)
    CHECK(!c.due(0, 100, 65000, 0.1));  // (moved, but not for 0.25 s)
    CHECK(!c.due(0, 0, 65000, 0.5));    // (0.25 s on, not moved)
    CHECK(c.due(0, 5000, 65000, 0.5));
    CHECK(!c.due(0, 5000, 65000, 5.0));
    CHECK(c.due(0, 65000, 65000, 5.1));   // (complete: at once, and once)
    CHECK(!c.due(0, 65000, 65000, 6.0));
    CHECK(c.due(1, 0, 40000, 6.0));       // (the next part: at once)
    CHECK((c.due(1, 99999, 40000, 6.1) && c.done == 40000));
    PrepareSteps steps(4);
    for (size_t i : {1, 2, 4, 5, 7, 8}) CHECK(!steps.step(i));
    CHECK(steps.finished.load() == 0);   // (six steps of three programs, none whole)
    CHECK((steps.step(0) && steps.finished.load() == 1));
    CHECK((steps.step(3) && steps.finished.load() == 2));
    CHECK((!steps.step(99) && steps.finished.load() == 2));
    CHECK((steps.step(6) && !steps.step(10) && !steps.step(11) && steps.step(9) && steps.finished.load() == 4));
    char line[96];
    const std::pair<int, const char*> parts[] = {{0, "@@counts programs 5000 65000"}, {1, "@@counts predicted 5000 65000"}, {2, "@@counts noted 5000 65000"}};
    for (const auto& [part, want] : parts) {
        prepare_counts_text(line, sizeof line, part, 5000, 65000);
        CHECK(std::string(line) == want);
    }
}

TEST_CASE("the bar counts the compute programs at their cost") {
    const size_t programs = 38809, computes = 2186;   // (the shipped seed)
    const PrepareWork w(programs, computes, true);
    const uint64_t computes_done = computes * (PrepareWork::kGraphics + w.warm_each);
    CHECK(w.done(computes_done) * 3 >= programs);
    CHECK((w.done(computes_done / 2) > 0 && w.done(computes_done / 2) < w.done(computes_done)));
    CHECK(w.done(PrepareWork::kGraphics * 13) > w.done(0));
    size_t last = 0;
    for (uint64_t at = 0; at < w.whole; at += 97) {
        const size_t d = w.done(at);
        CHECK((d < programs && d >= last));
        last = d;
    }
    CHECK((w.done(w.whole - 1) < programs && w.done(w.whole) == programs && w.done(w.whole + 5) == programs));
    const PrepareWork plain(programs, computes, false);   // (nothing compiled for the driver: a program each)
    CHECK((plain.warm_each == 0 && plain.whole == 3 * programs));
    for (size_t k : {size_t(0), size_t(1), size_t(2186), size_t(20000), size_t(38808)}) CHECK(plain.done(3 * k) == k);
    CHECK(PrepareWork(0, 0, true).done(0) == 0);
    PrepareBar bar;   // (on Most: no prediction in the total, the compute programs done a tenth of the step or more)
    bar.guess(0, programs), bar.guess(1, programs + programs / 2), bar.guess(2, 30000);
    bar.skip(1);
    bar.at(0, w.done(computes_done), programs);
    CHECK(bar.fraction() >= 0.1);
}

TEST_CASE("prepare_run and the starts report through them") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), main = read_repo_file("gpu/vk/vk_main.cpp");
    const std::string run = src_block(draw, "bool prepare_run(void (*progress)(size_t done, size_t total), bool background, bool refresh_states) {");
    for (const char* need : {"PrepareSteps steps(programs);", "prepare_programs_done().done.store(steps.finished.load())",
                             "const PrepareWork work_of(programs, warmed_computes, warm_cs);", "progress(work_of.done(work.load()), programs)",
                             "warm_computes_apart(apart_progress, warm_compute, only)"})
        CHECK_MESSAGE(src_has(run, need), need);
    CHECK(src_count(run, "steps.step(i);") == 2);   // (the compute programs' step and the graphics programs')
    CHECK((!src_has(run, "done.load() / 3") && !src_has(run, "progress(done.load() / 3, programs)")));
    CHECK(src_has(src_block(draw, "void precompile_run(void (*progress)(size_t done, size_t total)) {"),
                  "if (progress && !prepare_stopped()) progress(pre->done.load(), total);"));
    const std::string started = src_block(main, "bool started_up() {");
    const size_t from = src_at(started, "if (prepare_only()) {");
    const std::string only = started.substr(from, src_at(started, "if (FILE* f = fopen(skipped_path()", from) - from);
    for (const char* need : {"say_counts(done, total, false);", "say_counts(0, 0, true);", "say_phase(\"Reading the game's shaders\");",
                             "say_phase(\"Reading the pipeline notes\");", "say_phase(\"Loading the shader cache\");",
                             "say_phase(\"Saving the pipeline cache\");", "prepare_counts_text(line, sizeof line, part, counts.done, counts.total)"})
        CHECK_MESSAGE(src_has(only, need), need);
    CHECK(src_at(only, "if (!compile_all()) bar.skip(1);") < src_at(only, "prepare_run(progress, false, true)"));
    const std::string screen = src_block(main, "void prepare_with_screen() {");
    const size_t worker = src_at(screen, "thread_stack::thread worker(");
    CHECK(src_at(screen, "if (!compile_all()) prep_skip[1].store(true);", worker) < src_at(screen, "prepare_run(prep_progress, false)", worker));
}
