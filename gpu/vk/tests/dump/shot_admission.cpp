// Screenshot asks over the bridge and the mod API (vk_replay.cpp shot_ask_of ... shot_ask_take, cut, on stubbed Vulkan): at most
// 16 outstanding through queue, readback and the asynchronous write; a presenter holding the UI lock blocks nothing.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "check.h"
#include "std_all.h"
#include <string_view>
#include <condition_variable>
#include <filesystem>
#include <optional>
#include <utility>
#include <sys/stat.h>
using VkCommandBuffer = int;
using VkImage = int;
using VkBuffer = int;
using VkDeviceSize = uint64_t;
using VmaAllocation = void*;
constexpr int VK_NULL_HANDLE = 0, VK_IMAGE_LAYOUT_UNDEFINED = 0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL = 1,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL = 2, VK_IMAGE_ASPECT_COLOR_BIT = 1;
struct Subresource { int aspect, mip, layer, count; };
struct Offset { int x, y, z; };
struct Extent { uint32_t w, h, d; };
struct VkBufferImageCopy { uint64_t bytes; int row, height; Subresource resource; Offset origin; Extent extent; };
struct PresentSourceRect { uint32_t w, h; };
constexpr uint32_t kShotW = 2, kShotH = 2;
static int64_t presents = 0;
static uint64_t completed_value = 0;
static uint64_t retirement_value = 0;
uint64_t vk_retirement_value() { return retirement_value; }
static std::atomic<uint64_t> failed_submit_epoch{0};
static bool dimensions_ready = true;
uint64_t completed() { return completed_value; }
bool shot_dimensions_ready() { return dimensions_ready; }
PresentSourceRect present_source_rect(uint32_t w, uint32_t h, const int[4]) { return {w, h}; }
void image_barrier(VkCommandBuffer, VkImage, int, int) {}
static uint8_t image_pixel;
static uint8_t clean_pixels[16], marked_pixels[16];
void blit_crop(VkCommandBuffer, VkImage, uint32_t, uint32_t, const int[4], VkImage, int, uint32_t, uint32_t) {
    image_pixel = static_cast<uint8_t>(presents);
}
void vkCmdCopyImageToBuffer(VkCommandBuffer, VkImage, int, VkBuffer buffer, int, const VkBufferImageCopy*) {
    CHECK((buffer == 1 || buffer == 2));
    auto* pixels = buffer == 1 ? clean_pixels : marked_pixels;
    std::fill_n(pixels, 16, image_pixel);
}
void capture_host_read_barrier(VkCommandBuffer, VkBuffer, VkDeviceSize) {}
// (the mapping is invalidated by whoever copies it: the check records that thread, and holds a writer there
// until the present thread has had its chance to overwrite the bytes)
static std::mutex invalidate_mu;
static std::condition_variable invalidate_changed;
static std::thread::id invalidate_thread, caller_thread;
static bool invalidated = false, block_invalidate = false, release_invalidate = false;
void invalidate_mapped(VmaAllocation, VkDeviceSize) {
    std::unique_lock lock(invalidate_mu);
    invalidate_thread = std::this_thread::get_id();
    invalidated = true;
    invalidate_changed.notify_all();
    if (block_invalidate && invalidate_thread != caller_thread)
        invalidate_changed.wait(lock, [] { return release_invalidate; });
}
void logf(const char*, ...) {}
void SetThreadDescription(int, const wchar_t*) {}   // (a writer names itself: on Linux that also sheds an inherited pin)
int GetCurrentThread() { return 0; }
static std::mutex probe_mu;
static std::condition_variable probe_changed;
static bool writing = false, release_writer = false, should_write = false;
static int callbacks = 0, last_ok = -1;
static uint8_t written_clean, written_marked;
bool write_png(const char* path, const uint8_t* px, uint32_t, uint32_t) {
    std::unique_lock lock(probe_mu);
    writing = true;
    written_clean = px[0];
    probe_changed.notify_all();
    REQUIRE(probe_changed.wait_for(lock, std::chrono::seconds(5), [] { return release_writer; }));
    if (!should_write) return false;
    FILE* file = std::fopen(path, "wb");
    return file && std::fclose(file) == 0;
}
void done(void*, int64_t, int ok) {
    std::lock_guard lock(probe_mu);
    last_ok = ok;
    ++callbacks;
    probe_changed.notify_all();
}
using VkImageView = int;
static bool overlay_available = true;
static int64_t pair_present = -1;
static std::string pair_scene;
uint64_t pause_scene_display();
static uint64_t captured_display;
static bool record_test_capture(VkCommandBuffer, VkImage, VkImageView, uint32_t, uint32_t) {
    captured_display = pause_scene_display();
    if (!overlay_available) return false;
    image_pixel += 40;
    return true;
}
static int write_shot_pair(const std::string&, const uint8_t* marked, const uint8_t* clean,
                           uint32_t w, uint32_t h, std::string& scene) {
    CHECK((w == 2 && h == 2));
    {
        std::lock_guard lock(probe_mu);
        written_marked = marked[0];
        written_clean = clean[0];
    }
    scene = "ls-scene-fixture.png";
    return 1;
}
static int pair_done(void*, int64_t present, int status, const char* scene) {
    std::lock_guard lock(probe_mu);
    last_ok = status;
    pair_present = present;
    pair_scene = scene ? scene : "";
    probe_changed.notify_all();
    return 1;
}
bool shot_ask_init(uint32_t w, uint32_t h, bool pair);
const char* test_getenv(std::string_view name) {
    if (name == "RX_VK_SHOTS") return ".";
    if (name == "RX_VK_SHOT_EVERY") return "100";
    if (name == "RX_VK_SHOT_FROM") return "102";
    if (name == "RX_VK_SHOT_TO") return "103";
    if (name == "RX_VK_SHOT_GO") return "shot.go";
    return nullptr;
}
namespace mkwvk {   // (vk_paths.h is not in this cut: its env_path, over the test's environment)
std::optional<std::string> env_path(const char* name) {
    const char* v = test_getenv(name);
    return v ? std::optional<std::string>(v) : std::nullopt;
}
}  // namespace mkwvk
#define getenv test_getenv
#include "cut/shot_admission.inc"
#undef getenv
static int ask_inits = 0;
bool shot_ask_init(uint32_t w, uint32_t h, bool pair) {
    ++ask_inits;
    ask_w = w;
    ask_h = h;
    ask_buf = 1;
    ask_map = clean_pixels;
    if (pair) {
        ask_annotated = 2;
        ask_annotated_map = marked_pixels;
    }
    return w == 2 && h == 2;
}
bool next_present(std::mutex& ui) {
    const int crop[4] = {};
    ++presents;
    const bool timed = timed_shot_due(presents);
    std::unique_lock ui_lock(ui, std::defer_lock);
    shot_ask_record(1, 1, kShotW, kShotH, crop, static_cast<uint64_t>(presents), ui_lock);
    return timed;
}
bool next_present() {
    std::mutex ui;
    return next_present(ui);
}
void check_timer() {
    // No bridge requests. A timed shot needs a clean scene and the window still needs the body.
    presents = 98;
    for (bool due : {false, true, false, true, true, false}) {
        CHECK(pause_body_in_scene(11) == !due);
        if (!due) pause_body_recorded();
        CHECK(next_present() == due);
        CHECK(pause_scene_display() == (due ? 0u : 11u));
    }
    // When the trigger changes between the native draw and present, the two must still agree.
    CHECK(pause_body_in_scene(11));
    FILE* file = std::fopen("shot.go", "wb");
    REQUIRE(file != nullptr);
    REQUIRE(std::fclose(file) == 0);
    CHECK(pause_body_in_scene(11));
    pause_body_recorded();
    CHECK(!next_present());
    CHECK(pause_scene_display() == 11);
    CHECK(!pause_body_in_scene(11));
    REQUIRE(std::filesystem::remove("shot.go"));
    CHECK(!pause_body_in_scene(11));
    CHECK(next_present());
    CHECK(pause_scene_display() == 0);
    CHECK(shot_asks.empty());
}
void check_pair() {
    CHECK(!shot_pair("LS-SCENE-fixture.png", -1, pair_done, nullptr));
    // A presenter that holds the UI lock must not block replay or consume the request.
    std::mutex ui;
    // A request can arrive after this frame's native pause draw. That frame already contains the body.
    CHECK(pause_body_in_scene(11));
    CHECK(shot_pair("marked.png", presents, pair_done, nullptr));
    CHECK(pause_body_in_scene(11));
    pause_body_recorded();
    next_present(ui);
    REQUIRE((!shot_asked.on && shot_asks.size() == 1));
    CHECK(pause_scene_display() == 11);
    CHECK(!pause_body_in_scene(11));
    bool overlay = false;
    {
        std::lock_guard lock(ui);
        std::thread replay([&] {
            next_present(ui);
            overlay = pause_scene_display() == 0;
        });
        replay.join();
    }
    CHECK((!shot_asked.on && shot_asks.size() == 1));
    CHECK((overlay && pause_scene_display() == 11));   // only the thread presenting that clean frame
    constexpr uint64_t visit = 0x10000000c;
    CHECK(!pause_body_in_scene(visit));
    // A held present reuses an already completed logical value. The next actual
    // signal covers both the capture vertices and the two readbacks.
    retirement_value = static_cast<uint64_t>(presents + 2);
    next_present(ui);
    retirement_value = 0;
    const int64_t captured = presents;
    CHECK(captured_display == visit);
    CHECK(pause_scene_display() == 0);
    CHECK(shot_asked.on);
    CHECK(pause_body_in_scene(11));
    pause_body_recorded();
    completed_value = static_cast<uint64_t>(captured);
    shot_ask_take();
    REQUIRE(shot_asked.on);
    CHECK(pair_present == -1);
    next_present(ui);
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    {
        std::unique_lock lock(probe_mu);
        CHECK(probe_changed.wait_for(lock, std::chrono::seconds(5), [&] { return pair_present == captured; }));
        CHECK((last_ok == 1 && pair_scene == "ls-scene-fixture.png"));
        CHECK((written_clean == captured && written_marked == captured + 40));
    }
    CHECK(shot_outstanding == 0);
    overlay_available = false;
    CHECK(shot_pair("marked.png", presents, pair_done, nullptr));
    next_present(ui);
    CHECK(captured_display == 0);
    CHECK((shot_asked.on && !shot_asked.annotated));
    shot_ask_take();
    CHECK((shot_asked.on && pair_present == captured));
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    CHECK((!shot_asked.on && pair_present == presents && last_ok == 0 && pair_scene.empty()));
    CHECK(shot_outstanding == 0);
    overlay_available = true;
    CHECK(shot_pair("marked.png", presents, pair_done, nullptr));
    next_present(ui);
    const int64_t refused_present = presents;
    CHECK((shot_asked.on && shot_asked.annotated));
    failed_submit_epoch.fetch_add(1, std::memory_order_release);
    next_present(ui);
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    CHECK((!shot_asked.on && pair_present == refused_present && last_ok == 0 && pair_scene.empty()));
    CHECK(shot_outstanding == 0);
    // A single shot as well: the later signal passes its refused copy too, and what the readback holds then is
    // another picture's (or nothing). Its ask fails; a writer, were one started, would write at once.
    {
        std::lock_guard lock(probe_mu);
        should_write = release_writer = true;
    }
    const int before = callbacks;
    CHECK(shot_full("refused.png", done, nullptr));
    next_present(ui);
    REQUIRE(shot_asked.on);
    failed_submit_epoch.fetch_add(1, std::memory_order_release);
    next_present(ui);
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    {
        std::unique_lock lock(probe_mu);
        REQUIRE(probe_changed.wait_for(lock, std::chrono::seconds(5), [&] { return callbacks > before; }));
        CHECK_MESSAGE(last_ok == 0, "a single shot whose copy was refused was written");
        writing = release_writer = should_write = false;
    }
    CHECK((!shot_asked.on && shot_outstanding == 0));
}
void begin_writer() {
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    std::unique_lock lock(probe_mu);
    CHECK(probe_changed.wait_for(lock, std::chrono::seconds(5), [] { return writing; }));
}
void finish_writer(int expected) {
    std::unique_lock lock(probe_mu);
    const int previous = callbacks;
    release_writer = true;
    probe_changed.notify_all();
    CHECK(probe_changed.wait_for(lock, std::chrono::seconds(5), [&] { return callbacks > previous; }));
    CHECK(last_ok == expected);
    writing = release_writer = false;
}

