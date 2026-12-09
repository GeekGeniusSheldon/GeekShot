// Stubs for Vulkan and the filesystem. The actual admission, readback and writer functions are inserted.
#include <atomic>
#include <cassert>
#include <algorithm>
#include <string_view>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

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
    assert(buffer == 1 || buffer == 2);
    auto* pixels = buffer == 1 ? clean_pixels : marked_pixels;
    std::fill_n(pixels, 16, image_pixel);
}
void capture_host_read_barrier(VkCommandBuffer, VkBuffer, VkDeviceSize) {}
void invalidate_mapped(VmaAllocation, VkDeviceSize) {}
void logf(const char*, ...) {}

static std::mutex probe_mu;
static std::condition_variable probe_changed;
static bool writing = false, release_writer = false, should_write = false;
static int callbacks = 0, last_ok = -1;
bool write_png(const char* path, const uint8_t*, uint32_t, uint32_t) {
    std::unique_lock lock(probe_mu);
    writing = true;
    probe_changed.notify_all();
    if (!probe_changed.wait_for(lock, std::chrono::seconds(5), [] { return release_writer; })) std::abort();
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
static uint8_t written_clean, written_marked;
static int64_t pair_present = -1;
static std::string pair_scene;
static bool record_test_capture(VkCommandBuffer, VkImage, VkImageView, uint32_t, uint32_t) {
    if (!overlay_available) return false;
    image_pixel += 40;
    return true;
}
static int write_shot_pair(const std::string&, const uint8_t* marked, const uint8_t* clean,
                           uint32_t w, uint32_t h, std::string& scene) {
    assert(w == 2 && h == 2);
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
/* PRODUCTION */

bool shot_ask_init(uint32_t w, uint32_t h, bool pair) {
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
void next_present(std::mutex& ui) {
    const int crop[4] = {};
    ++presents;
    std::unique_lock ui_lock(ui, std::defer_lock);
    shot_ask_record(1, 1, kShotW, kShotH, crop, static_cast<uint64_t>(presents), ui_lock);
}
void next_present() {
    std::mutex ui;
    next_present(ui);
}

void check_pair() {
    assert(!shot_pair("LS-SCENE-fixture.png", -1, pair_done, nullptr));
    // A presenter that holds the UI lock must not block replay or consume the request.
    std::mutex ui;
    assert(shot_pair("marked.png", presents, pair_done, nullptr));
    {
        std::lock_guard lock(ui);
        std::thread replay([&] { next_present(ui); });
        replay.join();
    }
    assert(!shot_asked.on && shot_asks.size() == 1);
    next_present(ui);
    const int64_t captured = presents;
    assert(shot_asked.on);
    completed_value = static_cast<uint64_t>(captured - 1);
    shot_ask_take();
    assert(shot_asked.on && pair_present == -1);
    next_present(ui);
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    {
        std::unique_lock lock(probe_mu);
        assert(probe_changed.wait_for(lock, std::chrono::seconds(5), [&] { return pair_present == captured; }));
        assert(last_ok == 1 && pair_scene == "ls-scene-fixture.png");
        assert(written_clean == captured && written_marked == captured + 40);
    }
    assert(shot_outstanding == 0);

    overlay_available = false;
    assert(shot_pair("marked.png", presents, pair_done, nullptr));
    next_present(ui);
    assert(shot_asked.on && !shot_asked.annotated);
    shot_ask_take();
    assert(shot_asked.on && pair_present == captured);
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    assert(!shot_asked.on && pair_present == presents && last_ok == 0 && pair_scene.empty());
    assert(shot_outstanding == 0);

    overlay_available = true;
    assert(shot_pair("marked.png", presents, pair_done, nullptr));
    next_present(ui);
    const int64_t refused_present = presents;
    assert(shot_asked.on && shot_asked.annotated);
    failed_submit_epoch.fetch_add(1, std::memory_order_release);
    next_present(ui);
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    assert(!shot_asked.on && pair_present == refused_present && last_ok == 0 && pair_scene.empty());
    assert(shot_outstanding == 0);
}

void begin_writer() {
    completed_value = static_cast<uint64_t>(presents);
    shot_ask_take();
    std::unique_lock lock(probe_mu);
    assert(probe_changed.wait_for(lock, std::chrono::seconds(5), [] { return writing; }));
}
void finish_writer(int expected) {
    std::unique_lock lock(probe_mu);
    const int previous = callbacks;
    release_writer = true;
    probe_changed.notify_all();
    assert(probe_changed.wait_for(lock, std::chrono::seconds(5), [&] { return callbacks > previous; }));
    assert(last_ok == expected);
    writing = release_writer = false;
}

int main() {
    check_pair();
    assert(!shot_full("", done, nullptr));
    assert(!shot_ask("unused.png", -1, nullptr, nullptr));
    for (int i = 0; i < 8; ++i) {
        assert(shot_ask("bridge.png", -1, done, nullptr));
        assert(shot_full("mod.png", done, nullptr));
    }
    assert(!shot_full("busy.png", done, nullptr));
    next_present();
    if (shot_full("busy.png", done, nullptr)) {
        std::fputs("readback freed admission before completion\n", stderr);
        return 1;
    }
    should_write = true;
    begin_writer();
    assert(!shot_ask("busy.png", -1, done, nullptr));
    finish_writer(1);
    assert(shot_ask("next.png", -1, done, nullptr));
    assert(!shot_full("busy.png", done, nullptr));

    next_present();
    should_write = false;
    begin_writer();
    assert(!shot_full("busy.png", done, nullptr));
    finish_writer(0);
    assert(shot_full("next.png", done, nullptr));
    assert(!shot_full("busy.png", done, nullptr));

    dimensions_ready = false;
    next_present();
    assert(last_ok == 0 && callbacks == 3);
    assert(shot_ask("next.png", -1, done, nullptr));
    assert(!shot_full("busy.png", done, nullptr));
    std::puts("shot admission covers queued, readback and writing phases and returns capacity after success or failure");
}
