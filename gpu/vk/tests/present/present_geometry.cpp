// present_image's geometry and route (vk_replay.cpp, cut): the host's aspect fits the picture with bars, crops, the filter's
// and the HDR pass's pictures and Native PQ (never blitted); and its geometry trace (RX_VK_PRESENT_LOG, LOG 0/1/unset): one
// line a change, by frame kind, bounded to 256.
#include "check.h"
#include "std_all.h"
#include <limits>
#include "gpu/vk/vk_present_rect.h"
#include "gpu/vk/vk_present_trace.h"
using namespace mkwvk;
using VkImage = uint64_t;
using VkImageView = uint64_t;
enum VkFormat { VK_FORMAT_UNDEFINED = 0, VK_FORMAT_A2B10G10R10_UNORM_PACK32 = 64 };
constexpr VkImage VK_NULL_HANDLE = 0;
constexpr int VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL = 1, VK_IMAGE_ASPECT_COLOR_BIT = 1;
struct VkClearColorValue { float r, g, b, a; };
struct VkImageSubresourceRange { int aspect, mip, levels, layer, layers; };
struct {
    struct { uint32_t width = 1720, height = 720; } swap_extent;
    bool hdr = false;
    VkFormat swap_format = VK_FORMAT_UNDEFINED;
    std::vector<VkImageView> swap_views{17};
} dev;
std::atomic<bool> present_native_pq{false};
struct LsSettings { int hdr_contrast = 100; } now_settings;
const LsSettings& settings_now() { return now_settings; }
struct Host { float (*aspect_ratio)(); };
float ratio = 43.0f / 18.0f;
int aspect_calls = 0;
float aspect_callback() { return ++aspect_calls, ratio; }
Host the_host{aspect_callback}, *host = &the_host;
struct { int upscale = 0, framegen = 0; } opts;
int framegen_running() { return opts.framegen; }
std::atomic<uint32_t> present_kind{0};
bool filtered = false, hdr_ready = false;   // (framegen_scale's and framegen_hdr's answers)
int clears, blits, scales, barriers, hdr_calls, hdr_barriers, tells;
VkImageView hdr_view;
const int *hdr_crop, *drawn_crop;
bool hdr_pq;
int hdr_mode;
uint32_t hdr_w, hdr_h, scale_w, scale_h, told_w, told_h;
PresentRect drawn, told;
VkImage drawn_source;
std::vector<std::string> messages;
void logf(const char* format, ...) {
    char b[1024];
    va_list a;
    va_start(a, format), std::vsnprintf(b, sizeof b, format, a), va_end(a);
    messages.emplace_back(b);
}
void vkCmdClearColorImage(int, VkImage, int, const VkClearColorValue* c, int count, const VkImageSubresourceRange* range) {
    CHECK((c->r == 0 && c->g == 0 && c->b == 0 && count == 1 && range->levels == 1 && range->layers == 1));
    ++clears;
}
void image_barrier(int, VkImage, int, int) { ++barriers; }
void full_barrier(int) { ++hdr_barriers; }
void dlssg_backbuffer(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t iw, uint32_t ih) { ++tells, told = {x, y, w, h}, told_w = iw, told_h = ih; }
bool dlssg_active() { return false; }   // (Streamline's DLSS-G off: no HUD-less copy)
bool dlssg_hudless_wanted() { return false; }
template <class... A> bool framegen_hudless_for_dlssg(A...) { return false; }
template <class... A> void dlssg_hudless(A...) {}
VkImageView framegen_scaled_view() { return 117; }
VkImage framegen_hdr(int, VkImageView view, uint32_t, uint32_t, const int* crop, uint32_t w, uint32_t h, bool pq, int mode = 0) {
    ++hdr_calls, hdr_view = view, hdr_crop = crop, hdr_pq = pq, hdr_mode = mode, hdr_w = w, hdr_h = h;
    return hdr_ready ? 101 : VK_NULL_HANDLE;
}
VkImage framegen_scale(int, VkImageView, VkImage, uint32_t, uint32_t, const int*, uint32_t w, uint32_t h, bool pq) {
    CHECK(pq == present_native_pq.load());   // (Native: scaled in 10 bits)
    ++scales, scale_w = w, scale_h = h;
    return filtered ? 99 : VK_NULL_HANDLE;
}
void blit_crop_to_rect(int, VkImage src, uint32_t, uint32_t, const int* crop, VkImage, int, PresentRect rect) {
    ++blits, drawn = rect, drawn_crop = crop, drawn_source = src;
}
void present(VkImage src = 1, uint32_t sw = 3440, uint32_t sh = 1440, const int* crop = nullptr, VkImageView view = 2,
             [[maybe_unused]] bool allow_scale = true, [[maybe_unused]] bool source_srgb = false,
             [[maybe_unused]] VkFormat framegen_format = VK_FORMAT_UNDEFINED) {
    clears = blits = scales = barriers = hdr_calls = hdr_barriers = tells = 0;
    struct { int cmd = 1; uint64_t done = 4; } f;
    VkImage dst = 3;
    [[maybe_unused]] const unsigned index = 0;
#include "cut/present_geometry.inc"
}
static bool said(const std::string& what) { return !messages.empty() && messages.back().find(what) != std::string::npos; }

