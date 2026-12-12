// Under V-Sync On (FIFO), which present the presenter waits for until shown (present_depth.h), on a made-up display: the one
// before where Skip Upscaler Wait runs (its own holds the render thread and the game loses frames), its own elsewhere, with
// RX_VK_PRESENT_SHOWN_WAIT=1 and for a trial frame. And the presenter's wiring, read in vk_replay.cpp.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/present_depth.h"
using namespace mkwvk::present_depth;


constexpr int64_t kMs = 1000000;

struct Out {
    double fps = 0, held_ms = 0;          // (the game's frames a second; the render thread's wait at a hand-over, a frame)
    int most_queued = 0;                  // (presents made and not yet shown, at a present: the most)
    double shown_after_ms = 0;            // (present to screen, the mean)
};

static Out run(int back, int64_t refresh, int64_t frame, int64_t u, int frames = 3000) {
    std::vector<int64_t> present(frames), shown(frames);
    int64_t start = 0, free_at = 0;   // (the game's frame start; when the presenter is done with the frame before)
    double held = 0, after = 0;
    int counted = 0, most = 0;
    for (int i = 0; i < frames; i++) {
        const int64_t ready = start + frame;
        const int64_t hand = std::max(ready, free_at);
        if (i >= frames / 3) held += (double)(hand - ready), counted++;
        start = hand;   // (the game's next frame starts at the hand-over)
        present[i] = hand + u;
        const int64_t not_before = std::max(present[i], i ? shown[i - 1] + 1 : 0);
        shown[i] = (not_before + refresh - 1) / refresh * refresh;
        int queued = 0;
        for (int j = i; j >= 0 && shown[j] > present[i]; j--) queued++;
        most = std::max(most, queued);
        const uint64_t target = wait_target((uint64_t)i + 1, back, i ? (uint64_t)i : 0);   // (present ids from 1)
        free_at = target ? std::max(present[i], shown[target - 1]) : present[i];
        if (i >= frames / 3) after += (double)(shown[i] - present[i]);
    }
    Out o;
    o.fps = (frames - frames / 3 - 1) * 1e9 / (double)(present[frames - 1] - present[frames / 3]);
    o.held_ms = held / counted / 1e6, o.most_queued = most, o.shown_after_ms = after / counted / 1e6;
    return o;
}

TEST_CASE("the present waited for under FIFO, and what it does to the game") {
    CHECK((switch_of(nullptr) == Switch::rule && switch_of("1") == Switch::own && switch_of("0") == Switch::rule &&
          switch_of("10") == Switch::rule));
    CHECK(wait_back(Switch::rule, true, false) == 1);
    CHECK(wait_back(Switch::rule, false, false) == 0);
    CHECK(wait_back(Switch::rule, true, true) == 0);
    CHECK(wait_back(Switch::own, true, false) == 0);
    CHECK((wait_target(7, 0, 6) == 7 && wait_target(7, 1, 6) == 6));
    CHECK(wait_target(1, 1, 0) == 0);   // (a swapchain's first present: none before it, no wait)

    const int64_t r120 = 1000000000 / 120, r60 = 1000000000 / 60;
    {
        const Out own = run(0, r120, 10500000, 4 * kMs), before = run(1, r120, 10500000, 4 * kMs);
        CHECK((own.held_ms > 0.3 && own.fps < before.fps - 3.0));   // (the model leaves out the GPU running dry meanwhile: the game lost more, 82 against 95)
        CHECK((before.held_ms == 0.0 && before.fps > 95.0 - 0.1));
    }
    {
        const Out own = run(0, r120, 10500000, 200000), before = run(1, r120, 10500000, 200000);
        CHECK((own.held_ms == 0.0 && before.held_ms == 0.0 && own.fps > 95.0 - 0.1));
    }
    {
        const Out own = run(0, r60, 5 * kMs, 2 * kMs), before = run(1, r60, 5 * kMs, 2 * kMs);
        CHECK((own.fps > 59.9 && own.fps < 60.1 && before.fps > 59.9 && before.fps < 60.1));
        CHECK((own.most_queued <= 1 && before.most_queued <= 2));
        CHECK((before.shown_after_ms > own.shown_after_ms + 0.9 * r60 / 1e6 && before.shown_after_ms < 2.0 * r60 / 1e6 + 0.01));
    }
}

static std::string between(const std::string& t, const std::string& a, const std::string& b) {
    const size_t at = src_at(t, a);
    return t.substr(at, src_at(t, b, at) - at);
}

TEST_CASE("the rule is read at the hand-over; the presenter waits after its present, on this swapchain") {
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    const std::string rule = between(replay, "int present_wait_back(bool trial) {", "\nvoid presenter_loop() {");
    const std::string loop = between(replay, "void presenter_loop() {", "\nbool present_thread_on() {");
    for (const char* n : {"present_depth::wait_back(sw, skip_tail_on(), trial)", "getenv(\"RX_VK_PRESENT_SHOWN_WAIT\")"})
        CHECK_MESSAGE(src_has(rule, n), n);
    CHECK(src_has(replay, "presenter.wait_back = present_wait_back(trial.generation != 0);"));
    CHECK_FALSE(src_has(loop, "present_wait_back("));
    CHECK_FALSE(src_has(loop, "skip_tail_on()"));
    for (const char* n : {"const int wait_back = presenter.wait_back;", "present_depth::wait_target(id, wait_back, prev_id)",
                          "wait_for_present(dev.device, sc, target, ", "&& target)", "if (made) prev_id = id, prev_at = ts;",
                          "next_id = 0, prev_id = 0;", "target == id) acknowledge_output_trial_frame(trial);",
                          "generation != ids_generation", "ids_generation = generation, next_id = 0, prev_id = 0;",
                          "shown_ms = std::chrono::duration<double, std::milli>(tw - target_at).count();",
                          "(target == id || waited_ms > kShownBlockedMs)", "const auto target_at = target == id ? ts : prev_at;",
                          "shown_wait_us.store(wait_us);", "shown_sum_us.fetch_add(wait_us)"})
        CHECK_MESSAGE(src_has(loop, n), n);
    CHECK(src_at(loop, "vkQueuePresentKHR(") < src_at(loop, "present_depth::wait_target("));
}
