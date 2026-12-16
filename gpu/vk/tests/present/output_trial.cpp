// The output preview's trial (vk_replay.cpp, cut) with synthetic image and display receipts: a FIFO present acknowledged only
// for its own generation, swapchain and path; the backing adopted by the guest's textures; expired trials' presents dropped and
// their backing released by the watchdog without a present; and the probe's texture metadata made without throwing.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "std_all.h"
#include "check.h"
#include "source_text.h"
#include <condition_variable>
#include <new>
#include "gpu/vk/vk_new.h"

using VkImage = uint64_t;
using VkImageView = uint64_t;
using VmaAllocation = uint64_t;
enum { OUTPUT_TRIAL_EXPIRED, OUTPUT_TRIAL_PREPARING, OUTPUT_TRIAL_READY, OUTPUT_TRIAL_ACTIVE, OUTPUT_TRIAL_SHOWN };
struct VkImageCreateInfo {
    int flags{}, imageType{}, format{};
    struct { uint32_t width{}, height{}, depth{}; } extent;
    int mipLevels{}, arrayLayers{}, samples{}, tiling{}, usage{}, initialLayout{}, sharingMode{};
    const void *pNext{};
};
static struct { int device{}; } dev;
static int views_destroyed;
static void vkDestroyImageView(int, VkImageView view, const void*) { CHECK(view); ++views_destroyed; }
struct nvn_tex {
    uint64_t serial; void *pool; uint64_t gpu; uint8_t output_preview{};
    struct { uint32_t width{}, height{}; } d{};
};
static std::atomic<int> releases;
static std::mutex staging_mu;
static std::condition_variable staging_cv;
static bool staging_paused, staging_entered;
static void logf(const char*, ...) {}
struct OutputTrialBacking {
    struct Entry {
        VkImage image{};
        VmaAllocation allocation{};
        VkImageCreateInfo shape{};
        VkImageView view{};
        uint64_t serial{}, gpu{};
    } images[3];
    ~OutputTrialBacking() { releases++; }
    bool matches(uint64_t serial, VkImage image) const {
        for (const auto& candidate : images)
            if (!candidate.allocation && candidate.serial == serial && image == candidate.image) return true;
        return false;
    }
};
static std::unique_ptr<OutputTrialBacking> output_probe_backing(
        const nvn_tex *targets, bool fail, unsigned& made, uint64_t& bytes) {
    {
        std::unique_lock lk(staging_mu);
        staging_entered = true;
        staging_cv.notify_all();
        staging_cv.wait(lk, [] { return !staging_paused; });
    }
    CHECK((targets[0].serial == 101 && targets[1].serial == 102 && targets[2].serial == 103));
    CHECK((!targets[0].pool && !targets[1].pool && !targets[2].pool));
    auto backing = std::make_unique<OutputTrialBacking>();
    for (unsigned i = 0; i < 3; ++i)
        backing->images[i] = {targets[i].serial + 1000, i + 20, {}, i + 40, targets[i].serial, targets[i].gpu};
    made = fail ? 1 : 3;
    bytes = made * 4096;
    if (fail) return {};
    return backing;
}
#include "cut/output_trial.inc"

using namespace std::chrono_literals;
constexpr auto fifo = OutputPath::FifoShown;

static uint64_t start(char mode = 'v') {
    nvn_tex request[] = {{101, &releases, 800}, {102, &releases, 801}, {103, &releases, 802}};
    CHECK((request_output_probe_backing(request, mode)));
    CHECK((!request_output_probe_backing(request, mode)));
    return output_trial_generation.load();
}

static void deadline(TrialClock::time_point t) {
    std::lock_guard lk(output_trial_mu);
    output_trial.request.deadline = t;
}

