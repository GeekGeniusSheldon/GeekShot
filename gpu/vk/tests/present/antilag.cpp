// AMD Anti-Lag 2 (vk_antilag.cpp's frame calls and settings/framegen.cpp's row, cut) against a recording
// vkAntiLagUpdateAMD: no lock when unavailable, a.mu never held across the driver call (INPUT, PRESENT, OFF), Off deferred
// while a call is in flight and never overtaken by On, the row toggled from another thread, the presenter's hand-off and
// frame generation's frames. Threads raced: it runs alone.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include "check.h"

#define FAIL_PRINTF(fmt, ...) do { char failed_[256]; std::snprintf(failed_, sizeof failed_, fmt, __VA_ARGS__); FAIL(failed_); } while (0)
#include "std_all.h"
#include <condition_variable>
static struct {VkDevice device=VK_NULL_HANDLE;} dev;
constexpr uint64_t kAntiLagThisFrame=~0ull;
thread_local uint64_t antilag_present_frame=kAntiLagThisFrame;
template<class... T> void logf(const char*,T...){}
struct Call{VkAntiLagModeAMD mode;int stage;uint64_t frame;};
std::mutex calls_mu;
std::vector<Call> calls;

// Synchronized hook to block inside one specific vkAntiLagUpdateAMD call while a second thread calls Anti-Lag 2.
struct BlockHook {
    std::mutex mu;
    std::condition_variable cv;
    bool armed = false;
    int match_stage = -2;   // -1 matches mode Off (pPresentationInfo == nullptr)
    bool entered = false;
    bool release = false;
    bool released_in_time = false;
} hook;

void arm_hook(int match_stage) {
    std::lock_guard lk(hook.mu);
    hook.armed = true;
    hook.match_stage = match_stage;
    hook.entered = false;
    hook.release = false;
    hook.released_in_time = false;
}

void VKAPI_CALL record(VkDevice,const VkAntiLagDataAMD* d){
    const int st = d->pPresentationInfo ? (int)d->pPresentationInfo->stage : -1;
    const uint64_t fr = d->pPresentationInfo ? d->pPresentationInfo->frameIndex : 0;
    {
        std::lock_guard lk(calls_mu);
        calls.push_back({d->mode, st, fr});
    }
    std::unique_lock lk(hook.mu);
    if (hook.armed && st == hook.match_stage) {
        hook.armed = false;
        hook.entered = true;
        hook.cv.notify_all();
        hook.released_in_time = hook.cv.wait_for(lk, std::chrono::milliseconds(400), [] { return hook.release; });
    }
}
std::atomic<int> live_antilag{0};
#include "cut/present_antilag_menu.inc"
#include "cut/present_antilag_struct.inc"
;
#include "cut/present_antilag.inc"

