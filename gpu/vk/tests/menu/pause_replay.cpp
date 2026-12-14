// The game's marked draw, and the same body restored after a clean capture, against a Vulkan command spy.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "check.h"
#include "std_all.h"
#include "../../vk_present_rect.h"

namespace paint {
#include "cut/paint_types.inc"
}
namespace {
using mkwvk::PresentSourceRect;
using mkwvk::present_source_rect;
std::string commands;
constexpr uint32_t sw = 1440, sh = 1080;
constexpr uint64_t value = 45, visit = 0x10000000b;
constexpr auto format = VK_FORMAT_R8G8B8A8_UNORM;
const auto view = (VkImageView)1;
const auto cmd = (VkCommandBuffer)2;
const auto pipe = (VkPipeline)3;
const auto layout = (VkPipelineLayout)4;
const auto set = (VkDescriptorSet)5;
const auto buffer = (VkBuffer)6;
bool available, upload, capture;
int64_t presents;
std::mutex shot_ask_mu;
struct { bool on; } shot_asked;
struct ShotAsk { int64_t after; };
std::deque<ShotAsk> shot_asks;
bool timed_shot_due(int64_t) { return capture; }
#include "cut/pause_admission.inc"
paint::Vec4 back{};
VkRect2D active_scissor{};
VkRect2D render_area{};
VkViewport viewport{};
std::vector<VkRect2D> draws;
namespace ui {
#include "cut/uit_fixture.inc"
;
PauseBinding pause_binding(VkFormat target, uint64_t read, uint64_t display) {
    CHECK(display == visit);
    CHECK((target == format && read == value));
    return {available ? pipe : VK_NULL_HANDLE, layout, set, {0.1f, 0.2f}, {0.9f, 0.8f}, 200, back};
}
}
struct BufferRef {
    VkBuffer buffer;
    VkDeviceSize offset;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
BufferRef stream_copy(const paint::Vertex* vertices, size_t bytes) {
    REQUIRE(bytes == 6 * sizeof(*vertices));
    for (int i = 0; i < 6; ++i) {
        const auto& v = vertices[i];
        const bool right = i == 1 || i == 2 || i == 4;
        const bool bottom = i == 2 || i == 4 || i == 5;
        CHECK((v.pos.x == right && v.pos.y == bottom && v.col == 0xffffffffu));
        CHECK((v.uv.x == (right ? 0.9f : 0.1f) && v.uv.y == (bottom ? 0.8f : 0.2f)));
    }
    return {upload ? buffer : VK_NULL_HANDLE, 256};
}
void end_pass(VkCommandBuffer) { commands += "end "; }
void full_barrier(VkCommandBuffer, const char*) { commands += "barrier "; }
void vkCmdBeginRendering(VkCommandBuffer c, const VkRenderingInfo* info) {
    REQUIRE((c == cmd && info->layerCount == 1 && info->colorAttachmentCount == 1 && info->pColorAttachments));
    const auto& color = *info->pColorAttachments;
    CHECK((color.imageView == view && color.imageLayout == VK_IMAGE_LAYOUT_GENERAL));
    CHECK((color.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && color.storeOp == VK_ATTACHMENT_STORE_OP_STORE));
    render_area = info->renderArea;
    commands += "load ";
}
void vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline p) {
    CHECK(p == pipe);
    commands += "pipe ";
}
void vkCmdBindVertexBuffers2(VkCommandBuffer, int, int, const VkBuffer* b, const VkDeviceSize* offset, const void*, const void*) {
    CHECK((*b == buffer && *offset == 256));
    commands += "quad ";
}
void vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout l, int, int,
                             const VkDescriptorSet* s, int, const void*) {
    CHECK((l == layout && *s == set));
    commands += "surface ";
}
void vkCmdSetViewport(VkCommandBuffer, int, int, const VkViewport* vp) {
    viewport = *vp;
    commands += "viewport ";
}
void vkCmdSetScissor(VkCommandBuffer, int, int, const VkRect2D* rect) {
    active_scissor = *rect;
    commands += "scissor ";
}
void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout l, VkShaderStageFlags stage, int offset, size_t size, const float* p) {
    CHECK(l == layout);
    if (stage == VK_SHADER_STAGE_VERTEX_BIT) {
        CHECK((offset == 0 && size == 16 && p[0] == 2 && p[1] == 2 && p[2] == -1 && p[3] == -1));
        commands += "transform ";
    } else {
        CHECK((stage == VK_SHADER_STAGE_FRAGMENT_BIT && offset == 16 && size == 4 && *p == 200));
        commands += "white ";
    }
}
void vkCmdDraw(VkCommandBuffer c, int n, int instances, int start, int first) {
    CHECK((c == cmd && n == 6 && instances == 1 && !start && !first));
    draws.push_back(active_scissor);
    commands += "draw ";
}
void vkCmdEndRendering(VkCommandBuffer) { commands += "store "; }
[[maybe_unused]] void draw_state_disturbed() { commands += "reset "; }
void logf(const char*, ...) {}
bool record_pause_body(VkCommandBuffer, VkImageView, VkFormat, PresentSourceRect, uint64_t, uint64_t, bool = false);
#include "cut/pause_record.inc"