TEST_CASE("the output trial: FIFO identity, adoption, expired sources dropped, cleanup without a present") {
    CHECK((!output_preview_path.load(std::memory_order_relaxed)));
    uint64_t published = 0;
    const auto apply = +[](void* data, uint64_t generation) { *static_cast<uint64_t*>(data) = generation; };
    const nvn_tex candidate{101, nullptr, 800, 1};
    uint64_t image = 0, allocation = 0;
    const auto first = start();
    const auto original = make_output_trial_frame({first, 21, 1021, true}, 0, fifo);
    CHECK((original.generation == first && original.swapchain_generation == 0 && original.path == fifo));
    CHECK((!releases && output_trial.backing));
    CHECK((!acknowledge_output_trial_frame(original)));
    auto other_image = make_output_trial_frame({first, 101, 1150, true}, 0, fifo);
    CHECK((!acknowledge_output_trial_frame(other_image)));
    auto not_rendered = make_output_trial_frame({first, 101, 1101, false}, 0, fifo);
    CHECK((!acknowledge_output_trial_frame(not_rendered)));
    CHECK((!make_output_trial_frame({first, 101, 1101, true, first}, 0, fifo).matches_backing));
    CHECK((output_trial_publish(101, apply, &published) && published == first));
    CHECK((!make_output_trial_frame({first, 101, 1101, true, first}, 0, fifo).matches_backing));
    take_output_trial_image(&candidate, {}, image, allocation);
    CHECK((image == 1101 && allocation == 20));
    const auto good = make_output_trial_frame({first, 101, 1101, true, first}, 0, fifo);
    CHECK((good.matches_backing));
    auto old_chain = good;
    old_chain.swapchain_generation = 1;
    CHECK((!acknowledge_output_trial_frame(old_chain)));
    auto other_path = good;
    other_path.path = OutputPath::Unavailable;
    CHECK((!acknowledge_output_trial_frame(other_path)));
    CHECK((acknowledge_output_trial_frame(good)));
    CHECK((!acknowledge_output_trial_frame(good)));
    CHECK((!make_output_trial_frame({first, 101, 1101, true}, 1, fifo).generation));
    CHECK((!output_trial_generation.load() && releases == 1));
    CHECK((!acknowledge_output_trial_frame(good)));

    const auto second = start();
    CHECK((second > first));
    auto late = make_output_trial_frame({second, 101, 1101, true}, 4, fifo);
    CHECK((!acknowledge_output_trial_frame(good)));
    deadline(TrialClock::now() - 1ms);
    CHECK((!acknowledge_output_trial_frame(late)));  // Check the deadline even before the watchdog wakes.
    output_trial_watchdog(output_trial_generation.load());
    CHECK((!output_trial_generation.load() && releases == 2));
    CHECK((!acknowledge_output_trial_frame(late)));

    const auto guarded = start();
    CHECK((!make_output_trial_frame({guarded, 101, 1101, true}, 4, OutputPath::Unavailable).generation));
    CHECK((!output_trial_generation.load() && releases == 2));
    const auto refused = start('g');
    CHECK((!make_output_trial_frame({refused, 101, 1101, true}, 4, fifo).generation));
    CHECK((!output_trial_generation.load() && releases == 3));
    const auto immediate = start('x');
    CHECK((!make_output_trial_frame({immediate, 101, 1101, true}, 4, fifo).generation));
    output_trial_watchdog(output_trial_generation.load());
    CHECK((!output_trial_generation.load() && releases == 3));

    const auto no_frame = start();
    CHECK((make_output_trial_frame({no_frame, 21, 1021, true}, 4, fifo).generation == no_frame));
    deadline(TrialClock::now() + 30ms);
    // No further replay, presentation or receipt. The real request watchdog releases the backing.
    const auto watch_until = TrialClock::now() + 2s;
    while (releases < 4 && TrialClock::now() < watch_until) std::this_thread::sleep_for(5ms);
    CHECK((!output_trial_generation.load() && releases == 4));

    const auto slow = start();
    {
        std::lock_guard lk(staging_mu);
        staging_paused = true;
        staging_entered = false;
    }
    bool prep_dropped = false;
    std::thread prep([slow, &prep_dropped] { prep_dropped = !make_output_trial_frame({slow, 101, 1101, true}, 4, fifo).generation; });
    {
        std::unique_lock lk(staging_mu);
        CHECK((staging_cv.wait_for(lk, 2s, [] { return staging_entered; })));
    }
    deadline(TrialClock::now() - 1ms);
    output_trial_watchdog(output_trial_generation.load());
    CHECK((!output_trial_generation.load() && releases == 4));
    const auto replacement = start();
    {
        std::lock_guard lk(staging_mu);
        staging_paused = false;
        staging_cv.notify_all();
    }
    prep.join();
    CHECK(prep_dropped);
    CHECK((output_trial_generation.load() == replacement && releases == 5 && !output_trial.backing));
    deadline(TrialClock::now() - 1ms);
    output_trial_watchdog(output_trial_generation.load());
    CHECK((!output_trial_generation.load()));
    const auto active = start('n');
    image = allocation = 0;
    CHECK((output_trial_phase(101, 0) == OUTPUT_TRIAL_PREPARING));
    CHECK((!output_trial_publish(101, apply, &published)));
    CHECK((make_output_trial_frame({active, 21, 1021, true}, 0, fifo).generation == active));
    CHECK((output_trial_phase(101, 0) == OUTPUT_TRIAL_READY));
    CHECK((output_trial_phase(102, 0) == OUTPUT_TRIAL_EXPIRED));
    CHECK((!output_trial_publish(102, apply, &published)));
    take_output_trial_image(&candidate, {}, image, allocation);
    CHECK((!image && !allocation));
    CHECK((output_trial_publish(101, apply, &published) && published == active));
    CHECK((output_trial_phase(101, 0) == OUTPUT_TRIAL_ACTIVE));
    CHECK((!output_trial_publish(101, apply, &published)));
    CHECK((output_trial_skip_present(&candidate, active)));
    const nvn_tex other{101, nullptr, 803, 1};
    const nvn_tex ordinary{101, nullptr, 800, 0};
    const nvn_tex recorded{401, nullptr, 800, 1};
    VkImageCreateInfo wrong;
    wrong.extent.width = 1024;
    take_output_trial_image(&candidate, wrong, image, allocation);
    take_output_trial_image(&other, {}, image, allocation);
    take_output_trial_image(&ordinary, {}, image, allocation);
    CHECK((!image && !allocation));
    take_output_trial_image(&recorded, {}, image, allocation);
    CHECK((image == 1101 && allocation == 20 && views_destroyed == 2));
    uint64_t second_image = 0, second_allocation = 0;
    take_output_trial_image(&candidate, {}, second_image, second_allocation);
    CHECK((!second_image && !second_allocation));
    deadline(TrialClock::now() - 1ms);
    output_trial_watchdog(output_trial_generation.load());
    CHECK((output_trial_phase(101, 0) == OUTPUT_TRIAL_EXPIRED));
    CHECK((output_trial_skip_present(&candidate, active)));
    CHECK((!output_trial_skip_present(&candidate, 0)));
    output_preview_queued_until = TrialClock::now() - 1ms;
    CHECK((output_preview_seconds() == 0));  // The guest refused before staging: restart fallback.
    output_preview_queued_until = TrialClock::now() + 2s;
    const auto unshown = start('k');
    CHECK((make_output_trial_frame({unshown, 21, 1021, true}, 0, fifo).generation == unshown));
    CHECK((output_trial_publish(101, apply, &published)));
    deadline(TrialClock::now() - 1ms);
    CHECK((output_preview_seconds() == -2));
    output_trial_watchdog(unshown);
    CHECK((output_preview_seconds() == -2));  // Cleanup must retain the activated outcome.
    output_preview_activated = false;
    output_preview_queued_until = TrialClock::now() + 2s;
    const auto asking = start('k');
    CHECK((make_output_trial_frame({asking, 21, 1021, true, 0}, 0, fifo).generation == asking));
    CHECK((output_trial_publish(101, apply, &published) && published == asking));
    take_output_trial_image(&candidate, {}, image, allocation);
    const auto stale_native = make_output_trial_frame({asking, 101, 1101, true, active}, 0, fifo);
    CHECK((!acknowledge_output_trial_frame(stale_native)));
    const auto new_native = make_output_trial_frame({asking, 101, 1101, true, asking}, 0, fifo);
    CHECK((acknowledge_output_trial_frame(new_native)));
    CHECK((output_trial_phase(101, 0) == OUTPUT_TRIAL_SHOWN));
    CHECK((output_trial.request.deadline > TrialClock::now() + 9s));
    CHECK((output_trial_phase(101, 1) == OUTPUT_TRIAL_EXPIRED));
    output_preview_queued_until = TrialClock::now() + 2s;
    const auto keeping = start('k');
    CHECK((make_output_trial_frame({keeping, 21, 1021, true, 0}, 0, fifo).generation == keeping));
    CHECK((output_trial_publish(101, apply, &published)));
    take_output_trial_image(&candidate, {}, image, allocation);
    CHECK((acknowledge_output_trial_frame(make_output_trial_frame({keeping, 101, 1101, true, keeping}, 0, fifo))));
    output_preview_swapchain = 1;
    CHECK((!output_preview_answer(true)));  // A receipt from the replaced swapchain cannot keep the trial.
    output_preview_swapchain = 0;
    CHECK((output_preview_answer(true)));
    CHECK((output_trial_phase(102, 1) == OUTPUT_TRIAL_EXPIRED));
    CHECK((output_trial_phase(101, 1) == OUTPUT_TRIAL_EXPIRED));
    CHECK((output_trial_skip_present(&candidate, asking)));
}

namespace probe {
using namespace mkwvk;
static bool refuse, seen_nothrow;
struct Texture {
    static void* operator new(size_t n, const std::nothrow_t&) noexcept {
        seen_nothrow = t_new_nothrow;
        return refuse ? nullptr : ::operator new(n, std::nothrow);
    }
    static void operator delete(void* p) noexcept { ::operator delete(p); }
};
#include "cut/output_trial_probe.inc"

TEST_CASE("the probe's texture metadata made without throwing, the flag let go") {
    refuse = true;
    CHECK((!probe_texture_metadata()));
    CHECK(seen_nothrow);
    CHECK((!t_new_nothrow));
    refuse = false;
    CHECK((probe_texture_metadata()));
    CHECK((!t_new_nothrow));
}
}

TEST_CASE("the trial's wiring") {
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    const size_t a = src_at(replay, "using TrialClock =");
    CHECK(src_has(replay.substr(a, replay.find("void present_image_with_trial(", a) - a), "while (output_trial_watchdog(generation));"));
}