TEST_CASE("Anti-Lag 2's stages, locks and Off/On ordering") {
    ScopedEnv no_switch("RX_VK_ANTILAG", nullptr);   // (wanted() reads it once: the row decides here)
    antilag_row_changed(1);
    // not available: nothing is ever called AND a.mu is never locked (NVIDIA / Steam Deck zero-lock fast path)
    {
        REQUIRE(!antilag_available());
        std::mutex done_mu;
        std::condition_variable done_cv;
        bool done = false;
        std::unique_lock hold(al().mu);
        std::thread probe([&] {
            if (antilag_frame() == 0) {
                antilag_input();
                antilag_present();
                std::lock_guard g(done_mu);
                done = true;
                done_cv.notify_all();
            }
        });
        bool ok = false;
        {
            std::unique_lock g(done_mu);
            ok = done_cv.wait_for(g, std::chrono::milliseconds(400), [&] { return done; });
        }
        hold.unlock();
        probe.join();
        if (!ok) {
            FAIL("FAIL: unavailable Anti-Lag 2 attempted to lock a.mu");
        }
        REQUIRE((calls.empty() && antilag_frame() == 0));
    }
    al().update=record;
    al().ready=true;
    REQUIRE(antilag_available());
    // before the first input stage: no frame, and a present gives nothing
    REQUIRE(antilag_frame()==0);antilag_present();REQUIRE(calls.empty());
    // a frame without frame generation: its input stage, then its present stage, with one index, mode On
    antilag_input();uint64_t f=antilag_frame();REQUIRE(f!=0);antilag_present();
    REQUIRE((calls.size()==2&&calls[0].stage==VK_ANTI_LAG_STAGE_INPUT_AMD&&calls[1].stage==VK_ANTI_LAG_STAGE_PRESENT_AMD));
    REQUIRE((calls[0].frame==f&&calls[1].frame==f&&calls[0].mode==VK_ANTI_LAG_MODE_ON_AMD&&calls[1].mode==VK_ANTI_LAG_MODE_ON_AMD));
    // frame generation: the set's game frame is shown after the game's next input stage, with its own frame's index
    calls.clear();antilag_input();const uint64_t g=antilag_frame();antilag_input();
    antilag_present_frame=0;antilag_present();REQUIRE(calls.size()==2);   // (a made frame before it: nothing)
    antilag_present_frame=g;antilag_present();
    REQUIRE((calls.size()==3&&calls[1].frame==g+1&&calls[2].stage==VK_ANTI_LAG_STAGE_PRESENT_AMD&&calls[2].frame==g));
    antilag_present_frame=kAntiLagThisFrame;
    // concurrency 1: antilag_input() must NOT hold a.mu across vkAntiLagUpdateAMD(INPUT), so a concurrent
    // antilag_present() for the previous game frame completes while INPUT is still sleeping in the driver
    {
        calls.clear();
        const uint64_t prev_f = antilag_frame();
        REQUIRE(prev_f != 0);
        arm_hook(VK_ANTI_LAG_STAGE_INPUT_AMD);
        std::thread presenter([prev_f] {
            {
                std::unique_lock lk(hook.mu);
                hook.cv.wait_for(lk, std::chrono::milliseconds(400), [] { return hook.entered; });
            }
            antilag_present_frame = prev_f;
            antilag_present();
            antilag_present_frame = kAntiLagThisFrame;
            std::lock_guard lk(hook.mu);
            hook.release = true;
            hook.cv.notify_all();
        });
        antilag_input();
        presenter.join();
        if (!hook.released_in_time) {
            FAIL("FAIL: antilag_present() blocked while antilag_input() was inside vkAntiLagUpdateAMD(INPUT) (a.mu held across wait)");
        }
        REQUIRE((calls.size()==2&&calls[0].stage==VK_ANTI_LAG_STAGE_INPUT_AMD&&calls[1].stage==VK_ANTI_LAG_STAGE_PRESENT_AMD&&calls[1].frame==prev_f));
    }
    // concurrency 2: antilag_present() must NOT hold a.mu across vkAntiLagUpdateAMD(PRESENT)
    {
        const uint64_t cur_f = antilag_frame();
        REQUIRE(cur_f != 0);
        arm_hook(VK_ANTI_LAG_STAGE_PRESENT_AMD);
        uint64_t seen_frame = 0;
        std::thread reader([&seen_frame] {
            {
                std::unique_lock lk(hook.mu);
                hook.cv.wait_for(lk, std::chrono::milliseconds(400), [] { return hook.entered; });
            }
            seen_frame = antilag_frame();
            std::lock_guard lk(hook.mu);
            hook.release = true;
            hook.cv.notify_all();
        });
        antilag_present();
        reader.join();
        if (!hook.released_in_time) {
            FAIL("FAIL: antilag_frame() blocked while antilag_present() was inside vkAntiLagUpdateAMD(PRESENT) (a.mu held across driver call)");
        }
        REQUIRE(seen_frame == cur_f);
    }
    // concurrency 3: turning off must NOT hold a.mu across vkAntiLagUpdateAMD(OFF)
    {
        calls.clear();
        antilag_row_changed(0);
        arm_hook(-1);
        uint64_t seen_frame = ~0ull;
        std::thread reader([&seen_frame] {
            {
                std::unique_lock lk(hook.mu);
                hook.cv.wait_for(lk, std::chrono::milliseconds(400), [] { return hook.entered; });
            }
            seen_frame = antilag_frame();
            std::lock_guard lk(hook.mu);
            hook.release = true;
            hook.cv.notify_all();
        });
        antilag_input();
        reader.join();
        if (!hook.released_in_time) {
            FAIL("FAIL: antilag_frame() blocked while update(false, nullptr) was inside vkAntiLagUpdateAMD(OFF) (a.mu held across driver call)");
        }
        REQUIRE((seen_frame == 0 && calls.size() == 1 && calls[0].mode == VK_ANTI_LAG_MODE_OFF_AMD && calls[0].stage == -1));
    }
    // row off steady-state: nothing else called, and no frame for a set to keep
    antilag_present();antilag_input();
    REQUIRE((calls.size()==1&&calls[0].mode==VK_ANTI_LAG_MODE_OFF_AMD&&calls[0].stage==-1&&antilag_frame()==0));
    // on again: a set made before gives nothing; the next frame's stages go out
    calls.clear();antilag_row_changed(1);
    antilag_present_frame=g+1;antilag_present();REQUIRE(calls.empty());
    antilag_present_frame=kAntiLagThisFrame;antilag_present();REQUIRE(calls.empty());   // (no input stage since)
    antilag_input();f=antilag_frame();antilag_present();
    REQUIRE((calls.size()==2&&calls[1].stage==VK_ANTI_LAG_STAGE_PRESENT_AMD&&calls[1].frame==f&&f>g+1));
    // concurrency 4: turning off while antilag_input() is in flight AND another thread observes want=0 first
    // (antilag_frame / antilag_present) must defer MODE_OFF_AMD until the in-flight MODE_ON_AMD returns, so the
    // driver always ends in MODE_OFF_AMD (emitted exactly once) rather than staying stuck On
    {
        calls.clear();
        const uint64_t prev_f = antilag_frame();
        REQUIRE(prev_f != 0);
        arm_hook(VK_ANTI_LAG_STAGE_INPUT_AMD);
        size_t calls_while_in_flight = 0;
        uint64_t seen_frame = ~0ull;
        std::thread observer([prev_f, &calls_while_in_flight, &seen_frame] {
            {
                std::unique_lock lk(hook.mu);
                hook.cv.wait_for(lk, std::chrono::milliseconds(400), [] { return hook.entered; });
            }
            antilag_row_changed(0);
            seen_frame = antilag_frame();
            antilag_present_frame = prev_f;
            antilag_present();
            antilag_present_frame = kAntiLagThisFrame;
            {
                std::lock_guard clk(calls_mu);
                calls_while_in_flight = calls.size();
            }
            std::lock_guard lk(hook.mu);
            hook.release = true;
            hook.cv.notify_all();
        });
        antilag_input();
        observer.join();
        REQUIRE((hook.released_in_time && seen_frame == 0));
        if (calls_while_in_flight != 1) {
            FAIL_PRINTF("FAIL: MODE_OFF_AMD was emitted while INPUT stage was still in flight (calls_while_in_flight=%zu)\n", calls_while_in_flight);
        }
        REQUIRE((calls.size() == 2 && calls[0].stage == VK_ANTI_LAG_STAGE_INPUT_AMD && calls.back().mode == VK_ANTI_LAG_MODE_OFF_AMD && calls.back().stage == -1));
        REQUIRE(antilag_frame() == 0);
        antilag_present();
        antilag_input();
        REQUIRE(calls.size() == 2);   // (Off sent once, steady-state Off sends nothing)
    }
    // concurrency 5: turning off while antilag_present() is in flight AND another thread observes want=0 first
    // also defers MODE_OFF_AMD until PRESENT returns, ending in a single MODE_OFF_AMD
    {
        antilag_row_changed(1);
        antilag_input();
        const uint64_t cur_f = antilag_frame();
        REQUIRE(cur_f != 0);
        calls.clear();
        arm_hook(VK_ANTI_LAG_STAGE_PRESENT_AMD);
        size_t calls_while_in_flight = 0;
        uint64_t seen_frame = ~0ull;
        std::thread observer([&calls_while_in_flight, &seen_frame] {
            {
                std::unique_lock lk(hook.mu);
                hook.cv.wait_for(lk, std::chrono::milliseconds(400), [] { return hook.entered; });
            }
            antilag_row_changed(0);
            seen_frame = antilag_frame();
            {
                std::lock_guard clk(calls_mu);
                calls_while_in_flight = calls.size();
            }
            std::lock_guard lk(hook.mu);
            hook.release = true;
            hook.cv.notify_all();
        });
        antilag_present();
        observer.join();
        REQUIRE((hook.released_in_time && seen_frame == 0));
        REQUIRE(calls_while_in_flight == 1);
        REQUIRE((calls.size() == 2 && calls[0].stage == VK_ANTI_LAG_STAGE_PRESENT_AMD && calls.back().mode == VK_ANTI_LAG_MODE_OFF_AMD && calls.back().stage == -1));
        antilag_present();
        antilag_input();
        REQUIRE(calls.size() == 2);
    }
    // concurrency 6 (L2): pausing a claimed Off inside vkAntiLagUpdateAMD(OFF) while another thread turns want=1
    // back on must NOT allow a MODE_ON_AMD call to overtake the in-flight MODE_OFF_AMD; once Off finishes, the next
    // frame starts MODE_ON_AMD cleanly
    {
        antilag_row_changed(1);
        antilag_input();
        const uint64_t prev_f = antilag_frame();
        REQUIRE(prev_f != 0);
        calls.clear();
        antilag_row_changed(0);
        arm_hook(-1);
        size_t calls_while_off_paused = 0;
        uint64_t seen_frame = ~0ull;
        std::thread reenable([prev_f, &calls_while_off_paused, &seen_frame] {
            {
                std::unique_lock lk(hook.mu);
                hook.cv.wait_for(lk, std::chrono::milliseconds(400), [] { return hook.entered; });
            }
            antilag_row_changed(1);
            antilag_input();
            antilag_present_frame = prev_f;
            antilag_present();
            antilag_present_frame = kAntiLagThisFrame;
            seen_frame = antilag_frame();
            {
                std::lock_guard clk(calls_mu);
                calls_while_off_paused = calls.size();
            }
            std::lock_guard lk(hook.mu);
            hook.release = true;
            hook.cv.notify_all();
        });
        antilag_input();
        reenable.join();
        REQUIRE(hook.released_in_time);
        if (calls_while_off_paused != 1 || seen_frame != 0) {
            FAIL_PRINTF("FAIL: MODE_ON_AMD overtook in-flight MODE_OFF_AMD (calls_while_off_paused=%zu, seen_frame=%llu)\n",
                        calls_while_off_paused, (unsigned long long)seen_frame);
        }
        REQUIRE((calls.size() == 1 && calls[0].mode == VK_ANTI_LAG_MODE_OFF_AMD && calls[0].stage == -1));
        // once Off returned, want=1 activates cleanly on the next frame
        antilag_input();
        const uint64_t next_f = antilag_frame();
        REQUIRE(next_f > prev_f);
        antilag_present();
        REQUIRE((calls.size() == 3 && calls[1].mode == VK_ANTI_LAG_MODE_ON_AMD && calls[1].stage == VK_ANTI_LAG_STAGE_INPUT_AMD && calls[1].frame == next_f));
        REQUIRE((calls[2].mode == VK_ANTI_LAG_MODE_ON_AMD && calls[2].stage == VK_ANTI_LAG_STAGE_PRESENT_AMD && calls[2].frame == next_f));
    }
    // concurrency 7 (L1): concurrent antilag_row_changed() toggles while presentation/input threads run
    {
        calls.clear();
        std::atomic<bool> stop{false};
        std::thread menu_thread([&stop] {
            for (int i = 0; i < 200; i++) antilag_row_changed(i & 1);
            stop.store(true, std::memory_order_release);
        });
        std::thread presenter([&stop] {
            while (!stop.load(std::memory_order_acquire)) {
                const uint64_t id = antilag_frame();
                if (id) {
                    antilag_present_frame = id;
                    antilag_present();
                    antilag_present_frame = kAntiLagThisFrame;
                }
            }
        });
        while (!stop.load(std::memory_order_acquire)) antilag_input();
        menu_thread.join();
        presenter.join();
        // settle Off cleanly and verify steady-state Off sends nothing further
        antilag_row_changed(0);
        antilag_input();
        const size_t after_off = calls.size();
        REQUIRE(antilag_frame() == 0);
        antilag_present();
        antilag_input();
        REQUIRE(calls.size() == after_off);
    }
    // presenter hand-off: snapshot antilag_frame() before next antilag_input() advances to f2, then present f1 on
    // presenter thread while INPUT(f2) is in flight; stale id across Off->On toggle emits nothing
    {
        antilag_row_changed(1);
        calls.clear();
        antilag_input();
        const uint64_t f1 = antilag_frame();
        REQUIRE((f1 != 0 && calls.size() == 1));
        arm_hook(VK_ANTI_LAG_STAGE_INPUT_AMD);
        std::thread presenter([f1] {
            {
                std::unique_lock lk(hook.mu);
                hook.cv.wait_for(lk, std::chrono::milliseconds(400), [] { return hook.entered; });
            }
            antilag_present_frame = f1;
            antilag_present();
            antilag_present_frame = kAntiLagThisFrame;
            std::lock_guard lk(hook.mu);
            hook.release = true;
            hook.cv.notify_all();
        });
        antilag_input();
        presenter.join();
        REQUIRE(hook.released_in_time);
        const uint64_t f2 = antilag_frame();
        REQUIRE((f2 == f1 + 1 && calls.size() == 3));
        REQUIRE((calls[1].stage == VK_ANTI_LAG_STAGE_INPUT_AMD && calls[1].frame == f2));
        REQUIRE((calls[2].stage == VK_ANTI_LAG_STAGE_PRESENT_AMD && calls[2].frame == f1));
        // stale id handed off before Off->On toggle emits nothing
        antilag_row_changed(0);
        antilag_input();
        antilag_row_changed(1);
        calls.clear();
        antilag_present_frame = f2;
        antilag_present();
        antilag_present_frame = kAntiLagThisFrame;
        REQUIRE(calls.empty());
    }
}

