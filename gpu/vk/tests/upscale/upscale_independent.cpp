// vk_framegen.cpp's window scaler and its init, cut, around API spies: it scales independently of frame generation, caches
// and retries safely, scales Native HDR's picture in 10 bits, downscales before the output effects, and logs the filter
// its first dispatch ran. Each env case (RX_VK_FRAMEGEN, RX_VK_UPSCALE_LOG, UPSCALE_*) is its own process.
#include "self_run.h"
#include "src_rules.h"
#include "std_all.h"
#include <initializer_list>
#include <utility>
#include "vk_present_rect.h"
using mkwvk::PresentSourceRect;
using mkwvk::present_source_rect;
#define EXPECT(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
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
bool fx_output_any(int stage, int present) {
    return opts.fx && stage == MKWVK_FX_STAGE_SDR && present != MKWVK_FX_PRESENT_NATIVE;
}
struct SpyMutex {
    bool held = false;
    void lock() { EXPECT(!held); held = true; }
    void unlock() { EXPECT(held); held = false; }
};
struct { bool push_descriptor = true, offscreen = false; int device = 1; SpyMutex present_mu; } dev;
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
bool make_pipe(Pipe& p, const uint32_t* code, size_t bytes, std::initializer_list<int> types, uint32_t push) {
    const bool pq = code == FG_SCALE_PQ_COMP_SPV;
    EXPECT((pq ? bytes == sizeof FG_SCALE_PQ_COMP_SPV : code == FG_SCALE_COMP_SPV && bytes == sizeof FG_SCALE_COMP_SPV));
    EXPECT(types.size() == 3 && push == 32);
    EXPECT(*types.begin() == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && *(types.begin() + 1) == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
    const bool fail = pq ? pq_pipe_fail : pipe_fail;
    ++pipe_calls; p.set = 1; p.layout = 2; p.pipe = fail ? 0 : pq ? 5 : 3; return !fail;
}
int vkCreateSampler(int, const VkSamplerCreateInfo* s, void*, VkSampler* out) {
    EXPECT(s->magFilter == VK_FILTER_LINEAR && s->minFilter == VK_FILTER_LINEAR);
    ++sampler_calls; *out = sampler_fail ? 0 : 4; return sampler_fail ? -1 : VK_SUCCESS;
}
void vkDestroyPipeline(int, uint64_t, void*) { ++destroyed_pipes; }
void vkDestroyPipelineLayout(int, uint64_t, void*) { ++destroyed_layouts; }
void vkDestroyDescriptorSetLayout(int, uint64_t, void*) { ++destroyed_sets; }
void queue_flush_locked() { EXPECT(dev.present_mu.held); ++flushes; }
void vkDeviceWaitIdle(int) {
    EXPECT(dev.present_mu.held); // the real scaler must take the submit lock before waiting
    EXPECT(flushes > waits); // upstream batching must be drained before waiting for idle
    ++waits;
}
void device_wait_idle_locked() { queue_flush_locked(); vkDeviceWaitIdle(dev.device); }
void drop_img(Img& i) { i = {}; }
bool make_img(Img& i, uint32_t w, uint32_t h, int format, int usage) {
    EXPECT(w && h && (format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_A2B10G10R10_UNORM_PACK32));
    ++image_calls; made_w = w; made_h = h; made_usage = usage; made_format = format;
    if (image_fail) { image_fail = false; i.image = ++next_handle; return false; } // image made, view failed
    i.image = ++next_handle; i.view = ++next_handle; view_size[i.view] = {w, h}; return true;
}
void to_general(int, VkImage image) { EXPECT(image); }
void full_barrier(int) {}
void vkCmdBlitImage(int, VkImage src, int, VkImage dst, int, int count, const VkImageBlit* b, int filter) {
    EXPECT(src == 11 && dst && count == 1 && filter == VK_FILTER_NEAREST);
    ++blits; last_blit = *b;
}
void vkCmdCopyImage(int, VkImage src, int, VkImage dst, int, int count, const VkImageCopy* c) {
    EXPECT(src == 11 && dst && count == 1);
    ++copies; last_copy = *c;
}
void pass(int, const Pipe& p, std::initializer_list<std::pair<VkImageView, VkSampler>> b,
          uint32_t w, uint32_t h, const void* data, uint32_t bytes) {
    EXPECT((p.pipe == 3 || p.pipe == 5) && b.size() == 3 && b.begin()->first && b.begin()->second == 4 && bytes == 32);
    EXPECT((b.begin() + 2)->first && (b.begin() + 2)->second == 4);
    EXPECT((b.begin() + 1)->first && !(b.begin() + 1)->second);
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
template <class T> T log_arg(T v) { return v; }
int log_arg(const Upscale& u) { return int(u); }
template <class... A> void logf(const char* format, A... a) {
    EXPECT(dispatches > 0); ++logs;
    if constexpr (sizeof...(a) == 0) std::snprintf(log_text, sizeof log_text, "%s", format);
    else std::snprintf(log_text, sizeof log_text, format, log_arg(a)...);
}
int fx_calls = 0, fx_after_dispatches = 0;
uint32_t fx_sw = 0, fx_sh = 0, fx_dw = 0, fx_dh = 0;
bool fx_available = true;
VkImageView fx_source = 0;
VkImage output_stage(int, VkImageView src, uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh, bool pq);
#include "cut/upind_drop_pipe.inc"
#include "cut/upind_scale_state.inc"
scale;
#include "cut/upind_wide_sides.inc"
;
std::atomic<WideSides> wide_now;
#include "cut/upind_scale.inc"
VkImage output_stage(int, VkImageView src, uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh, bool pq) {
    EXPECT(!pq);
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
void in_state(int state) {
    opts.framegen = state == 1 ? 2 : 0;
    dev.offscreen = state == 2;
    const char* allow = std::getenv("RX_VK_FRAMEGEN");
    EXPECT(framegen_on() == (state == 1 && allow && std::atoi(allow) != 0));
}
VkImage draw(const int* crop = nullptr, uint32_t dw = 2560, uint32_t dh = 1440, bool pq = false) {
    return framegen_scale(1, 12, 11, 2560, 1440, crop, dw, dh, pq);
}
VkImage up(bool pq = false) { return draw(nullptr, 3840, 2160, pq); }
static int run_case(const std::string&) {
    const bool pq_first = std::getenv("UPSCALE_PQ") != nullptr;
    if (const char* flip = std::getenv("UPSCALE_FLIP")) {
        reset(); opts.upscale = 1; opts.upscale.change = std::atoi(flip);
        EXPECT(draw(nullptr, 3840, 2160, pq_first) && (dispatched_mode == 1 || dispatched_mode == 2));
        char want[48];
        std::snprintf(want, sizeof want, "mode %d (the filter %d), ", dispatched_mode, dispatched_mode);
        if (!std::strstr(log_text, want)) std::fprintf(stderr, "dispatched mode %d, logged: %s\n", dispatched_mode, log_text);
        EXPECT(logs == 1 && std::strstr(log_text, want));
        std::puts("PASS: the pass's mode and its log line take one reading of a filter the menu changes meanwhile");
        return 0;
    }
    if (const char* first = std::getenv("UPSCALE_FIRST")) {
        int f = 0, side = 0, cy = 0;
        uint32_t sw = 0, sh = 0, dw = 0, dh = 0;
        EXPECT(std::sscanf(first, "%d %d %u %u %u %u %d", &f, &side, &sw, &sh, &dw, &dh, &cy) == 7);
        reset(); opts.upscale = f;
        if (side) wide_now = WideSides{0.125f, side};
        const int crop[] = {0, cy, int(sw), int(sh) - 2 * cy};
        framegen_scale(1, 12, 11, sw, sh, cy ? crop : nullptr, dw, dh, pq_first);
        const uint32_t cw = sw, ch = sh - 2 * uint32_t(cy);
        const bool shrink = cw > dw || ch > dh, one = cw == dw && ch == dh;
        EXPECT(dispatches == (f || side || shrink ? 1 : 0) + (side == 1 ? 1 : 0));   // (blurred sides: the 1/8 picture first)
        if (dispatches) EXPECT(dispatched_mode == (one && !side ? 3 : f));
        if (std::getenv("RX_VK_UPSCALE_LOG")) {
            char want[64];
            std::snprintf(want, sizeof want, "upscale dispatched: mode %d (the filter %d), source %ux%u", dispatched_mode, f, sw, sh);
            if (dispatches && !std::strstr(log_text, want)) std::fprintf(stderr, "%s: want \"%s\", logged: %s\n", first, want, log_text);
            EXPECT(dispatches ? logs == 1 && std::strstr(log_text, want) : logs == 0);
        }
        std::printf("PASS: the first call (%s) dispatches as the window needs and logs the mode it ran\n", first);
        return 0;
    }
    reset(); opts.upscale = 2;
    EXPECT(draw(nullptr, 2560, 1440, pq_first) && dispatched_mode == 3);
    if (std::getenv("RX_VK_UPSCALE_LOG"))
        EXPECT(logs == 1 && std::strstr(log_text, "upscale dispatched: mode 3 (the filter 2), source 2560x1440") &&
              std::strstr(log_text, "destination 2560x1440"));
    reset(); EXPECT(!draw()); EXPECT(pipe_calls == 0 && image_calls == 0 && dispatches == 0);
    opts.upscale = 1;
    EXPECT(!framegen_scale(1, 0, 11, 2560, 1440, nullptr, 100, 100, false));
    EXPECT(!framegen_scale(1, 12, 11, 0, 1440, nullptr, 100, 100, false));
    EXPECT(!draw(nullptr, 0));
    const int bad[][4] = {{-1,0,10,10}, {2560,0,10,10}, {0,1440,10,10}};
    for (const auto& crop : bad) EXPECT(!draw(crop));
    EXPECT(pipe_calls == 0 && image_calls == 0);
    for (int mode : {1, 2}) {
        reset(); opts.upscale = mode; now_settings.sharpness = 37;   // (the row is the 3D scene's: vk_sharpen.cpp)
        EXPECT(!framegen_on() && !fg.init && !fg.thread_started);
        EXPECT(up()); // original FG-off implementation returns null here
        EXPECT(pipe_calls == 1 && sampler_calls == 1 && dispatches == 1 && image_calls == 1);
        EXPECT(dispatched_mode == mode);
        EXPECT(dispatched_w == 3840 && dispatched_h == 2160 && sampled_view == 12);
        EXPECT(made_usage == (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));   // (sampled: the HDR pass reads it)
        EXPECT(up()); EXPECT(pipe_calls == 1 && sampler_calls == 1 && image_calls == 1);
        EXPECT(!fg.init && !fg.thread_started && !framegen_on());
        const auto crop_is = [](int x, int y, int w, int h) {
            return dispatched_crop[0] == x && dispatched_crop[1] == y && dispatched_crop[2] == w && dispatched_crop[3] == h;
        };
        EXPECT(draw() && dispatches == 3 && dispatched_mode == 3 && dispatched_w == 2560 && dispatched_h == 1440);
        EXPECT(crop_is(0, 0, 2560, 1440));
        const int quarter[] = {640, 360, 1280, 720};
        EXPECT(draw(quarter, 1280, 720) && dispatches == 4 && dispatched_mode == 3 && crop_is(640, 360, 1280, 720));
        EXPECT(draw(nullptr, 2560, 1440, true) && dispatches == 5 && dispatched_mode == 3 && dispatched_pipe == 5);
        EXPECT(crop_is(0, 0, 2560, 1440));
        EXPECT(draw(nullptr, 2560, 1600) && dispatches == 6 && dispatched_mode == mode);
        EXPECT(draw(nullptr, 2600, 1440) && dispatches == 7 && dispatched_mode == mode);
        EXPECT(draw(nullptr, 2559, 1439) && dispatches == 8 && dispatched_mode == mode);
        EXPECT(draw(nullptr, 2561, 1441) && dispatches == 9 && dispatched_mode == mode);
        const int past[] = {8, 8, 2600, 1500}, asked[] = {8, 8, 2560, 1440};
        EXPECT(draw(past, 2552, 1432) && dispatches == 10 && dispatched_mode == 3 && crop_is(8, 8, 2552, 1432));
        EXPECT(draw(asked, 2560, 1440) && dispatches == 11 && dispatched_mode == mode);
        opts.upscale = 0; EXPECT(!up());   // (Sharpness alone needs no window pass)
        EXPECT(dispatches == 11);
    }
    reset(); opts.upscale = 2; wide_now = WideSides{0.25f, 2}; EXPECT(draw());
    EXPECT(dispatches == 1 && dispatched_mode == 2 && dispatched_side == 2);
    reset(); opts.upscale = 1; wide_now = WideSides{0.25f, 1}; EXPECT(draw());
    EXPECT(dispatches == 2 && dispatched_mode == 1 && dispatched_side == 1);
    reset(); wide_now = WideSides{0.25f, 2}; EXPECT(draw());
    EXPECT(dispatches == 1 && dispatched_mode == 0);
    EXPECT(dispatched_side == 2 && dispatched_x0 == 0.25f && dispatched_x1 == 0.75f);
    wide_now = WideSides{}; EXPECT(!draw()); EXPECT(dispatches == 1);
    reset(); wide_now = WideSides{0.25f, 1}; EXPECT(draw());
    EXPECT(dispatches == 2 && dispatched_side == 1 && dispatched_x0 == 0.25f && dispatched_x1 == 0.75f);
    EXPECT(image_calls == 2);
    reset(); opts.upscale = 1; opts.framegen = std::atoi(std::getenv("RX_VK_FRAMEGEN")) == 0 ? 2 : 0;
    EXPECT(!framegen_on()); EXPECT(up()); EXPECT(!fg.init && !fg.thread_started);
    reset(); opts.upscale = 1; pipe_fail = true;
    EXPECT(!draw() && scale.failed && !fg.failed); EXPECT(pipe_calls == 1 && sampler_calls == 0 && dispatches == 0);
    EXPECT(destroyed_sets == 1 && destroyed_layouts == 1 && destroyed_pipes == 0);
    pipe_fail = false; EXPECT(!draw() && pipe_calls == 1); // cached failure, no per-frame allocation loop
    reset(); opts.upscale = 2; sampler_fail = true;
    EXPECT(!draw() && dispatches == 0 && image_calls == 0);
    EXPECT(destroyed_sets == 1 && destroyed_layouts == 1 && destroyed_pipes == 1);
    reset(); opts.upscale = 1; dev.push_descriptor = false; EXPECT(!draw()); EXPECT(pipe_calls == 0);
    reset(); opts.upscale = 1; EXPECT(draw());
    image_fail = true; EXPECT(!draw(nullptr, 1920, 1080));
    EXPECT(scale.scaled_w == 0 && scale.scaled_h == 0 && !scale.scaled.image);
    EXPECT(draw()); EXPECT(image_calls == 3 && dispatches == 2); // old size must allocate again after failure
    reset(); opts.upscale = 2;
    const int crop[] = {2500, 1400, 100, 100}; EXPECT(draw(crop, 1920, 1080));
    EXPECT(blits == 0 && copies == 0 && sampled_view == 12 && !scale.cropped.image);
    EXPECT(dispatched_crop[0] == 2500 && dispatched_crop[1] == 1400 && dispatched_crop[2] == 60 && dispatched_crop[3] == 40);
    const int resized_crop[] = {0,0,1280,720}; EXPECT(draw(resized_crop, 1920, 1080));
    EXPECT(blits == 0 && copies == 0 && sampled_view == 12 && !fg.init && !fg.thread_started);
    EXPECT(dispatched_crop[0] == 0 && dispatched_crop[1] == 0 && dispatched_crop[2] == 1280 && dispatched_crop[3] == 720);
    EXPECT(logs == (std::getenv("RX_VK_UPSCALE_LOG") ? 1 : 0));
    reset(); opts.upscale = 2;
    EXPECT(up(true));
    EXPECT(pipe_calls == 2 && dispatched_pipe == 5 && image_calls == 1 && made_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    EXPECT(up(true)); EXPECT(pipe_calls == 2 && image_calls == 1 && dispatched_pipe == 5 && dispatched_mode == 2);
    const int pq_crop[] = {160, 90, 2240, 1260};
    EXPECT(draw(pq_crop, 2560, 1440, true));
    EXPECT(copies == 0 && blits == 0 && sampled_view == 12 && made_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    EXPECT(dispatched_crop[0] == 160 && dispatched_crop[1] == 90 && dispatched_crop[2] == 2240 && dispatched_crop[3] == 1260);
    const int waited = waits;
    EXPECT(draw(pq_crop, 2560, 1440, false));
    EXPECT(dispatched_pipe == 3 && blits == 0 && copies == 0 && made_format == VK_FORMAT_R8G8B8A8_UNORM && waits > waited);
    EXPECT(draw(pq_crop, 2560, 1440, true) && dispatched_pipe == 5 && copies == 0 && pipe_calls == 2);
    reset(); wide_now = WideSides{0.25f, 1}; EXPECT(draw(nullptr, 2560, 1440, true));
    EXPECT(dispatches == 2 && dispatched_pipe == 5 && image_calls == 2 && made_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    reset(); opts.upscale = 2; wide_now = WideSides{0.25f, 1}; EXPECT(draw(nullptr, 2560, 1440, true));
    EXPECT(dispatches == 2 && dispatched_pipe == 5 && dispatched_mode == 2 && dispatched_side == 1);
    reset(); opts.upscale = 1; EXPECT(draw()); pq_pipe_fail = true;
    const int logged = logs;
    EXPECT(!draw(nullptr, 2560, 1440, true) && pipe_calls == 2 && logs == logged + 1 && dispatches == 1);
    EXPECT(!draw(nullptr, 2560, 1440, true) && pipe_calls == 2 && logs == logged + 1);
    EXPECT(draw() && dispatched_pipe == 3 && dispatches == 2);
    for (int mode = 1; mode <= 4; ++mode) {
        reset(); opts.fx = mode;
        EXPECT(draw() == 98 && scale.output_view == 99);
        EXPECT(fx_calls == 1 && pipe_calls == 0 && image_calls == 0 && dispatches == 0);
        EXPECT(fx_sw == 2560 && fx_sh == 1440 && fx_dw == 2560 && fx_dh == 1440 && fx_source == 12);
        EXPECT(draw(nullptr, 3840, 2160) == 98 && fx_dw == 3840 && fx_dh == 2160);
        EXPECT(fx_calls == 2 && pipe_calls == 0 && image_calls == 0 && dispatches == 0);
        EXPECT(!fg.init && !fg.thread_started);
        opts.fx = 0; EXPECT(!draw() && fx_calls == 2);
    }
    const uint32_t smaller[][2] = {{1920, 1080}, {1280, 1440}, {2560, 720}};
    for (const auto& size : smaller) for (int mode = 0; mode <= 4; ++mode) {
        reset(); opts.fx = mode;
        const VkImage shrunk = draw(nullptr, size[0], size[1]);
        EXPECT(shrunk == (mode ? 98 : scale.scaled.image));
        EXPECT(pipe_calls == 1 && image_calls == 1 && dispatches == 1 && made_format == VK_FORMAT_R8G8B8A8_UNORM);
        EXPECT(dispatched_mode == 0 && dispatched_w == size[0] && dispatched_h == size[1]);
        EXPECT(sampled_view == 12 && !fg.init && !fg.thread_started);
        EXPECT(fx_calls == (mode ? 1 : 0));
        if (mode) {
            EXPECT(fx_source == scale.scaled.view && fx_after_dispatches == 1 && scale.output_view == 99);
            EXPECT(fx_sw == size[0] && fx_sh == size[1] && fx_dw == size[0] && fx_dh == size[1]);
            fx_available = false;
            EXPECT(draw(nullptr, size[0], size[1]) == scale.scaled.image && scale.output_view == scale.scaled.view);
            EXPECT(dispatches == 2 && image_calls == 1 && pipe_calls == 1);
        }
    }
    reset(); EXPECT(!draw(resized_crop, 1280, 720));
    EXPECT(pipe_calls == 0 && image_calls == 0 && dispatches == 0 && fx_calls == 0);
    opts.fx = 1;
    EXPECT(draw(resized_crop, 1280, 720) == 98 && fx_source == scale.cropped.view);
    EXPECT(fx_sw == 1280 && fx_sh == 720 && blits == 1 && pipe_calls == 0 && dispatches == 0);
    reset(); opts.fx = 1;
    EXPECT(draw(crop, 1920, 1080) == 98 && fx_sw == 60 && fx_sh == 40 && fx_source == scale.cropped.view);
    EXPECT(blits == 1 && image_calls == 1 && pipe_calls == 0);
    reset(); opts.fx = 2; opts.upscale = 2;
    EXPECT(draw(nullptr, 1920, 1080) == 98 && dispatches == 1 && dispatched_mode == 2 && fx_source == scale.scaled.view);
    EXPECT(fx_sw == 1920 && fx_sh == 1080);
    reset(); opts.fx = 2; opts.upscale = 2;
    EXPECT(draw() == 98 && dispatches == 1 && dispatched_mode == 3 && fx_source == scale.scaled.view);
    EXPECT(fx_calls == 1 && fx_sw == 2560 && fx_sh == 1440 && fx_dw == 2560 && fx_dh == 1440);
    fx_available = false;
    EXPECT(draw() == scale.scaled.image && scale.output_view == scale.scaled.view);
    opts.upscale = 0; EXPECT(!draw());
    reset(); opts.fx = 1;
    EXPECT(!draw(nullptr, 2560, 1440, true) && fx_calls == 0 && image_calls == 0 && pipe_calls == 0);
    const VkImage pq_shrunk = draw(nullptr, 1920, 1080, true);
    EXPECT(pq_shrunk == scale.scaled.image && fx_calls == 0);
    EXPECT(pipe_calls == 2 && dispatches == 1 && dispatched_pipe == 5 && made_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    opts.upscale = 2;
    EXPECT(draw(nullptr, 1920, 1080, true) && fx_calls == 0 && made_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    EXPECT(dispatched_mode == 2 && dispatched_pipe == 5);   // (shrinking Native HDR's picture with Lanczos: Lanczos)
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
                            EXPECT(dispatches ? dispatched_mode == 0 && dispatched_side == side : !side);
                            if (!side && g.one) EXPECT(dispatches == 0);
                            dev.offscreen = false;
                            continue;
                        }
                        EXPECT(framegen_scale(1, 12, 11, g.sw, g.sh, g.crop, g.dw, g.dh, pq) && dispatches >= 1);
                        const bool one = g.one && !side;
                        if (dispatched_mode != (one ? 3 : filter) || dispatched_side != side || dispatched_pipe != (pq ? 5u : 3u))
                            std::fprintf(stderr, "pq %d side %d filter %d: %ux%u crop %d to %ux%u: mode %d side %d pipe %d\n", pq,
                                         side, filter, g.sw, g.sh, g.crop ? g.crop[0] : -1, g.dw, g.dh, dispatched_mode,
                                         dispatched_side, (int)dispatched_pipe);
                        EXPECT(dispatched_mode == (one ? 3 : filter) && dispatched_side == side && dispatched_pipe == (pq ? 5u : 3u));
                        if (one) EXPECT(crop_is_now(g.at[0], g.at[1], g.at[2], g.at[3]));
                        EXPECT(dispatched_w == g.dw && dispatched_h == g.dh && dst_w == g.dw && dst_h == g.dh);   // (the whole window)
                        dev.offscreen = false;
                    }
        reset(); opts.upscale = 2;
        for (const auto& [w, h] : {std::pair{1280u, 720u}, std::pair{1280u, 800u}, std::pair{1440u, 800u}, std::pair{1280u, 720u}}) {
            EXPECT(framegen_scale(1, 12, 11, w, h, nullptr, w, h, false) && dispatched_mode == 3);
            EXPECT(dispatched_w == w && dispatched_h == h && dst_w == w && dst_h == h);
        }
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
                            EXPECT(framegen_scale(1, 12, 11, 5120, 1440, nullptr, 5120 + dx, 1440 + dy, pq) && dispatches >= 1);
                            EXPECT(dispatched_mode == (dx == 0 && dy == 0 && !side ? 3 : filter));
                            EXPECT(dispatched_w == 5120u + dx && dispatched_h == 1440u + dy && dst_w == dispatched_w && dst_h == dispatched_h);
                            dev.offscreen = false;
                        }
    }
    return 0;
}

TEST_CASE("the window scaler in each frame generation, log, menu-change and first-dispatch case") {
    struct Run { const char *allow, *log, *flip, *pq, *first; };
    std::vector<Run> runs = {{"0", "1", nullptr, nullptr, nullptr}, {"0", "1", nullptr, "1", nullptr}, {"1", nullptr, nullptr, nullptr, nullptr}};
    for (const char* flip : {"0", "1", "2", "3"})
        for (const char* pq : {(const char*)nullptr, "1"}) runs.push_back({"1", "1", flip, pq, nullptr});
    static std::vector<std::string> firsts;
    const char* sizes[] = {"2560 1440 2560 1440 0", "2560 1600 2560 1440 80", "3840 2160 2560 1440 0", "1280 720 2560 1440 0"};
    for (int f = 0; f < 3; f++)
        for (int side = 0; side < 3; side++)
            for (const char* size : sizes) firsts.push_back(std::to_string(f) + " " + std::to_string(side) + " " + size);
    for (const std::string& first : firsts) {
        runs.push_back({"0", "1", nullptr, nullptr, first.c_str()});
        if (first.find(sizes[0]) != std::string::npos) runs.push_back({"0", "1", nullptr, "1", first.c_str()});
    }
    for (size_t i = 0; i < runs.size(); i++) {
        const Run& r = runs[i];
        CAPTURE(i);
        ScopedEnv a("RX_VK_FRAMEGEN", r.allow), b("RX_VK_UPSCALE_LOG", r.log), c("UPSCALE_FLIP", r.flip), d("UPSCALE_PQ", r.pq),
            e("UPSCALE_FIRST", r.first);
        const SelfRun s = run_self("scale");
        CAPTURE(s.out);
        CHECK(s.status == 0);
    }
}

TEST_CASE("the direct-present view is aged after its capture, under the replay lock; one framegen_scale for every build") {
    const std::string present = repo_block("gpu/vk/vk_replay.cpp", "void do_present(");
    for (const char* mid : {"tex->last_frame = texture_frame_no();", "tex->last_value = std::max(tex->last_value, value);"})
        src_in_order(present, {"std::lock_guard lk(replay_mu)", "direct_view = texture_view(", mid,
                               "texture_frame(retired ? swept_upto : completed());"});
    CHECK(src_has(present, "present_image_with_trial(src, sw, sh, crop, direct_view, source_srgb, direct_scale, trial);"));
    std::istringstream scaler(repo_block("gpu/vk/vk_framegen.cpp", "VkImage framegen_scale("));
    for (std::string line; std::getline(scaler, line);) {
        const size_t at = line.find_first_not_of(" \t");
        CHECK((at == std::string::npos || line[at] != '#'));
    }
}
LS_SELF_MAIN(run_case)
