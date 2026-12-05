// Authored API spies around functions inserted from vk_framegen.cpp by test_upscale_independent.py.
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <map>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <utility>
#include "vk_present_rect.h"
using mkwvk::PresentSourceRect;
using mkwvk::present_source_rect;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using VkImage = uint64_t;
using VkImageView = uint64_t;
using VkSampler = uint64_t;
using VkCommandBuffer = int;
using VkDescriptorType = int;
using VkImageUsageFlags = int;
using VkFormat = int;
constexpr uint64_t VK_NULL_HANDLE = 0;
constexpr int VK_SUCCESS = 0, VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO = 1;
constexpr int VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER = 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE = 3;
constexpr int VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE = 4, VK_FILTER_LINEAR = 5, VK_FILTER_NEAREST = 6;
constexpr int VK_FORMAT_R8G8B8A8_UNORM = 7, VK_IMAGE_LAYOUT_GENERAL = 8, VK_IMAGE_ASPECT_COLOR_BIT = 9;
constexpr int VK_FORMAT_A2B10G10R10_UNORM_PACK32 = 10;
constexpr int VK_IMAGE_USAGE_SAMPLED_BIT = 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT = 2;
constexpr int VK_IMAGE_USAGE_STORAGE_BIT = 4, VK_IMAGE_USAGE_TRANSFER_SRC_BIT = 8;
const uint32_t FG_SCALE_COMP_SPV[] = {123}, FG_SCALE_PQ_COMP_SPV[] = {456};
// (gpu/vk/vk_builtin_spv.h's lookup as with RX_VK_SHADER_DIR unset: the compiled-in words themselves)
#define BUILTIN_SPV_ARGS(words) words, sizeof words
struct Img { VkImage image = 0; VkImageView view = 0; };
struct Pipe { uint64_t set = 0, layout = 0, pipe = 0; };
struct VkSamplerCreateInfo {
    int sType, addressModeU = 0, addressModeV = 0, addressModeW = 0;
    float maxLod = 0; int magFilter = 0, minFilter = 0;
};
struct Offset { int x = 0, y = 0, z = 0; };
struct Layers { int aspect = 0, level = 0, first = 0, count = 0; };
struct VkImageBlit { Layers srcSubresource, dstSubresource; Offset srcOffsets[2], dstOffsets[2]; };
struct Extent { uint32_t width = 0, height = 0, depth = 0; };
struct VkImageCopy { Layers srcSubresource; Offset srcOffset; Layers dstSubresource; Offset dstOffset; Extent extent; };
// (fx: a mod's output effect of the SDR picture on, the CRT filter's for one, as vk_effects.cpp says, set here as the test's own)
// (the menu's Window scaling filter as framegen_scale reads it: an int, or one the menu changes meanwhile (change: 0 at
// each reading, k once after the k-th, then held): the pass's mode and its log line must still name the same filter. A
// copy is one reading, held, as an int's copy is)
struct Upscale {
    mutable int v = 0, count = 0;
    int change = -1;
    Upscale() = default;
    Upscale(const Upscale& o) : v(int(o)) {}
    Upscale& operator=(const Upscale& o) { v = int(o), count = 0, change = -1; return *this; }
    Upscale& operator=(int x) { v = x; return *this; }
    operator int() const {
        const int r = v;
        count++;
        if (change == 0 || count == change) v = v == 1 ? 2 : 1;
        return r;
    }
};
struct { Upscale upscale; int framegen = 0, fx = 0; } opts;
struct LsSettings { int sharpness = 0; } now_settings;   // (the game's snapshot)
const LsSettings& settings_now() { return now_settings; }
int framegen_running() { return opts.framegen; }   // (vk_framegen.cpp: the row's value, no change waiting for a restart)
namespace headset { bool on() { return false; } }   // (vk_headset.h)
enum { MKWVK_FX_PRESENT_SDR, MKWVK_FX_PRESENT_EXPANDED, MKWVK_FX_PRESENT_NATIVE };
enum { MKWVK_FX_STAGE_SDR, MKWVK_FX_STAGE_NITS };
int fx_present(bool pq) { return pq ? MKWVK_FX_PRESENT_NATIVE : MKWVK_FX_PRESENT_SDR; }
// (an effect of the SDR picture is never drawn on Native HDR's PQ codes: vk_effects.cpp in_stage)
bool fx_output_any(int stage, int present) {
    return opts.fx && stage == MKWVK_FX_STAGE_SDR && present != MKWVK_FX_PRESENT_NATIVE;
}
struct SpyMutex {
    bool held = false;
    void lock() { CHECK(!held); held = true; }
    void unlock() { CHECK(held); held = false; }
};
struct { bool push_descriptor = true, offscreen = false; int device = 1; SpyMutex present_mu; } dev;
// Only used by framegen_on and by the original scaler's negative control. No interpolation is initialized.
struct {
    bool init = false, failed = false, thread_started = false;
    Pipe scale; VkSampler linear = 0; Img cropped, scaled;
    uint32_t cropped_w = 0, cropped_h = 0, scaled_w = 0, scaled_h = 0;
} fg;
bool dlssg_active() { return false; }   // (vk_dlssg.cpp: NVIDIA DLSS Frame Generation not running; framegen_on asks)
bool vkCmdPushDescriptorSetKHR = true;
int pipe_calls = 0, sampler_calls = 0, image_calls = 0, dispatches = 0, blits = 0, copies = 0, logs = 0;
int destroyed_pipes = 0, destroyed_layouts = 0, destroyed_sets = 0, waits = 0, flushes = 0;
bool pipe_fail = false, sampler_fail = false, image_fail = false, pq_pipe_fail = false;
uint64_t next_handle = 100;
std::map<VkImageView, std::pair<uint32_t, uint32_t>> view_size;   // (each image made, by its view)
uint32_t made_w = 0, made_h = 0, dispatched_w = 0, dispatched_h = 0, dst_w = 0, dst_h = 0;
int made_usage = 0, made_format = 0, dispatched_mode = -1;
uint64_t dispatched_pipe = 0;
float dispatched_x0 = -1, dispatched_x1 = -1;
int dispatched_side = -1;
int dispatched_crop[4] = {-1, -1, -1, -1};
VkImageView sampled_view = 0;
VkImageBlit last_blit;
VkImageCopy last_copy;
// (fg_scale's pipeline is 3; fg_scale_pq's, the game's own HDR10 picture's, 5)
bool make_pipe(Pipe& p, const uint32_t* code, size_t bytes, std::initializer_list<int> types, uint32_t push) {
    const bool pq = code == FG_SCALE_PQ_COMP_SPV;
    CHECK((pq ? bytes == sizeof FG_SCALE_PQ_COMP_SPV : code == FG_SCALE_COMP_SPV && bytes == sizeof FG_SCALE_COMP_SPV));
    CHECK(types.size() == 3 && push == 32);
    CHECK(*types.begin() == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && *(types.begin() + 1) == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
    const bool fail = pq ? pq_pipe_fail : pipe_fail;
    ++pipe_calls; p.set = 1; p.layout = 2; p.pipe = fail ? 0 : pq ? 5 : 3; return !fail;
}
int vkCreateSampler(int, const VkSamplerCreateInfo* s, void*, VkSampler* out) {
    CHECK(s->magFilter == VK_FILTER_LINEAR && s->minFilter == VK_FILTER_LINEAR);
    ++sampler_calls; *out = sampler_fail ? 0 : 4; return sampler_fail ? -1 : VK_SUCCESS;
}
void vkDestroyPipeline(int, uint64_t, void*) { ++destroyed_pipes; }
void vkDestroyPipelineLayout(int, uint64_t, void*) { ++destroyed_layouts; }
void vkDestroyDescriptorSetLayout(int, uint64_t, void*) { ++destroyed_sets; }
void queue_flush_locked() { CHECK(dev.present_mu.held); ++flushes; }
void vkDeviceWaitIdle(int) {
    CHECK(dev.present_mu.held); // the real scaler must take the submit lock before waiting
    CHECK(flushes > waits); // upstream batching must be drained before waiting for idle
    ++waits;
}
// vk_replay.cpp's helper (it also takes the present queue's own lock, which this fixture has no queue for): drain, then idle
void device_wait_idle_locked() { queue_flush_locked(); vkDeviceWaitIdle(dev.device); }
void drop_img(Img& i) { i = {}; }
bool make_img(Img& i, uint32_t w, uint32_t h, int format, int usage) {
    CHECK(w && h && (format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_A2B10G10R10_UNORM_PACK32));
    ++image_calls; made_w = w; made_h = h; made_usage = usage; made_format = format;
    if (image_fail) { image_fail = false; i.image = ++next_handle; return false; } // image made, view failed
    i.image = ++next_handle; i.view = ++next_handle; view_size[i.view] = {w, h}; return true;
}
void to_general(int, VkImage image) { CHECK(image); }
void full_barrier(int) {}
void vkCmdBlitImage(int, VkImage src, int, VkImage dst, int, int count, const VkImageBlit* b, int filter) {
    CHECK(src == 11 && dst && count == 1 && filter == VK_FILTER_NEAREST);
    ++blits; last_blit = *b;
}
void vkCmdCopyImage(int, VkImage src, int, VkImage dst, int, int count, const VkImageCopy* c) {
    CHECK(src == 11 && dst && count == 1);
    ++copies; last_copy = *c;
}
void pass(int, const Pipe& p, std::initializer_list<std::pair<VkImageView, VkSampler>> b,
          uint32_t w, uint32_t h, const void* data, uint32_t bytes) {
    CHECK((p.pipe == 3 || p.pipe == 5) && b.size() == 3 && b.begin()->first && b.begin()->second == 4 && bytes == 32);
    CHECK((b.begin() + 2)->first && (b.begin() + 2)->second == 4);
    CHECK((b.begin() + 1)->first && !(b.begin() + 1)->second);
    struct PC { int mode; float x0, x1; int side; int crop[4]; } pc;
    std::memcpy(&pc, data, sizeof pc);
    ++dispatches; dispatched_mode = pc.mode;
    dispatched_side = pc.side; dispatched_x0 = pc.x0; dispatched_x1 = pc.x1;
    std::memcpy(dispatched_crop, pc.crop, sizeof dispatched_crop);
    dispatched_w = w; dispatched_h = h; sampled_view = b.begin()->first; dispatched_pipe = p.pipe;
    const auto out = view_size.find((b.begin() + 1)->first);   // (the image the pass stores into, when this fixture made it)
    dst_w = out == view_size.end() ? 0 : out->second.first, dst_h = out == view_size.end() ? 0 : out->second.second;
}
char log_text[512];   // (the last line logged)
// (its arguments as logf's: the filter, read once into whatever type the scaler keeps it in, an int)
template <class T> T log_arg(T v) { return v; }
int log_arg(const Upscale& u) { return int(u); }
template <class... A> void logf(const char* format, A... a) {
    CHECK(dispatches > 0); ++logs;
    if constexpr (sizeof...(a) == 0) std::snprintf(log_text, sizeof log_text, "%s", format);
    else std::snprintf(log_text, sizeof log_text, format, log_arg(a)...);
}
// This spy covers the production scaler's routing into the output effects, not their pixels/resources.
int fx_calls = 0, fx_after_dispatches = 0;
uint32_t fx_sw = 0, fx_sh = 0, fx_dw = 0, fx_dh = 0;
bool fx_available = true;
VkImageView fx_source = 0;
VkImage output_stage(int, VkImageView src, uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh, bool pq);
// PRODUCTION_FUNCTIONS
VkImage output_stage(int, VkImageView src, uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh, bool pq) {
    CHECK(!pq);
    ++fx_calls; fx_sw = sw; fx_sh = sh; fx_dw = dw; fx_dh = dh; fx_source = src;
    fx_after_dispatches = dispatches;
    if (!fx_available) return VK_NULL_HANDLE;
    scale.output_view = 99; return 98;
}
bool crop_is_now(int x, int y, int w, int h) {
    return dispatched_crop[0] == x && dispatched_crop[1] == y && dispatched_crop[2] == w && dispatched_crop[3] == h;
}
void reset() {
    scale = {}; fg = {}; opts = {}; now_settings = {}; wide_now = WideSides{}; dev.push_descriptor = true; vkCmdPushDescriptorSetKHR = true;
    pipe_calls = sampler_calls = image_calls = dispatches = blits = copies = waits = flushes = 0;
    destroyed_pipes = destroyed_layouts = destroyed_sets = 0;
    pipe_fail = sampler_fail = image_fail = pq_pipe_fail = false;
    fx_calls = fx_after_dispatches = 0; fx_available = true;
}
// (the matrix's three states, which the scaler is called in: as played; frame generation on, its made frames' pass (on
// when RX_VK_FRAMEGEN allows it: the fixture's second run); headless (a shot's or a test's pass))
void in_state(int state) {
    opts.framegen = state == 1 ? 2 : 0;
    dev.offscreen = state == 2;
    const char* allow = std::getenv("RX_VK_FRAMEGEN");
    CHECK(framegen_on() == (state == 1 && allow && std::atoi(allow) != 0));
}
VkImage draw(const int* crop = nullptr, uint32_t dw = 2560, uint32_t dh = 1440, bool pq = false) {
    return framegen_scale(1, 12, 11, 2560, 1440, crop, dw, dh, pq);
}
// (the window larger than the picture: where the Window scaling filter does something)
VkImage up(bool pq = false) { return draw(nullptr, 3840, 2160, pq); }
int main() {
    // (a filter the menu changes meanwhile (UPSCALE_FLIP: 0 at each reading, k once after the k-th), read for the first
    // dispatch, the one RX_VK_UPSCALE_LOG logs, the SDR picture's or Native HDR's (UPSCALE_PQ): the mode the pass ran
    // and the filter its line names are one reading's, whatever the readings and their number)
    const bool pq_first = std::getenv("UPSCALE_PQ") != nullptr;
    if (const char* flip = std::getenv("UPSCALE_FLIP")) {
        reset(); opts.upscale = 1; opts.upscale.change = std::atoi(flip);
        CHECK(draw(nullptr, 3840, 2160, pq_first) && (dispatched_mode == 1 || dispatched_mode == 2));
        char want[48];
        std::snprintf(want, sizeof want, "mode %d (the filter %d), ", dispatched_mode, dispatched_mode);
        if (!std::strstr(log_text, want)) std::fprintf(stderr, "dispatched mode %d, logged: %s\n", dispatched_mode, log_text);
        CHECK(logs == 1 && std::strstr(log_text, want));
        std::puts("PASS: the pass's mode and its log line take one reading of a filter the menu changes meanwhile");
        return 0;
    }
    // (RX_VK_UPSCALE_LOG's line, the first dispatch's only, for a process's first call of each kind (UPSCALE_FIRST:
    // "filter side sw sh dw dh crop_y", the crop sw x (sh - 2 crop_y) at 0,crop_y, or none for 0): a pass where the window
    // takes one, the mode a pass runs, and the line naming that very mode and the filter chosen)
    if (const char* first = std::getenv("UPSCALE_FIRST")) {
        int f = 0, side = 0, cy = 0;
        uint32_t sw = 0, sh = 0, dw = 0, dh = 0;
        CHECK(std::sscanf(first, "%d %d %u %u %u %u %d", &f, &side, &sw, &sh, &dw, &dh, &cy) == 7);
        reset(); opts.upscale = f;
        if (side) wide_now = WideSides{0.125f, side};
        const int crop[] = {0, cy, int(sw), int(sh) - 2 * cy};
        framegen_scale(1, 12, 11, sw, sh, cy ? crop : nullptr, dw, dh, pq_first);
        const uint32_t cw = sw, ch = sh - 2 * uint32_t(cy);
        const bool shrink = cw > dw || ch > dh, one = cw == dw && ch == dh;
        CHECK(dispatches == (f || side || shrink ? 1 : 0) + (side == 1 ? 1 : 0));   // (blurred sides: the 1/8 picture first)
        if (dispatches) CHECK(dispatched_mode == (one && !side ? 3 : f));
        if (std::getenv("RX_VK_UPSCALE_LOG")) {
            char want[64];
            std::snprintf(want, sizeof want, "upscale dispatched: mode %d (the filter %d), source %ux%u", dispatched_mode, f, sw, sh);
            if (dispatches && !std::strstr(log_text, want)) std::fprintf(stderr, "%s: want \"%s\", logged: %s\n", first, want, log_text);
            CHECK(dispatches ? logs == 1 && std::strstr(log_text, want) : logs == 0);
        }
        std::printf("PASS: the first call (%s) dispatches as the window needs and logs the mode it ran\n", first);
        return 0;
    }
    // (and Lanczos at the window's own size, the SDR picture's or Native HDR's (UPSCALE_PQ): mode 3, and so logged)
    reset(); opts.upscale = 2;
    CHECK(draw(nullptr, 2560, 1440, pq_first) && dispatched_mode == 3);
    if (std::getenv("RX_VK_UPSCALE_LOG"))
        CHECK(logs == 1 && std::strstr(log_text, "upscale dispatched: mode 3 (the filter 2), source 2560x1440") &&
              std::strstr(log_text, "destination 2560x1440"));
    reset(); CHECK(!draw()); CHECK(pipe_calls == 0 && image_calls == 0 && dispatches == 0);
    opts.upscale = 1;
    CHECK(!framegen_scale(1, 0, 11, 2560, 1440, nullptr, 100, 100, false));
    CHECK(!framegen_scale(1, 12, 11, 0, 1440, nullptr, 100, 100, false));
    CHECK(!draw(nullptr, 0));
    const int bad[][4] = {{-1,0,10,10}, {2560,0,10,10}, {0,1440,10,10}};
    for (const auto& crop : bad) CHECK(!draw(crop));
    CHECK(pipe_calls == 0 && image_calls == 0);
    for (int mode : {1, 2}) {
        reset(); opts.upscale = mode; now_settings.sharpness = 37;   // (the row is the 3D scene's: vk_sharpen.cpp)
        CHECK(!framegen_on() && !fg.init && !fg.thread_started);
        CHECK(up()); // original FG-off implementation returns null here
        CHECK(pipe_calls == 1 && sampler_calls == 1 && dispatches == 1 && image_calls == 1);
        CHECK(dispatched_mode == mode);
        CHECK(dispatched_w == 3840 && dispatched_h == 2160 && sampled_view == 12);
        CHECK(made_usage == (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));   // (sampled: the HDR pass reads it)
        CHECK(up()); CHECK(pipe_calls == 1 && sampler_calls == 1 && image_calls == 1);
        CHECK(!fg.init && !fg.thread_started && !framegen_on());
        // (the window at the picture's own size: the pass as before, but reading the picture's own pixel (mode 3), which
        // the filter comes to there (tests/test_fg_scale_sharpen.py); so too where the crop's size is the window's, and
        // for Native HDR)
        // (and mode 3 reads at the crop's own corner: the crop pushed as for the filter)
        const auto crop_is = [](int x, int y, int w, int h) {
            return dispatched_crop[0] == x && dispatched_crop[1] == y && dispatched_crop[2] == w && dispatched_crop[3] == h;
        };
        CHECK(draw() && dispatches == 3 && dispatched_mode == 3 && dispatched_w == 2560 && dispatched_h == 1440);
        CHECK(crop_is(0, 0, 2560, 1440));
        const int quarter[] = {640, 360, 1280, 720};
        CHECK(draw(quarter, 1280, 720) && dispatches == 4 && dispatched_mode == 3 && crop_is(640, 360, 1280, 720));
        CHECK(draw(nullptr, 2560, 1440, true) && dispatches == 5 && dispatched_mode == 3 && dispatched_pipe == 5);
        CHECK(crop_is(0, 0, 2560, 1440));
        // (one side the window's, the other not: the filter)
        CHECK(draw(nullptr, 2560, 1600) && dispatches == 6 && dispatched_mode == mode);
        CHECK(draw(nullptr, 2600, 1440) && dispatches == 7 && dispatched_mode == mode);
        // (one pixel off either way, as a fitted window's rounding can leave it: the filter, every picture pixel resampled)
        CHECK(draw(nullptr, 2559, 1439) && dispatches == 8 && dispatched_mode == mode);
        CHECK(draw(nullptr, 2561, 1441) && dispatches == 9 && dispatched_mode == mode);
        // (the checked crop's size, not the one asked: {8, 8, 2600, 1500} of 2560 x 1440 is 2552 x 1432 of it, the
        // window's own size there; {8, 8, 2560, 1440} is too, smaller than a 2560 x 1440 window)
        const int past[] = {8, 8, 2600, 1500}, asked[] = {8, 8, 2560, 1440};
        CHECK(draw(past, 2552, 1432) && dispatches == 10 && dispatched_mode == 3 && crop_is(8, 8, 2552, 1432));
        CHECK(draw(asked, 2560, 1440) && dispatches == 11 && dispatched_mode == mode);
        opts.upscale = 0; CHECK(!up());   // (Sharpness alone needs no window pass)
        CHECK(dispatches == 11);
    }
    // (beside an ultrawide menu, black sides or blurred, the soft edge mixes the filter's own result: the filter, at the
    // window's own size too)
    reset(); opts.upscale = 2; wide_now = WideSides{0.25f, 2}; CHECK(draw());
    CHECK(dispatches == 1 && dispatched_mode == 2 && dispatched_side == 2);
    reset(); opts.upscale = 1; wide_now = WideSides{0.25f, 1}; CHECK(draw());
    CHECK(dispatches == 2 && dispatched_mode == 1 && dispatched_side == 1);
    // (ultrawide's menu sides alone run the pass, with the plain copy, and push the middle 16:9's edges)
    reset(); wide_now = WideSides{0.25f, 2}; CHECK(draw());
    CHECK(dispatches == 1 && dispatched_mode == 0);
    CHECK(dispatched_side == 2 && dispatched_x0 == 0.25f && dispatched_x1 == 0.75f);
    wide_now = WideSides{}; CHECK(!draw()); CHECK(dispatches == 1);
    // (the blurred sides: first the picture at 1/8, then the pass, which reads it)
    reset(); wide_now = WideSides{0.25f, 1}; CHECK(draw());
    CHECK(dispatches == 2 && dispatched_side == 1 && dispatched_x0 == 0.25f && dispatched_x1 == 0.75f);
    CHECK(image_calls == 2);
    reset(); opts.upscale = 1; opts.framegen = std::atoi(std::getenv("RX_VK_FRAMEGEN")) == 0 ? 2 : 0;
    CHECK(!framegen_on()); CHECK(up()); CHECK(!fg.init && !fg.thread_started);
    reset(); opts.upscale = 1; pipe_fail = true;
    CHECK(!draw() && scale.failed && !fg.failed); CHECK(pipe_calls == 1 && sampler_calls == 0 && dispatches == 0);
    CHECK(destroyed_sets == 1 && destroyed_layouts == 1 && destroyed_pipes == 0);
    pipe_fail = false; CHECK(!draw() && pipe_calls == 1); // cached failure, no per-frame allocation loop
    reset(); opts.upscale = 2; sampler_fail = true;
    CHECK(!draw() && dispatches == 0 && image_calls == 0);
    CHECK(destroyed_sets == 1 && destroyed_layouts == 1 && destroyed_pipes == 1);
    reset(); opts.upscale = 1; dev.push_descriptor = false; CHECK(!draw()); CHECK(pipe_calls == 0);
    reset(); opts.upscale = 1; CHECK(draw());
    image_fail = true; CHECK(!draw(nullptr, 1920, 1080));
    CHECK(scale.scaled_w == 0 && scale.scaled_h == 0 && !scale.scaled.image);
    CHECK(draw()); CHECK(image_calls == 3 && dispatches == 2); // old size must allocate again after failure
    reset(); opts.upscale = 2;
    const int crop[] = {2500, 1400, 100, 100}; CHECK(draw(crop, 1920, 1080));
    CHECK(blits == 0 && copies == 0 && sampled_view == 12 && !scale.cropped.image);
    CHECK(dispatched_crop[0] == 2500 && dispatched_crop[1] == 1400 && dispatched_crop[2] == 60 && dispatched_crop[3] == 40);
    const int resized_crop[] = {0,0,1280,720}; CHECK(draw(resized_crop, 1920, 1080));
    CHECK(blits == 0 && copies == 0 && sampled_view == 12 && !fg.init && !fg.thread_started);
    CHECK(dispatched_crop[0] == 0 && dispatched_crop[1] == 0 && dispatched_crop[2] == 1280 && dispatched_crop[3] == 720);
    CHECK(logs == (std::getenv("RX_VK_UPSCALE_LOG") ? 1 : 0));
    // (Native HDR, pq: the game's PQ picture scaled by fg_scale_pq, made at its first use, into RGB10A2 images; cropped
    // scaling samples src directly through its PQ view with crop UVs, zero scale.cropped copy; the SDR picture's images
    // made again in RGBA8 after it)
    reset(); opts.upscale = 2;
    CHECK(up(true));
    CHECK(pipe_calls == 2 && dispatched_pipe == 5 && image_calls == 1 && made_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    CHECK(up(true)); CHECK(pipe_calls == 2 && image_calls == 1 && dispatched_pipe == 5 && dispatched_mode == 2);
    const int pq_crop[] = {160, 90, 2240, 1260};
    CHECK(draw(pq_crop, 2560, 1440, true));
    CHECK(copies == 0 && blits == 0 && sampled_view == 12 && made_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    CHECK(dispatched_crop[0] == 160 && dispatched_crop[1] == 90 && dispatched_crop[2] == 2240 && dispatched_crop[3] == 1260);
    const int waited = waits;
    CHECK(draw(pq_crop, 2560, 1440, false));
    CHECK(dispatched_pipe == 3 && blits == 0 && copies == 0 && made_format == VK_FORMAT_R8G8B8A8_UNORM && waits > waited);
    CHECK(draw(pq_crop, 2560, 1440, true) && dispatched_pipe == 5 && copies == 0 && pipe_calls == 2);
    // (ultrawide's blurred sides: fg_scale_pq writes the 1/8 picture too, so it is RGB10A2 as well)
    reset(); wide_now = WideSides{0.25f, 1}; CHECK(draw(nullptr, 2560, 1440, true));
    CHECK(dispatches == 2 && dispatched_pipe == 5 && image_calls == 2 && made_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    // (and with a filter, beside the blurred sides at the window's own size: the filter, Native HDR's picture too)
    reset(); opts.upscale = 2; wide_now = WideSides{0.25f, 1}; CHECK(draw(nullptr, 2560, 1440, true));
    CHECK(dispatches == 2 && dispatched_pipe == 5 && dispatched_mode == 2 && dispatched_side == 1);
    // (fg_scale_pq not made: the game's picture unscaled, said once and not tried again; the SDR picture still scaled)
    reset(); opts.upscale = 1; CHECK(draw()); pq_pipe_fail = true;
    const int logged = logs;
    CHECK(!draw(nullptr, 2560, 1440, true) && pipe_calls == 2 && logs == logged + 1 && dispatches == 1);
    CHECK(!draw(nullptr, 2560, 1440, true) && pipe_calls == 2 && logs == logged + 1);
    CHECK(draw() && dispatched_pipe == 3 && dispatches == 2);
    // The output effects are independent of interpolation and window effects when the picture does not need shrinking.
    // Off keeps main's zero-work route at the same size.
    for (int mode = 1; mode <= 4; ++mode) {
        reset(); opts.fx = mode;
        CHECK(draw() == 98 && scale.output_view == 99);
        CHECK(fx_calls == 1 && pipe_calls == 0 && image_calls == 0 && dispatches == 0);
        CHECK(fx_sw == 2560 && fx_sh == 1440 && fx_dw == 2560 && fx_dh == 1440 && fx_source == 12);
        CHECK(draw(nullptr, 3840, 2160) == 98 && fx_dw == 3840 && fx_dh == 2160);
        CHECK(fx_calls == 2 && pipe_calls == 0 && image_calls == 0 && dispatches == 0);
        CHECK(!fg.init && !fg.thread_started);
        opts.fx = 0; CHECK(!draw() && fx_calls == 2);
    }
    // Main's mandatory downscale precedes the output effects even with Window scaling filter Off and Sharpness 0.
    // Either source dimension can require it; with none on it still retains that filtered downscale.
    const uint32_t smaller[][2] = {{1920, 1080}, {1280, 1440}, {2560, 720}};
    for (const auto& size : smaller) for (int mode = 0; mode <= 4; ++mode) {
        reset(); opts.fx = mode;
        const VkImage shrunk = draw(nullptr, size[0], size[1]);
        CHECK(shrunk == (mode ? 98 : scale.scaled.image));
        CHECK(pipe_calls == 1 && image_calls == 1 && dispatches == 1 && made_format == VK_FORMAT_R8G8B8A8_UNORM);
        CHECK(dispatched_mode == 0 && dispatched_w == size[0] && dispatched_h == size[1]);
        CHECK(sampled_view == 12 && !fg.init && !fg.thread_started);
        CHECK(fx_calls == (mode ? 1 : 0));
        if (mode) {
            CHECK(fx_source == scale.scaled.view && fx_after_dispatches == 1 && scale.output_view == 99);
            CHECK(fx_sw == size[0] && fx_sh == size[1] && fx_dw == size[0] && fx_dh == size[1]);
            fx_available = false;
            CHECK(draw(nullptr, size[0], size[1]) == scale.scaled.image && scale.output_view == scale.scaled.view);
            CHECK(dispatches == 2 && image_calls == 1 && pipe_calls == 1);
        }
    }
    // Shrink is based on the checked crop, not unused pixels in its containing image.
    reset(); CHECK(!draw(resized_crop, 1280, 720));
    CHECK(pipe_calls == 0 && image_calls == 0 && dispatches == 0 && fx_calls == 0);
    opts.fx = 1;
    CHECK(draw(resized_crop, 1280, 720) == 98 && fx_source == scale.cropped.view);
    CHECK(fx_sw == 1280 && fx_sh == 720 && blits == 1 && pipe_calls == 0 && dispatches == 0);
    reset(); opts.fx = 1;
    CHECK(draw(crop, 1920, 1080) == 98 && fx_sw == 60 && fx_sh == 40 && fx_source == scale.cropped.view);
    CHECK(blits == 1 && image_calls == 1 && pipe_calls == 0);
    reset(); opts.fx = 2; opts.upscale = 2;
    CHECK(draw(nullptr, 1920, 1080) == 98 && dispatches == 1 && dispatched_mode == 2 && fx_source == scale.scaled.view);
    CHECK(fx_sw == 1920 && fx_sh == 1080);
    // (at the window's own size too: the effect reads the pass's picture, the picture's own pixels (mode 3))
    reset(); opts.fx = 2; opts.upscale = 2;
    CHECK(draw() == 98 && dispatches == 1 && dispatched_mode == 3 && fx_source == scale.scaled.view);
    CHECK(fx_calls == 1 && fx_sw == 2560 && fx_sh == 1440 && fx_dw == 2560 && fx_dh == 1440);
    fx_available = false;
    CHECK(draw() == scale.scaled.image && scale.output_view == scale.scaled.view);
    opts.upscale = 0; CHECK(!draw());
    reset(); opts.fx = 1;
    CHECK(!draw(nullptr, 2560, 1440, true) && fx_calls == 0 && image_calls == 0 && pipe_calls == 0);
    // Native PQ still bypasses the SDR picture's output effects, but shrinking keeps main's 10-bit scale pass.
    const VkImage pq_shrunk = draw(nullptr, 1920, 1080, true);
    CHECK(pq_shrunk == scale.scaled.image && fx_calls == 0);
    CHECK(pipe_calls == 2 && dispatches == 1 && dispatched_pipe == 5 && made_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    opts.upscale = 2;
    CHECK(draw(nullptr, 1920, 1080, true) && fx_calls == 0 && made_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    CHECK(dispatched_mode == 2 && dispatched_pipe == 5);   // (shrinking Native HDR's picture with Lanczos: Lanczos)
    // (the whole matrix: the SDR picture and Native HDR's, no menu sides, blurred or black (the middle 16:9 of a 16:9-wide
    // window's fourth, of 21:9's 0.119 and of a sliver's), Catmull-Rom and Lanczos, and
    // the picture's size: the pass reads the picture's own pixel (mode 3) exactly where the checked crop has the
    // window's size and no sides are drawn, the filter everywhere else, and mode 3 at the checked crop's own corner)
    {
        struct G { uint32_t sw, sh; const int* crop; uint32_t dw, dh; bool one; int at[4]; };
        static const int c80[] = {0, 80, 2560, 1440}, odd[] = {7, 3, 1281, 719}, past_edge[] = {8, 8, 2600, 1500};
        const G gs[] = {
            {2560, 1440, nullptr, 2560, 1440, true, {0, 0, 2560, 1440}}, {2560, 1600, c80, 2560, 1440, true, {0, 80, 2560, 1440}},
            {2560, 1440, odd, 1281, 719, true, {7, 3, 1281, 719}}, {2560, 1440, past_edge, 2552, 1432, true, {8, 8, 2552, 1432}},
            {1280, 720, nullptr, 1280, 720, true, {0, 0, 1280, 720}}, {3840, 2160, nullptr, 3840, 2160, true, {0, 0, 3840, 2160}},
            {5120, 2880, nullptr, 5120, 2880, true, {0, 0, 5120, 2880}}, {7680, 2160, nullptr, 7680, 2160, true, {0, 0, 7680, 2160}},
            {648, 360, nullptr, 648, 360, true, {0, 0, 648, 360}}, {8192, 1536, nullptr, 8192, 1536, true, {0, 0, 8192, 1536}}, {9400, 1763, nullptr, 9400, 1763, true, {0, 0, 9400, 1763}},
            {2560, 1440, nullptr, 2304, 1600, false, {}},   // (as many pixels, another shape: the filter)
            {2560, 1440, nullptr, 2559, 1439, false, {}}, {2560, 1440, nullptr, 2561, 1441, false, {}},
            {2560, 1440, nullptr, 2560, 1600, false, {}}, {2560, 1440, nullptr, 2600, 1440, false, {}},
            {2560, 1440, nullptr, 3840, 2160, false, {}}, {2560, 1440, nullptr, 1920, 1080, false, {}},
            {2560, 1600, c80, 2560, 1600, false, {}}, {2560, 1440, past_edge, 2560, 1440, false, {}}};
        for (int state : {0, 1, 2})
        for (bool pq : {false, true})
            for (int side : {0, 1, 2})
            for (float x0 : {0.25f, 0.119f, 0.004f})
                for (int filter : {0, 1, 2})
                    for (const G& g : gs) {
                        if (!side && x0 != 0.25f) continue;
                        reset(); opts.upscale = filter; wide_now = WideSides{side ? x0 : 0.0f, side};
                        in_state(state);
                        if (filter == 0) {   // (Off: beside sides a pass, the plain filter's, mode 0, never mode 3; else none at 1:1)
                            framegen_scale(1, 12, 11, g.sw, g.sh, g.crop, g.dw, g.dh, pq);
                            CHECK(dispatches ? dispatched_mode == 0 && dispatched_side == side : !side);
                            if (!side && g.one) CHECK(dispatches == 0);
                            dev.offscreen = false;
                            continue;
                        }
                        CHECK(framegen_scale(1, 12, 11, g.sw, g.sh, g.crop, g.dw, g.dh, pq) && dispatches >= 1);
                        const bool one = g.one && !side;
                        if (dispatched_mode != (one ? 3 : filter) || dispatched_side != side || dispatched_pipe != (pq ? 5u : 3u))
                            std::fprintf(stderr, "pq %d side %d filter %d: %ux%u crop %d to %ux%u: mode %d side %d pipe %d\n", pq,
                                         side, filter, g.sw, g.sh, g.crop ? g.crop[0] : -1, g.dw, g.dh, dispatched_mode,
                                         dispatched_side, (int)dispatched_pipe);
                        CHECK(dispatched_mode == (one ? 3 : filter) && dispatched_side == side && dispatched_pipe == (pq ? 5u : 3u));
                        if (one) CHECK(crop_is_now(g.at[0], g.at[1], g.at[2], g.at[3]));
                        CHECK(dispatched_w == g.dw && dispatched_h == g.dh && dst_w == g.dw && dst_h == g.dh);   // (the whole window)
                        dev.offscreen = false;
                    }
        // (one call after another, the window resized on one axis, then on the other: each pass into an image of its window's
        // size, never the last one's reused)
        reset(); opts.upscale = 2;
        for (const auto& [w, h] : {std::pair{1280u, 720u}, std::pair{1280u, 800u}, std::pair{1440u, 800u}, std::pair{1280u, 720u}}) {
            CHECK(framegen_scale(1, 12, 11, w, h, nullptr, w, h, false) && dispatched_mode == 3);
            CHECK(dispatched_w == w && dispatched_h == h && dst_w == w && dst_h == h);
        }
        // (and every window within two pixels of the picture's size, either axis or both: mode 3 at the size alone)
        for (int state : {0, 1, 2})
        for (bool pq : {false, true})
            for (int side : {0, 1, 2})
            for (float x0 : {0.25f, 0.119f, 0.004f})
                for (int filter : {1, 2})
                    for (int dx = -2; dx <= 2; dx++)
                        for (int dy = -2; dy <= 2; dy++) {
                            if (!side && x0 != 0.25f) continue;
                            reset(); opts.upscale = filter; wide_now = WideSides{side ? x0 : 0.0f, side};
                            in_state(state);
                            CHECK(framegen_scale(1, 12, 11, 5120, 1440, nullptr, 5120 + dx, 1440 + dy, pq) && dispatches >= 1);
                            CHECK(dispatched_mode == (dx == 0 && dy == 0 && !side ? 3 : filter));
                            CHECK(dispatched_w == 5120u + dx && dispatched_h == 1440u + dy && dst_w == dispatched_w && dst_h == dispatched_h);
                            dev.offscreen = false;
                        }
    }
    std::puts("PASS: production scaler works independently, caches/retries safely, scales Native HDR's picture in 10 bits, "
              "keeps downscaling before the output effects, reads the picture's own pixel at the window's own size, and "
              "leaves interpolation uninitialized");
}