#include "source_text.h"

// (the device asks for the extension and its feature; the present stage goes right before vkQueuePresentKHR, on
// presenter_loop for a hand-off and in present_out otherwise; the input stage after the present, with Reflex's sleep;
// frame generation's sets keep their game frame)
TEST_CASE("Anti-Lag 2's wiring: the device, the present paths and frame generation") {
    const std::string main = read_repo_file("gpu/vk/vk_main.cpp");
    CHECK_MESSAGE(src_at(main, "antilag_device_features(tail);") < src_at(main, "vkGetPhysicalDeviceFeatures2(dev.physical, &f);"),
                  "Anti-Lag 2's feature joins the chain after the features were queried");
    const std::string source = read_repo_file("gpu/vk/vk_antilag.cpp");
    const std::string wanted_fn = src_block(source, "bool wanted()");
    CHECK_MESSAGE((src_has(wanted_fn, "antilag_row()") && !src_has(wanted_fn, "opts.antilag")),
                  "wanted() must read the atomic antilag_row(), not plain opts.antilag");
    const std::string menu_fg = read_repo_file("gpu/vk/settings/framegen.cpp");
    CHECK_MESSAGE(src_has(src_block(menu_fg, "ON_SETTINGS(framegen_rows,"), "antilag_row_changed(now.amd_anti_lag_2);"),
                  "framegen_rows does not publish the snapshot's amd_anti_lag_2 via antilag_row_changed()");
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    const std::string present = src_block(replay, "static bool present_out(uint32_t index, std::unique_lock<decltype(dev.present_mu)>& qk, OutputTrialSource trial, bool preview_path) {");
    const std::string hand = src_block(present, "if (hand_off) {");
    const std::string direct = present.substr(present.find(hand) + hand.size());
    CHECK_MESSAGE(!src_has(hand, "antilag_present("), "hand_off calls antilag_present() before handing off to presenter_loop");
    CHECK_MESSAGE((src_has(hand, "antilag_id") && src_has(hand, "antilag_frame()") && src_has(hand, "present_hand_off(")),
                  "hand_off does not snapshot antilag_id and pass it into present_hand_off()");
    CHECK_MESSAGE(src_at(hand, "antilag_available()") < src_at(hand, "antilag_frame()"),
                  "hand_off does not gate antilag_frame() on antilag_available()");
    CHECK_MESSAGE(src_at(direct, "antilag_present();") < src_at(direct, "vkQueuePresentKHR("),
                  "the direct path does not give the present stage before vkQueuePresentKHR");
    CHECK_MESSAGE(src_has(src_block(replay, "struct Presenter {"), "antilag_id"), "Presenter does not hold antilag_id");
    // (present_hand_off's definition, not its declaration)
    size_t def = src_at(replay, "void present_hand_off(");
    while (def != std::string::npos && replay.substr(def, replay.find('\n', def) - def).find('{') == std::string::npos)
        def = replay.find("void present_hand_off(", def + 1);
    REQUIRE(def != std::string::npos);
    CHECK(src_has(src_block(replay.substr(def), "void present_hand_off("), "presenter.antilag_id = antilag_id;"));
    const std::string loop = src_block(replay, "void presenter_loop() {");
    CHECK_MESSAGE(src_at(loop, "presenter.antilag_id") < src_at(loop, "lk.unlock();"), "presenter_loop does not read antilag_id under presenter.mu");
    CHECK((src_has(loop, "antilag_present_frame = antilag_id;") && src_has(loop, "antilag_present_frame = kAntiLagThisFrame;")));
    CHECK_MESSAGE((src_at(loop, "presenter_wait_copy(done)") < src_at(loop, "antilag_present();") &&
                   src_at(loop, "antilag_present();") < src_at(loop, "vkQueuePresentKHR(")),
                  "presenter_loop: antilag_present() is not after presenter_wait_copy(done) and before vkQueuePresentKHR");
    CHECK_MESSAGE(src_has(src_block(replay, "void do_present("), "reflex_sleep(); antilag_input();"),
                  "do_present: the input stage is not given after the present");
    CHECK_MESSAGE(src_has(src_block(replay, "void present_image_with_trial(VkImage src, uint32_t sw, uint32_t sh, const int crop[4], VkImageView view,\n"
                                            "                              bool source_srgb, bool allow_scale, OutputTrialSource trial, VkFormat framegen_format) {"),
                          "present_defer_into->antilag_frame = antilag_present_frame;"),
                  "a deferred present does not keep the frame it shows");
    const std::string commit = src_block(replay, "bool present_commit(");
    CHECK((src_has(commit, "antilag_present_frame = p.antilag_frame;") && src_has(commit, "antilag_present_frame = al_was;")));
    const std::string framegen = read_repo_file("gpu/vk/vk_framegen.cpp");
    CHECK_MESSAGE(src_count(src_block(framegen, "void display_main()"),
                            "antilag_present_frame = (timed ? j.set->game[f] : f == j.set->made) ? j.set->antilag_id : 0;") == 2,
                  "display_main: a set's presents (direct and present ahead) do not say which frame they show");
}