struct Texture {
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
} target;
void texture_written(Texture* tex) { CHECK(tex == &target); commands += "written "; }
struct Targets {
    uint32_t width = sw, height = sh, n = 1;
    Texture* color[1] = {&target};
    VkImageView color_view[1] = {view};
    VkFormat color_format[1] = {format};
    bool has_block_images = false;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
};
void insert(bool marked, Targets at = {}) {
    struct { uint64_t pause_body; } d{marked ? visit : 0};
    const uint64_t rec_value = value;
#include "cut/pause_insert.inc"
}
void shot_ask_record(VkCommandBuffer, int, uint32_t, uint32_t, const int*, uint64_t, bool&) {
#include "cut/pause_route.inc"
    if (capture) commands += "readback ";
}
struct Attachment { VkImageView view; VkFormat format; VkImage blocks; };
Attachment texture_attachment(Texture* tex, int, const void*) {
    CHECK(tex == &target);
    return {view, format, VK_NULL_HANDLE};
}
namespace headset {
struct Source { int image; uint32_t w, h, layers; const int* crop; };
bool enabled;
bool on() { return enabled; }
void present(VkCommandBuffer c, const Source& src, uint64_t read) {
    CHECK((c == cmd && src.image == 1 && src.w == sw && src.h == sh && src.layers == 1 && src.crop && read == value));
    commands += "headset ";
}
}
bool framegen_overlay;
void reflex_game_submitted() {}
void framegen_queue(uint64_t read, uint64_t display) {
    CHECK(read == value);
    CHECK((!display || display == visit));
    framegen_overlay = !display;
}
void present(bool interpolated = false, const int* crop = nullptr) {
    Texture* tex = &target;
    const int t = 0;
    struct { bool offscreen = false; } dev;
    const int headless_fx = 0, src = 1, full[4] = {};
    if (!crop) crop = full;
    constexpr uint32_t kShotW = 1280, kShotH = 720;
    bool shot_ui_lock = false;
    struct { VkCommandBuffer cmd; } r{cmd};
#include "cut/pause_present.inc"
    CHECK((!pause_scene_display() || pause_scene_display() == visit));
    commands += pause_scene_display() ? "grade" : "grade overlay";
}
const std::string body = "end barrier load pipe quad surface viewport transform white scissor draw store barrier reset written ";
TEST_CASE("only a restored surface leaves the native Back label exposed") {
    available = upload = true;
    for (bool edge : {false, true}) {
        back = {0.75f, 0.875f, edge ? 1.5f : 0.9375f, edge ? 1.5f : 0.96875f};
        capture = false;
        draws.clear();
        insert(true);
        REQUIRE(draws.size() == 1);
        CHECK((viewport.x == 0 && viewport.y == 0 && viewport.width == sw && viewport.height == sh));
        CHECK((render_area.extent.width == sw && render_area.extent.height == sh));
        CHECK((draws[0].extent.width == sw && draws[0].extent.height == sh));
        present();
        capture = true;
        draws.clear();
        insert(true);
        present();
        const VkRect2D button{{1080, 945}, {edge ? 360u : 270u, edge ? 135u : 102u}};
        const auto right = [](VkRect2D r) { return r.offset.x + (int)r.extent.width; };
        const auto bottom = [](VkRect2D r) { return r.offset.y + (int)r.extent.height; };
        const auto disjoint = [&](VkRect2D a, VkRect2D b) {
            return right(a) <= b.offset.x || right(b) <= a.offset.x || bottom(a) <= b.offset.y || bottom(b) <= a.offset.y;
        };
        CHECK(draws.size() == (edge ? 2 : 4));
        unsigned area = 0;
        for (size_t i = 0; i < draws.size(); ++i) {
            const auto r = draws[i];
            CHECK((r.offset.x >= 0 && r.offset.y >= 0 && right(r) <= (int)sw && bottom(r) <= (int)sh));
            CHECK(disjoint(r, button));
            for (size_t j = 0; j < i; ++j) CHECK(disjoint(r, draws[j]));
            area += r.extent.width * r.extent.height;
        }
        CHECK(area == sw * sh - button.extent.width * button.extent.height);
    }
    back = {};
}
TEST_CASE("a restored pause body and Back exclusion use the visible crop") {
    const int crop[] = {16, 8, 1280, 720};
    available = upload = capture = true;
    back = {0.75f, 0.875f, 1, 1};
    draws.clear();
    insert(true);
    present(false, crop);
    back = {};
    capture = false;
    CHECK((viewport.x == 16 && viewport.y == 8 && viewport.width == 1280 && viewport.height == 720));
    CHECK((render_area.offset.x == 16 && render_area.offset.y == 8));
    CHECK((render_area.extent.width == 1280 && render_area.extent.height == 720));
    REQUIRE(draws.size() == 2);
    CHECK((draws[0].offset.x == 16 && draws[0].offset.y == 8));
    CHECK((draws[0].extent.width == 1280 && draws[0].extent.height == 630));
    CHECK((draws[1].offset.x == 16 && draws[1].offset.y == 638));
    CHECK((draws[1].extent.width == 960 && draws[1].extent.height == 90));
}
TEST_CASE("the marker inserts one surface and returns game state to replay") {
    available = upload = true;
    capture = false;
    commands.clear();
    insert(false);
    Targets at;
    at.samples = VK_SAMPLE_COUNT_4_BIT;
    insert(true, at);
    at.samples = VK_SAMPLE_COUNT_1_BIT;
    at.has_block_images = true;
    insert(true, at);
    available = false;
    insert(true);
    available = true;
    upload = false;
    insert(true);
    CHECK(commands.empty());
    upload = true;
    insert(true);
    const auto expected = body;
    CHECK(commands == expected);
    present();
}
TEST_CASE("a missing pause surface or upload falls back for that window frame only") {
    capture = false;
    for (bool missing_surface : {true, false}) {
        available = !missing_surface;
        upload = missing_surface;
        commands.clear();
        insert(true);
        present();
        CHECK(commands == "grade overlay");

        available = upload = true;
        commands.clear();
        insert(true);
        present();
        CHECK(commands == body + "grade");
    }
}
TEST_CASE("a late pause surface can still go into the live picture before grading") {
    capture = available = false;
    upload = true;
    commands.clear();
    insert(true);
    CHECK(commands.empty());
    available = true;
    present();
    CHECK(commands == body + "grade");
}
TEST_CASE("a skipped pause draw reaches frame generation until a later insertion succeeds") {
    capture = false;
    available = upload = true;
    framegen_overlay = false;
    commands.clear();
    Targets at;
    at.color_view[0] = VK_NULL_HANDLE;
    insert(true, at);
    present(true);
    CHECK(commands == "grade overlay");
    CHECK(framegen_overlay);
    commands.clear();
    insert(true);
    insert(true);   // a second marker cannot duplicate the first draw
    present(true);
    CHECK_FALSE(framegen_overlay);
    CHECK(commands == body + "grade");
}
TEST_CASE("a missing marker leaves the live body to the presenter without inserting a previous surface") {
    available = upload = true;
    for (bool due : {false, true}) {
        capture = due;
        for (bool interpolated : {false, true}) {
            framegen_overlay = false;
            commands.clear();
            insert(false);
            present(interpolated);
            CHECK(commands == (due ? "readback grade overlay" : "grade overlay"));
            CHECK(framegen_overlay == interpolated);
        }
    }
}
TEST_CASE("clean captures restore the published surface before output grading") {
    available = upload = true;
    headset::enabled = true;
    for (bool due : {false, true, false, true}) {
        capture = due;
        commands.clear();
        insert(true);
        present();
        const auto expected = (due ? "readback " : "") + body + "headset grade";
        CHECK(commands == expected);
    }
    headset::enabled = false;
    commands.clear();
    target.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    insert(true);
    present();
    CHECK(commands == "readback grade overlay");
    target.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    commands.clear();
    insert(true);
    present(true);
    CHECK(commands == "readback grade overlay");
}
}