// (the code under test writes its pictures in the working folder: a scratch one, never the checkout)
static TempDir scratch;
static const bool in_scratch = (std::filesystem::current_path(scratch.path), true);

// Each case starts from a fresh fixture, so none depends on the order the cases run in (--order-by=rand): no shot
// queued, being read back or with a writer, nothing paused, no signal held back.
void fresh_shots() {
    {
        std::lock_guard lk(shot_ask_mu);
        REQUIRE(shot_writers == 0);   // (a writer still running would read what this resets)
        shot_asks.clear();
        shot_outstanding = 0;
    }
    shot_asked.on = shot_asked.annotated = false;
    shot_asked.ask = ShotAsk{};
    pause_layer = PauseLayer::None;
    pause_marker = 0;
    present_pause_display = 0;
    presents = 0;
    completed_value = retirement_value = 0;
    dimensions_ready = overlay_available = true;
    {
        std::lock_guard lock(probe_mu);
        writing = release_writer = should_write = false;
    }
    {
        std::lock_guard lock(invalidate_mu);
        invalidated = block_invalidate = false;
        release_invalidate = true;
    }
}

// The mapped readback is the writer thread's to copy: the present's take hands it over and returns, the mapping
// stays owned until the copy is done, and the bytes are read after the handover, not before it.
void check_readback_handoff() {
    fresh_shots();
    // A failure below must not leave a writer blocked in invalidate_mapped for the next case.
    struct ReleaseInvalidate {
        ~ReleaseInvalidate() {
            std::lock_guard lock(invalidate_mu);
            block_invalidate = false;
            release_invalidate = true;
            invalidate_changed.notify_all();
        }
    } release_at_end;
    caller_thread = std::this_thread::get_id();
    {
        std::lock_guard lock(invalidate_mu);
        invalidated = false, block_invalidate = true, release_invalidate = false;
        invalidate_thread = std::thread::id();
    }
    ask_inits = 0;
    should_write = true;
    CHECK(shot_full("handoff.png", done, nullptr));
    next_present();
    REQUIRE(shot_asked.on);
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    {
        std::unique_lock lock(invalidate_mu);
        REQUIRE(invalidate_changed.wait_for(lock, std::chrono::seconds(5), [] { return invalidated; }));
        CHECK_MESSAGE(invalidate_thread != caller_thread, "the present thread copied the readback");
    }
    // A second ask waits for the readback: re-making it would overwrite the bytes the writer still reads.
    CHECK(shot_full("next.png", done, nullptr));
    next_present();
    CHECK_MESSAGE(ask_inits == 1, "a new ask re-made the readback while a writer still read it");
    clean_pixels[0] = 0xAB;
    {
        std::lock_guard lock(invalidate_mu);
        release_invalidate = true;
        invalidate_changed.notify_all();
    }
    {
        std::unique_lock lock(probe_mu);
        const int previous = callbacks;
        release_writer = true;
        probe_changed.notify_all();
        REQUIRE(probe_changed.wait_for(lock, std::chrono::seconds(5), [&] { return callbacks > previous; }));
        CHECK_MESSAGE(written_clean == 0xAB, "the pixels were copied before the writer thread read them");
    }
    {
        std::lock_guard lock(probe_mu);
        writing = release_writer = false;
    }
    // Drain the second ask (and, after a failure above, whatever the first left behind).
    {
        std::lock_guard lock(invalidate_mu);
        block_invalidate = false, release_invalidate = true;
    }
    should_write = false;
    {
        std::lock_guard lock(probe_mu);
        release_writer = false;
    }
    next_present();
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    {
        std::unique_lock lock(probe_mu);
        REQUIRE(probe_changed.wait_for(lock, std::chrono::seconds(5), [] { return writing; }));
        const int previous = callbacks;
        release_writer = true;
        probe_changed.notify_all();
        REQUIRE(probe_changed.wait_for(lock, std::chrono::seconds(5), [&] { return callbacks > previous; }));
    }
    {
        std::lock_guard lock(probe_mu);
        writing = release_writer = false;
    }
    CHECK(shot_outstanding == 0);
}