#if !LOG
static void expect(VkImage src, uint32_t sw, uint32_t sh, const int* crop, uint32_t dw, uint32_t dh, float aspect, PresentRect want,
                   bool filter, bool with_host = true, bool with_callback = true) {
    CAPTURE(dw);
    CAPTURE(aspect);
    CAPTURE(filter);
    CAPTURE(dev.hdr);
    CAPTURE(hdr_ready);
    Host h{with_callback ? aspect_callback : nullptr};
    host = with_host ? &h : nullptr;
    ratio = aspect, filtered = filter, dev.swap_extent = {dw, dh};
    present(src, sw, sh, crop, 7);
    CHECK((tells == 1 && told.x == want.x && told.y == want.y && told.w == want.w && told.h == want.h && told_w == dw && told_h == dh));
    const bool hdr = dev.hdr, hdr_made = hdr && hdr_ready;
    const bool native_black = present_native_pq.load() && !hdr_made && !filter;   // (Native: never its image blitted)
    CHECK(blits == int(!native_black));
    CHECK(scales == 1);
    CHECK((scale_w == want.w && scale_h == want.h));
    const bool bars = want.x || want.y || want.w != dw || want.h != dh;
    CHECK(clears == int(bars) + int(native_black));
    CHECK(barriers == int(bars));
    CHECK(hdr_calls == int(hdr));
    CHECK(hdr_barriers == int(hdr_made));
    if (hdr) {
        CHECK((hdr_w == want.w && hdr_h == want.h && hdr_mode == 0 && hdr_pq == present_native_pq.load()));
        CHECK(hdr_view == (filter ? 117u : 7u));
        if (filter) CHECK(hdr_crop == nullptr);
    }
    if (!native_black) {
        CHECK((drawn.x == want.x && drawn.y == want.y && drawn.w == want.w && drawn.h == want.h));
        CHECK(drawn_source == (hdr_made ? 101 : filter ? 99 : src));
        CHECK(drawn_crop == (hdr_made || filter ? nullptr : crop));
    }
}

TEST_CASE("the host's aspect, crops, filters and HDR fit the picture with bars") {
    const float wide = 43.0f / 18.0f;
    const int crop[4] = {16, 8, 2560, 1440};
    hdr_ready = true;
    for (bool filter : {false, true}) {
        expect(3, 1920, 1080, nullptr, 3440, 1440, wide, {0, 0, 3440, 1440}, filter);
        expect(3, 1920, 1080, nullptr, 1920, 1009, wide, {0, 102, 1920, 804}, filter);
        expect(3, 4096, 2160, crop, 1280, 720, wide, {0, 92, 1280, 536}, filter);
        expect(4, 2560, 1440, nullptr, 1280, 720, wide, {0, 92, 1280, 536}, filter);   // (a made frame: its crop already applied)
        expect(3, 1920, 1080, nullptr, 1720, 720, wide, {0, 0, 1720, 720}, filter);
        for (float bad : {0.0f, std::numeric_limits<float>::quiet_NaN()}) expect(3, 1920, 1080, nullptr, 1600, 1000, bad, {0, 50, 1600, 900}, filter);
        expect(3, 1920, 1080, nullptr, 1600, 1000, wide, {0, 50, 1600, 900}, filter, false);
        expect(3, 1920, 1080, nullptr, 1600, 1000, wide, {0, 50, 1600, 900}, filter, true, false);
        dev.hdr = true;
        for (int step = 0; step < 5; step++) {   // HDR; its pass failing; Native PQ; graded; Native without the pass (black)
            hdr_ready = step != 1 && step != 4;
            present_native_pq = step >= 2;
            now_settings.hdr_contrast = step == 3 ? 150 : 100;
            expect(3, 4096, 2160, crop, 1280, 720, wide, {0, 92, 1280, 536}, filter);
        }
        hdr_ready = true, present_native_pq = false, dev.hdr = false;
    }
    CHECK(messages.size() == 1);   // (Native shown black: said once)
    host = &the_host, ratio = wide, dev.swap_extent = {1600, 1000};
    present(0, 1600, 1000, nullptr, 0);   // the start, no game image: one full clear
    CHECK((clears == 1 && blits == 0 && scales == 0 && barriers == 0 && tells == 0));
    hdr_ready = filtered = false, dev.swap_extent = {1720, 720}, ratio = 43.0f / 18.0f, messages.clear(), aspect_calls = 0;
}
#endif

