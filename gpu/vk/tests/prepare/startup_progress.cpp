// The start-up screen (vk_progress.h): its counts, time left from the recent rate, its wording and one bar over the parts;
// a windowed start prepares behind it, a close stops the workers, and it fades to black at its end.
#include "check.h"
#include "src_rules.h"
#include "menu_sources.h"
#include "gpu/vk/vk_progress.h"
#include "std_all.h"
#include <regex>
using namespace mkwvk;
TEST_CASE("the start-up screen's counts, time left from the recent rate, its wording and its one bar") {
    CHECK(with_commas(0) == "0");
    CHECK(with_commas(999) == "999");
    CHECK(with_commas(1000) == "1,000");
    CHECK(with_commas(38741) == "38,741");
    CHECK(with_commas(1234567) == "1,234,567");

    CHECK(left_text(-1).empty());
    CHECK(left_text(3) == "a few seconds left");
    CHECK(left_text(36) == "about 40 s left");
    CHECK(left_text(40) == "about 40 s left");
    CHECK(left_text(58) == "about 1 min left");
    CHECK(left_text(150) == "about 3 min left");
    // (a key and its values, never finished words: the screen formats the key's translation once, vk_startup.cpp startup_text)
    CHECK((left_text(36).key == "about %d s left" && (left_text(36).vars == std::vector<std::string>{"40"})));
    CHECK((left_text(150).key == "about %d min left" && left_text(3).vars.empty()));
    CHECK(fill_format("environ %d s restantes", left_text(36).vars) == "environ 40 s restantes");
    CHECK((fill_format("%s / %s pipelines, 100%%", {"1,234", "5,678"}) == "1,234 / 5,678 pipelines, 100%"));
    CHECK((fill_format("%s et %s", {"a"}) == "a et %s"));
    CHECK((fill_format("Basis %.0f, %s", {"60", "DLSS FG"}) == "Basis 60, DLSS FG"));   // (the FPS counter's footer)   // (past the values: as it is)
    CHECK(version_text("v2.0.5 (source 1a2b3c4d)") == "v2.0.5");
    CHECK(version_text("v2.0.5") == "v2.0.5");
    CHECK(version_text("v2.0.5-2-g619c897-dirty (source 2c44105b)") == "v2.0.5 dev");
    CHECK(version_text("movie-sync (source 1a2b3c4d)") == "movie-sync");
    // (Longshot's names: a release candidate as its tag, a nightly as the launcher names it, a build between tags as "dev")
    CHECK(version_text("v3.0.0-rc.1 (source 1a2b3c4d)") == "v3.0.0-rc.1");
    CHECK(version_text("v3.0.0-rc.12") == "v3.0.0-rc.12");
    CHECK(version_text("v3.0.0-rc.1-5-gabc1234-dirty (source 1a2b3c4d)") == "v3.0.0-rc.1 dev");
    CHECK(version_text("v3.0.0-5-gabc1234") == "v3.0.0 dev");
    CHECK(version_text("v3.10.2") == "v3.10.2");
    CHECK(version_text("nightly-46-434712bb (source 6c70b6d8)") == "Nightly 46 \xc2\xb7 434712bb");
    CHECK(version_text("nightly-46-434712bb-dirty") == "Nightly 46 \xc2\xb7 434712bb dev");
    CHECK(version_text("nightly-46-xyz") == "nightly-46-xyz");
    CHECK(version_text("v3.0") == "v3.0");
    CHECK(version_text("unknown") == "unknown");
    CHECK(percent_text(0, 0).empty());
    CHECK(percent_text(12345, 38809) == "31%");
    CHECK(percent_text(38808, 38809) == "99%");   // (never 100% before the last one)
    CHECK(percent_text(38809, 38809) == "100%");

    // the screen: the wordmark alone for the first second, then the step, the title, the count, the time left and the hint
    {
        StartupState st;
        st.secs = 0.5, st.prepared = true, st.total = 100;
        CHECK(startup_view(st).title.empty());
        st.secs = 30, st.done = 12345, st.total = 38809, st.left = 38;
        StartupView v = startup_view(st);
        CHECK((v.step == "STEP 1 OF 2" && v.title == "Preparing shaders" && v.pct == "31%"));
        CHECK((v.left == "12,345 / 38,809 shaders" && v.right == "about 40 s left" && !v.hint.empty()));
        CHECK((v.left.key == "%s / %s shaders" && (v.left.vars == std::vector<std::string>{"12,345", "38,809"})));
        CHECK((v.fraction > 0.31 && v.fraction < 0.32));
        st.stage = 2, st.done = 6120, st.total = 10340, st.left = 4;
        v = startup_view(st);
        CHECK((v.step == "STEP 2 OF 2" && v.title == "Building pipelines" && v.left == "6,120 / 10,340 pipelines"));
        st.stage = 1, st.total = 0;   // (the predicted pipelines, not counted yet: no bar)
        v = startup_view(st);
        CHECK((v.step == "STEP 2 OF 2" && v.fraction < 0 && v.left == "Reading the pipeline notes"));
        // a warm start: the pipelines alone, no step, no "after an update" hint
        StartupState warm;
        warm.secs = 3, warm.stage = 2, warm.done = 100, warm.total = 3822;
        v = startup_view(warm);
        CHECK((v.step.empty() && v.title == "Loading pipelines" && v.hint.empty()));
        // every pipeline counted, the start not over yet: what it still does, not "a few seconds left" for as long as that
        // takes (#714)
        warm.done = 3822, warm.left = 0;
        v = startup_view(warm);
        CHECK((v.pct == "100%" && v.right == "Getting the game ready"));
        warm.saving = true;
        CHECK(startup_view(warm).right == "Saving the pipeline cache");
        warm.saving = false, warm.done = 100, warm.left = 4;
        CHECK(startup_view(warm).right == "a few seconds left");
        warm.finished = true;
        CHECK(startup_view(warm).title == "Starting the game");
        warm.secs = 0.4;   // (over before the first second: the wordmark alone, no flash of text)
        CHECK(startup_view(warm).title.empty());
        st.stopping = true;
        v = startup_view(st);
        CHECK((v.title == "Closing" && v.fraction < 0));
    }

    // a steady 400 a second: nothing said for the first seconds nor before a twentieth is done, then the rest at that rate
    ProgressClock c;
    for (int i = 0; i <= 10; i++) c.note(i * 0.25, (size_t)(i * 100), 20000);
    CHECK(c.left() < 0);
    for (int i = 11; i <= 11; i++) c.note(i * 0.25, (size_t)(i * 100), 20000);
    CHECK(c.left() < 0);   // (2.75 s in: under the first 3 s of samples)
    for (int i = 12; i <= 24; i++) c.note(i * 0.25, (size_t)(i * 100), 20000);
    CHECK(std::fabs(c.left() - 44) < 1);   // (6 s in, 2400 of 20000: past a twentieth, 17600 to go at 400/s)
    for (int i = 25; i <= 40; i++) c.note(i * 0.25, (size_t)(i * 100), 20000);
    CHECK(std::fabs(c.left() - 40) < 1);   // (10 s in, 4000 done, 16000 to go at 400/s)
    // a resumed run: 30000 of 40000 already on disk go by in two seconds, then 100 a second. The estimate soon follows the
    // slow part (the burst falls out of its window), where the average from the start would have said far less
    c.reset();
    for (int i = 0; i <= 8; i++) c.note(i * 0.25, (size_t)(i * 3750), 40000);
    double t = 2;
    size_t d = 30000;
    for (; t < 45; t += 0.5) d += 50, c.note(t, d, 40000);
    {
        const double truth = (40000.0 - d) / 100;
        CHECK(std::fabs(c.left() - truth) < truth * 0.1);
        const double from_start = (40000.0 - d) / (d / t);
        CHECK(from_start < truth / 2);   // (what the average from the start would have said)
    }
    // one slow stretch (a few heavy programs) moves what is shown a little, not five times over
    c.reset();
    t = 0, d = 0;
    for (; t < 40; t += 0.5) d += 500, c.note(t, d, 100000);
    const double before = c.left();
    for (int k = 0; k < 16; k++) t += 0.5, d += 20, c.note(t, d, 100000);
    CHECK(c.estimate(100000) > before * 1.8);   // (the unsmoothed rate did jump)
    CHECK(c.left() < c.estimate(100000) * 0.85);
    // done: nothing left; a new stage (the count going back) starts over
    c.note(t + 1, 100000, 100000);
    CHECK(c.left() == 0);
    c.note(t + 1.5, 10, 4000);
    CHECK(c.left() < 0);
    // samples closer than a quarter second are dropped, so a fast caller does not fill the window with one instant
    c.reset();
    for (int i = 0; i < 1000; i++) c.note(i * 0.001, (size_t)i, 2000);
    CHECK(c.n <= 4);
    // nothing moving for a while (a driver busy on one pipeline): no estimate rather than a division by zero
    c.reset();
    for (int i = 0; i < 40; i++) c.note(i * 0.5, 4570, 4571);
    CHECK(c.left() < 0);
    // one bar over the three parts, each in the total from the start: the predicted pipelines are not a second bar after a full one
    {
        PrepareBar b;
        b.guess(0, 38809), b.guess(1, 38809), b.guess(2, 2000);
        b.at(0, 38809, 38809);   // (every program translated: the bar is far from full, the pipelines are still to build)
        const double programs_done = b.fraction();
        CHECK((programs_done > 0.1 && programs_done < 0.5));
        b.reach(1);   // (the prediction deciding: nothing counted yet, the bar holds)
        CHECK(b.fraction() == programs_done);
        b.at(1, 0, 45882);   // (its count replaces the guess; the bar never goes back)
        CHECK(b.fraction() >= programs_done);
        b.at(1, 45881, 45882);
        CHECK(b.fraction() < 1);
        b.at(1, 45882, 45882);
        CHECK(b.fraction() < 1);   // (the noted pipelines are still to come)
        b.at(2, 1000, 2000);
        CHECK(b.fraction() < 1);
        b.at(2, 2000, 2000);
        CHECK(b.fraction() == 1);
        StartupState st;
        st.secs = 30, st.prepared = true, st.stage = 1, st.done = 100, st.total = 45882, st.whole = 0.5;
        StartupView v = startup_view(st);
        CHECK((v.fraction == 0.5 && v.pct == "50%" && v.left == "100 / 45,882 pipelines"));
        st.total = 0;   // (the prediction deciding: the bar stays, with the whole's share)
        v = startup_view(st);
        CHECK((v.fraction == 0.5 && v.left == "Reading the pipeline notes"));
        st.total = 45882, st.done = 45882, st.whole = 1;   // (the whole bar full: what is left is not counted, #714)
        CHECK(startup_view(st).right == "Getting the game ready");
        st.whole = 0.9, st.left = 3;   // (this part counted, the whole not: the time left)
        CHECK(startup_view(st).right == "a few seconds left");
        // a start with nothing to prepare: the pipelines alone fill the bar
        PrepareBar w;
        w.guess(0, 38809), w.guess(1, 38809), w.guess(2, 100);
        w.skip(0), w.skip(1);
        w.at(2, 50, 100);
        CHECK(std::fabs(w.fraction() - 0.5) < 1e-9);
        CHECK((percent_of(0.999) == "99%" && percent_of(1) == "100%" && percent_of(-1).empty()));
    }
}