TEST_CASE("a readback is copied on the writer's thread, and stays owned until it is") { check_readback_handoff(); }

// A held present runs after later values are done, its own among them: its logical value is already complete when its
// copy is recorded. A single shot's readback is handed to the writer only once a signal after that copy is done, as a pair's.
void check_held_present_single() {
    fresh_shots();
    should_write = true;
    CHECK(shot_full("held.png", done, nullptr));
    const int64_t captured = presents + 1;
    completed_value = static_cast<uint64_t>(captured);   // (the held present's own value, done before its copy ran)
    retirement_value = static_cast<uint64_t>(captured + 2);   // (the next signal: after every recording so far)
    next_present();
    retirement_value = 0;
    REQUIRE(shot_asked.on);
    shot_ask_take();
    CHECK_MESSAGE(shot_asked.on, "a held present's readback was handed over before a signal covered its copy");
    completed_value = static_cast<uint64_t>(captured + 2);
    shot_ask_take();
    CHECK(!shot_asked.on);
    {
        std::unique_lock lock(probe_mu);
        const int previous = callbacks;
        release_writer = true;
        probe_changed.notify_all();
        REQUIRE(probe_changed.wait_for(lock, std::chrono::seconds(5), [&] { return callbacks > previous; }));
        CHECK(last_ok == 1);
        writing = release_writer = false;
    }
    should_write = false;
    CHECK(shot_outstanding == 0);
}

