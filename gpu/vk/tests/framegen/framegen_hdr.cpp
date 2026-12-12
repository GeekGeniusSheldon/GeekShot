// Frame generation's history and output images (vk_framegen.cpp ensure_size, framegen_record's setup): RGBA8 for SDR,
// RGB10A2 for Native HDR so adjacent 10-bit PQ codes survive, reused frame to frame, back to RGBA8 after; where HDR storage
// is not supported the frame bypasses generation once the queued SDR set is shown, with no images made.
#include "check.h"
#include "std_all.h"
#include <condition_variable>
#include <future>
using VkImage = int;
using VkImageView = int;
using VkCommandBuffer = int;
using VkDescriptorSetLayout = int;
using VkPipelineLayout = int;
using VkPipeline = int;
using VkSampler = int;
using VmaAllocation = void*;
constexpr int VK_NULL_HANDLE = 0, kMaxMult = 8;
enum VkFormat {
    VK_FORMAT_UNDEFINED,
    VK_FORMAT_R8G8B8A8_UNORM,
    VK_FORMAT_A2B10G10R10_UNORM_PACK32,
    VK_FORMAT_R16_SFLOAT,
    VK_FORMAT_R16G16B16A16_SFLOAT,
};
using VkImageUsageFlags = unsigned;
constexpr unsigned VK_IMAGE_USAGE_STORAGE_BIT = 1, VK_IMAGE_USAGE_SAMPLED_BIT = 2;
constexpr unsigned VK_IMAGE_USAGE_TRANSFER_SRC_BIT = 4, VK_IMAGE_USAGE_TRANSFER_DST_BIT = 8;
#include "cut/fg_hdr_img.inc"
;
#include "cut/fg_hdr_outset.inc"
;
#include "cut/fg_hdr_job.inc"
;
#include "cut/fg_hdr_pipe.inc"
;
#include "cut/fg_hdr_fixed_clock.inc"
;
#include "cut/fg_hdr_state.inc"
 fg;
struct { std::mutex present_mu; } dev;
struct PresentSourceRect { uint32_t x, y, w, h; };
PresentSourceRect present_source_rect(uint32_t w, uint32_t h, const int*) { return {0, 0, w, h}; }
std::map<VkImage, VkFormat> images;
int allocations = 0;
bool pq_supported = true;
bool init() { return true; }
bool init_pq_framegen() { return pq_supported; }
int framegen_now() { return 2; }
int multiplier() { return 2; }
void device_wait_idle_locked() {}
void drop_setup() {}
void to_general(VkCommandBuffer, VkImage) {}
void logf(const char*, ...) {}
bool make_img(Img& image, uint32_t, uint32_t, VkFormat format, VkImageUsageFlags) {
    image.image = ++allocations;
    images.emplace(image.image, format);
    return true;
}
void drop_img(Img& image) {
    images.erase(image.image);
    image = {};
}
#include "cut/fg_hdr_allocation.inc"
#include "cut/fg_hdr_record_setup.inc"
    return true;
}
constexpr auto sdr = VK_FORMAT_R8G8B8A8_UNORM;
constexpr auto pq = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
#define expect(value, reason) CHECK_MESSAGE((value), (reason))
bool frame_formats_are(VkFormat expected) {
    for (const Img& image : fg.frames)
        if (images.at(image.image) != expected) return false;
    for (const OutSet& set : fg.sets)
        for (int i = 0; i < (fg.auto_slots ? multiplier() : multiplier() - 1); ++i)
            if (images.at(set.frame[i].image) != expected) return false;
    return true;
}
long stored_code(int pq_code, VkFormat format) {
    return std::lround(pq_code * (format == pq ? 1023.0 : 255.0) / 1023.0);
}
TEST_CASE("HDR keeps adjacent PQ codes, SDR uses RGBA8, unsupported HDR bypasses frame generation") {
    expect(framegen_record(0, 1, 3840, 2160, nullptr, false, 0, 0), "SDR can record");
    expect(frame_formats_are(sdr), "SDR allocates RGBA8 history and output");
    expect(framegen_record(0, 1, 3840, 2160, nullptr, true, 0, 0), "Native HDR can record");
    expect(frame_formats_are(pq), "Native HDR allocates RGB10A2 history and output");
    for (const Img& image : {fg.frames[0], fg.sets[0].frame[0]}) {
        const auto format = images.at(image.image);
        expect(stored_code(400, format) != stored_code(401, format), "adjacent 10-bit PQ codes survive storage");
    }
    int before = allocations;
    framegen_record(0, 1, 3840, 2160, nullptr, true, 0, 0);
    expect(allocations == before, "a second HDR frame reuses its images");
    framegen_record(0, 1, 3840, 2160, nullptr, false, 0, 0);
    expect(frame_formats_are(sdr), "same-sized SDR after HDR returns to RGBA8");
    pq_supported = false;
    before = allocations;
    fg.have_prev = true;
    fg.sets[0].busy = true;
    fg.jobs.push_back({});
    auto fallback = std::async(std::launch::async, [] {
        return framegen_record(0, 1, 3840, 2160, nullptr, true, 0, 0);
    });
    using namespace std::chrono_literals;
    expect(fallback.wait_for(50ms) == std::future_status::timeout, "fallback waits for queued SDR set");
    {
        std::lock_guard lk(fg.mu);
        fg.jobs.clear();   // the display thread has taken the set, but is still presenting it
    }
    fg.cv.notify_all();
    expect(fallback.wait_for(50ms) == std::future_status::timeout, "fallback waits for SDR presentation to finish");
    {
        std::lock_guard lk(fg.mu);
        fg.sets[0].busy = false;
    }
    fg.cv.notify_all();
    expect(!fallback.get(), "unsupported HDR storage bypasses generation");
    expect(!fg.have_prev, "fallback invalidates history before SDR resumes");
    expect(allocations == before, "unsupported HDR storage allocates no fallback images");
}
