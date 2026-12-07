// (tests/test_present_depth.py) gpu/vk/present_depth.h: which present the presenter waits for under FIFO, and what that
// does to the game, on a made-up display and made-up frames (nanoseconds).
//
// The model: the game's frame takes F from its start to its hand-over; the render thread hands it over only once the
// presenter is done with the frame before (its present and its wait: present_thread_drain), and the game's next frame
// starts at the hand-over. The present goes out u after the hand-over (the copy waits for the frame's GPU work: with Skip
// Upscaler Wait the upscale still runs then). The display shows one queued present a refresh, at each refresh. The
// presenter waits until present wait_target(...) is shown.
#include "../gpu/vk/present_depth.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace mkwvk::present_depth;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)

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
        // (the display: the first refresh at or after the present, and after the present before was shown)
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

int main() {
    // (the rule: the present before where Skip Upscaler Wait runs, its own elsewhere, for a trial frame and with the switch)
    CHECK(switch_of(nullptr) == Switch::rule && switch_of("1") == Switch::own && switch_of("0") == Switch::rule &&
          switch_of("10") == Switch::rule);
    CHECK(wait_back(Switch::rule, true, false) == 1);
    CHECK(wait_back(Switch::rule, false, false) == 0);
    CHECK(wait_back(Switch::rule, true, true) == 0);
    CHECK(wait_back(Switch::own, true, false) == 0);
    CHECK(wait_target(7, 0, 6) == 7 && wait_target(7, 1, 6) == 6);
    CHECK(wait_target(1, 1, 0) == 0);   // (a swapchain's first present: none before it, no wait)

    const int64_t r120 = 1000000000 / 120, r60 = 1000000000 / 60;
    // (below the refresh with the skip, the route's case: 10.5 ms frames on 120 Hz, the present 4 ms after the hand-over.
    // Waiting for its own present holds the render thread and the game loses frames; waiting for the one before never)
    {
        const Out own = run(0, r120, 10500000, 4 * kMs), before = run(1, r120, 10500000, 4 * kMs);
        std::printf("120 Hz, 10.5 ms frames, the skip: own present %.1f fps (held %.2f ms a frame), the one before %.1f fps "
                    "(held %.2f ms)\n", own.fps, own.held_ms, before.fps, before.held_ms);
        CHECK(own.held_ms > 0.3 && own.fps < before.fps - 3.0);   // (the model leaves out the GPU running dry meanwhile: the game lost more, 82 against 95)
        CHECK(before.held_ms == 0.0 && before.fps > 95.0 - 0.1);
    }
    // (without the skip the present follows the hand-over at once: the game is never held, either way)
    {
        const Out own = run(0, r120, 10500000, 200000), before = run(1, r120, 10500000, 200000);
        std::printf("120 Hz, 10.5 ms frames, no skip: own present %.1f fps (held %.2f ms), the one before %.1f fps\n", own.fps,
                    own.held_ms, before.fps);
        CHECK(own.held_ms == 0.0 && before.held_ms == 0.0 && own.fps > 95.0 - 0.1);
    }
    // (faster than the display: held to its rate either way; the queue at most one present behind the one shown waiting for
    // its own, two for the one before, a refresh more from present to screen; never the swapchain's whole queue)
    {
        const Out own = run(0, r60, 5 * kMs, 2 * kMs), before = run(1, r60, 5 * kMs, 2 * kMs);
        std::printf("60 Hz, 5 ms frames: own present %.2f fps, %d queued at most, shown %.2f ms after; the one before %.2f fps, "
                    "%d queued, %.2f ms\n", own.fps, own.most_queued, own.shown_after_ms, before.fps, before.most_queued,
                    before.shown_after_ms);
        CHECK(own.fps > 59.9 && own.fps < 60.1 && before.fps > 59.9 && before.fps < 60.1);
        CHECK(own.most_queued <= 1 && before.most_queued <= 2);
        CHECK(before.shown_after_ms > own.shown_after_ms + 0.9 * r60 / 1e6 && before.shown_after_ms < 2.0 * r60 / 1e6 + 0.01);
    }
    std::printf("all passed\n");
    return 0;
}