TEST_CASE("a single shot taken at a held present waits for the signal that covers its copy") { check_held_present_single(); }

TEST_CASE("screenshot asks are bounded through queue, readback and write, and capacity comes back after success or failure") {
    fresh_shots();
    const int callbacks_before = callbacks;
    check_timer();
    check_pair();
    CHECK(!shot_full("", done, nullptr));
    CHECK(!shot_ask("unused.png", -1, nullptr, nullptr));
    for (int i = 0; i < 8; ++i) {
        CHECK(shot_ask("bridge.png", -1, done, nullptr));
        CHECK(shot_full("mod.png", done, nullptr));
    }
    CHECK(!shot_full("busy.png", done, nullptr));
    next_present();
    CHECK_MESSAGE(!shot_full("busy.png", done, nullptr), "readback freed admission before completion");
    should_write = true;
    begin_writer();
    CHECK(!shot_ask("busy.png", -1, done, nullptr));
    finish_writer(1);
    CHECK(shot_ask("next.png", -1, done, nullptr));
    CHECK(!shot_full("busy.png", done, nullptr));
    REQUIRE(shot_asks.front().full);
    CHECK(!pause_body_in_scene(11));
    next_present();
    CHECK(pause_scene_display() == 0);
    should_write = false;
    begin_writer();
    CHECK(!shot_full("busy.png", done, nullptr));
    finish_writer(0);
    CHECK(shot_full("next.png", done, nullptr));
    CHECK(!shot_full("busy.png", done, nullptr));
    CHECK(!pause_body_in_scene(11));
    dimensions_ready = false;
    next_present();
    CHECK((last_ok == 0 && callbacks == callbacks_before + 4));   // (and the refused single shot in check_pair)
    CHECK(shot_ask("next.png", -1, done, nullptr));
    CHECK(!shot_full("busy.png", done, nullptr));
}