static std::string fn_body(const std::string& text, const char* head) {
    const size_t at = src_at(text, head);
    return text.substr(at, text.find("\n}\n", at) - at);
}

TEST_CASE("a windowed start prepares behind the screen, a close stops the workers, the screen formats its key once") {
    const std::string main_cpp = read_repo_file("gpu/vk/vk_main.cpp"), draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const size_t s = src_at(main_cpp, "bool started_up() {");
    const std::string started = main_cpp.substr(s, src_at(main_cpp, "int start(void* hwnd) {") - s);
    src_has_all(started, {"if (!dev.offscreen) {\n            prepare_with_screen();"});
    src_in_order(started, {"prepare_with_screen();", "if (console) CloseHandle(console)"});
    const size_t p = src_at(main_cpp, "void prepare_with_screen() {");
    const std::string screen = main_cpp.substr(p, s - p);
    src_has_all(screen, {"thread_stack::thread worker(", "thread_stack::thread painter(", "present_image(nullptr", "PeekMessageA", "dev.swap_resize.store",
                         "prepare_guess(", "bar.at(", "st.whole"});
    src_has_all(main_cpp, {"void mkwvk_close_asked(void)", "prepare_stop();"});
    for (const char* fn : {"bool prepare_run(", "bool warm_libraries(", "void predict_run(", "void precompile_run("}) {
        CAPTURE(fn);
        CHECK(src_count(fn_body(draw, fn), "prepare_stopped()") >= 2);
    }
    const std::string predict = fn_body(draw, "void predict_run(");
    src_has_all(predict, {"getenv(\"RX_VK_PREDICT_S\") ? atoi(getenv(\"RX_VK_PREDICT_S\")) : 0;"});
    src_lacks(predict, {"THREAD_PRIORITY_BELOW_NORMAL", "cpus / 2"});
    const std::string prep = fn_body(draw, "bool prepare_run(");
    const size_t stop = src_at(prep, "if (prepare_stopped()) {");
    CHECK(src_at(prep, "return false;", stop) < src_at(prep, "prepared_write(", stop));
    for (const char* host : {"host/display.c", "host/posix/display_sdl.c"}) CHECK(src_has(read_repo_file(host), "rx_close_asked();"));
    const std::string text = fn_body(renderer_text(), "std::string startup_text(const ProgressText& t) {");
    src_lacks(text, {"sscanf", "rfind"});
    src_has_all(text, {"fill_format(i18n::engine(t.key.c_str()), t.vars)"});
}