TEST_CASE("the trace's state: one line a change, bounded") {
    CHECK(PresentGeometryTrace::kLimit == 256);
    PresentGeometryTrace t;
    PresentGeometrySample s;
    CHECK(t.note(s) == PresentTraceDecision::Emit);
    CHECK(t.note(s) == PresentTraceDecision::Quiet);
    s.kind = 1;
    CHECK(t.note(s) == PresentTraceDecision::Emit);
    for (int i = 0; i < 10000; ++i) {
        s.kind = uint32_t(i % 2);
        CHECK(t.note(s) == PresentTraceDecision::Quiet);
    }
    s.kind = 2;
    CHECK(t.note(s) == PresentTraceDecision::Emit);
    s.host_aspect(true, std::numeric_limits<double>::quiet_NaN());
    CHECK(t.note(s) == PresentTraceDecision::Emit);
    s.host_aspect(true, std::numeric_limits<double>::infinity());
    CHECK(t.note(s) == PresentTraceDecision::Quiet);
    s.host_aspect(true, -1);
    CHECK(t.note(s) == PresentTraceDecision::Quiet);
    s.host_aspect(false, 0);
    CHECK(t.note(s) == PresentTraceDecision::Emit);
    s.host_aspect(true, 43.0 / 18.0);
    CHECK(t.note(s) == PresentTraceDecision::Emit);
    for (int i = 0; i < 10000; ++i) {
        s.filter = i % 3, s.framegen = i % 6;
        CHECK(t.note(s) == PresentTraceDecision::Quiet);
    }
    ++s.output[0];
    CHECK(t.note(s) == PresentTraceDecision::Emit);
    PresentGeometryTrace bounded;
    for (uint32_t i = 0; i < PresentGeometryTrace::kLimit; ++i) {
        s.output[0] = i;
        CHECK(bounded.note(s) == PresentTraceDecision::Emit);
    }
    ++s.output[0];
    CHECK(bounded.note(s) == PresentTraceDecision::Limit);
    for (int i = 0; i < 10000; ++i) {
        ++s.output[0];
        CHECK(bounded.note(s) == PresentTraceDecision::Quiet);
    }
}

TEST_CASE("present_image's trace with RX_VK_PRESENT_LOG") {
    const bool on = LOG;
    present();
    CHECK((blits == 1 && drawn.w == 1720 && drawn.h == 720 && aspect_calls == 1));   // (the trace reuses the fit's aspect)
    if (on) CHECK((messages.size() == 1 && said("kind=game source=3440x1440") && said("output=1720x720 destination=0,0 1720x720") && said("route=direct")));
    for (int i = 0; i < 100; ++i) present();
    CHECK(messages.size() == size_t(on));
    dev.swap_extent = {3440, 1369};
    present();
    if (on) CHECK((messages.size() == 2 && said("output=3440x1369")));
    const int crop[] = {16, 8, 2560, 1440};
    present(1, 4096, 2160, crop);
    if (on) CHECK(said("crop=supplied:16,8 2560x1440 content=2560x1440"));
    const size_t before = messages.size();
    opts.upscale = 2;
    present(1, 4096, 2160, crop);
    CHECK(messages.size() == before);   // (a request alone changes nothing drawn)
    filtered = true;
    present(1, 4096, 2160, crop);
    if (on) CHECK(said("route=scaled view=1 filter-request=2 framegen-request="));
    dev.hdr = hdr_ready = true;
    present(1, 4096, 2160, crop);
    if (on) CHECK(said("route=hdr"));
    hdr_ready = false;
    present(1, 4096, 2160, crop);
    if (on) CHECK(said("route=scaled"));
    hdr_ready = true, present_native_pq = true;
    present(1, 4096, 2160, crop);
    CHECK(hdr_calls == 1);   // (Native: the HDR pass, at 100% too)
    if (on) CHECK(said("route=hdr"));
    now_settings.hdr_contrast = 150;
    present(1, 4096, 2160, crop);
    CHECK(hdr_calls == 1);
    now_settings.hdr_contrast = 100, dev.hdr = false, present_native_pq = false, hdr_ready = false;
    present(1, 4096, 2160, crop);
    if (on) CHECK(said("route=scaled"));
    opts.framegen = 2, present_kind = 1;
    present(1, 2560, 1440);
    if (on) CHECK((said("kind=made") && said("framegen-request=2")));
    const size_t n = messages.size();
    for (int i = 0; i < 101; ++i) present_kind = 0, present(1, 4096, 2160, crop), present_kind = 1, present(1, 2560, 1440);
    CHECK(messages.size() == n);   // (frame kinds traced apart: alternating adds nothing)
    filtered = false;
    const int calls = aspect_calls;
    present(0, 0, 0, nullptr, 0);
    CHECK(aspect_calls == calls);
    if (on) CHECK((said("kind=startup") && said("route=clear")));
    ratio = std::numeric_limits<float>::quiet_NaN(), present_kind = 0;
    present();
    if (on) CHECK(said("host-aspect=invalid:0"));
    const size_t invalid = messages.size();
    present();
    CHECK(messages.size() == invalid);
    host = nullptr;
    present();
    if (on) CHECK(said("host-aspect=unavailable:0"));
    const size_t slider = messages.size();
    for (int i = 0; i < 1000; ++i) opts.upscale = i % 3, present();
    CHECK(messages.size() == slider);
    ++dev.swap_extent.width;
    present();
    CHECK(messages.size() == slider + size_t(on));
    for (uint32_t i = 0; i < 300; ++i) dev.swap_extent.width = 1720 + i, present();
    if (on) CHECK((messages.size() == 257 && said("limit of 256 changes reached")));
    if (!on) CHECK(messages.empty());
}