TEST_CASE("the start-up screen fades to black for 0.4 s after a screen of 1.5 s or more, and the painter ends first") {
    const std::string main_cpp = read_repo_file("gpu/vk/vk_main.cpp");
    const size_t p = src_at(main_cpp, "void prepare_with_screen() {");
    const std::string prep = main_cpp.substr(p, src_at(main_cpp, "bool started_up() {") - p);
    src_has_all(prep, {"if (shown >= 1.5 && !paint_stop.load())"});
    src_in_order(prep, {"/ 0.4;", "startup_fade_to((float)std::min(f, 1.0))", "present_image"});
    const std::string join = prep.substr(src_at(prep, "worker.join();"));
    src_in_order(join, {"WaitForSingleObject(painted, ", "paint_stop.store(true)"});
    src_in_order(join, {"WaitForSingleObject(painted", "startup_screen(nullptr)"});
    const size_t w = src_at(join, "WaitForSingleObject(painted, ");
    CHECK(std::atoi(join.c_str() + w + 29) >= 1400);   // (a present and the fade)
    const std::string menu = renderer_text();
    const size_t v = src_at(menu, "int fill_startup_view(LsStartupView* out) {");
    src_has_all(menu.substr(v, src_at(menu, "void startup_screen(const StartupView* view)") - v), {"out->fade = std::clamp(startup_fade.load"});
    CHECK(std::regex_search(menu, std::regex(R"(startup_on\.store\(false, std::memory_order_release\);\s*startup_fade\.store\(0)")));
    CHECK(std::regex_search(read_repo_file("game/crates/longshot-game/src/screens/startup.rs"),
                            std::regex(R"(FADE,\s*format!\(\s*r##"\{\{"position":"absolute","inset":\{\{"left":0,"right":0,"top":0,"bottom":0\}\},"background":"#000000\{:02x\}"\}\}"##,\s*s\.fade)")));
}
