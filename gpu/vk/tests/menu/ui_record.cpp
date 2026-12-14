// The overlays' render pass (vk_paint.cpp record, layout: cut): the textures uploaded first, TRANSFER_DST to
// COLOR_ATTACHMENT after the transfers, one pass that loads and stores, back for the present; sRGB and HDR10 targets,
// a capture, pop-outs, nothing recorded without a view or a texture. And ui_draw_capture's viewport (vk_ui.cpp: cut).
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "check.h"
#include "std_all.h"
#include "ui_draw.h"
namespace rec {
bool can_make = true, can_draw = true;
void logf(const char*, ...) {}
std::string calls;
struct Texture { int id; };
struct List { struct { int Size = 1; } IdxBuffer; };
List frame;
std::vector<Texture*> live;
bool upload(VkCommandBuffer, Texture&) { calls += "U"; return can_make; }
struct { std::vector<VkImageView> swap_views; std::vector<VkImage> swap_images; bool hdr = false, offscreen = false; } dev;
struct LsSettings { int hdr_paper_white = 200; } now_settings;   // (the game's snapshot)
const LsSettings& settings_now() { return now_settings; }
int64_t presents = 0;
uint64_t capture_until = 0;
uint64_t vk_retirement_value() { return 61; }
void start_lists(bool) {}
bool ready = true, srgb_target = false;
VkFormat pipeline_format = VK_FORMAT_B8G8R8A8_UNORM;
struct Colours { int mode = 0; bool srgb = srgb_target, hdr = false; float white = 200; };
void reap(bool) { calls += "r"; }
// (the colours as the target wants them: L linear for an sRGB image, H HDR10's; then the list drawn)
bool draw(VkCommandBuffer, const List&, uint32_t, uint32_t, VkFormat format, Colours& c) {
    if (format == VK_FORMAT_R8G8B8A8_UNORM) calls += "S";
    calls += c.srgb ? "L" : c.hdr ? "H" : "";
    if (!can_draw) return false;
    calls += "D";
    return true;
}
std::vector<VkImageMemoryBarrier2> barriers;
void vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* d) {
    CHECK((d->imageMemoryBarrierCount == 1 && !d->bufferMemoryBarrierCount && !d->memoryBarrierCount));
    barriers.push_back(d->pImageMemoryBarriers[0]);
    calls += "B";
}
VkRenderingInfo rendering;
VkRenderingAttachmentInfo attachment;
void vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo* ri) {
    rendering = *ri;
    CHECK(ri->colorAttachmentCount == 1);
    attachment = ri->pColorAttachments[0];
    calls += "[";
}
void vkCmdEndRendering(VkCommandBuffer) { calls += "]"; }
struct Vec2 { float x, y; };
struct Vec4 { float x, y, z, w; };
#include "cut/uir_offscreen.inc"
;

bool draw_offscreen(VkCommandBuffer, const Offscreen&, VkFormat format, Colours& c) {
    CHECK((format == pipeline_format && !c.hdr));
    calls += "O";
    return can_draw;
}
PauseBody pause_body_next;
bool pause_visible = false;
void paint_pause_surface(VkCommandBuffer, const PauseBody& body) {
    CHECK((body.list && body.w == 640 && body.h == 360));
    calls += "A";
    pause_visible = true;
}
void hide_pause_surface() { pause_visible = false; }
// (the pop-out windows' pictures: P drawn, its mode as the overlays'; done, or asked again next frame)
struct Popout { const List* list = nullptr; };
std::unordered_map<uint64_t, Popout> popouts_;
bool popout_done = true;
int popout_mode = -1;
bool draw_popout(VkCommandBuffer, Popout&, Colours& c) { calls += "P"; popout_mode = c.mode; return popout_done; }
#include "cut/uir_record.inc"
}  // namespace rec

namespace rec {

TEST_CASE("the overlays' pass: textures, barrier in, load and store, barrier out; nothing while a texture is missing") {
    VkCommandBuffer cmd = (VkCommandBuffer)0x10;
    dev.swap_images = {(VkImage)0x100, (VkImage)0x101, (VkImage)0x102};
    dev.swap_views = {(VkImageView)0x200, (VkImageView)0x201, VK_NULL_HANDLE};
    Texture atlas{1}, image{2};
    live = {&atlas, &image};
    record(cmd, 1, 640, 360, 0);   // (mode 0: no colour vision correction)
    CHECK(calls == "rUUB[D]B");   // (reap, the textures' uploads, to the attachment, the pass, back) CHECK(presents == 1);
    const VkImageMemoryBarrier2& in = barriers[0];
    CHECK(in.image == (VkImage)0x101);
    CHECK((in.oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && in.newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));
    CHECK((in.srcStageMask == VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT && in.srcAccessMask == VK_ACCESS_2_TRANSFER_WRITE_BIT));
    CHECK(in.dstStageMask == VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);
    CHECK(((in.dstAccessMask & VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT) && (in.dstAccessMask & VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)));
    CHECK((in.subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && in.subresourceRange.levelCount == 1 && in.subresourceRange.layerCount == 1));
    CHECK((attachment.imageView == (VkImageView)0x201 && attachment.imageLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));
    CHECK((attachment.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && attachment.storeOp == VK_ATTACHMENT_STORE_OP_STORE));
    CHECK((rendering.renderArea.offset.x == 0 && rendering.renderArea.offset.y == 0 && rendering.renderArea.extent.width == 640 && rendering.renderArea.extent.height == 360 && rendering.layerCount == 1));
    const VkImageMemoryBarrier2& out = barriers[1];
    CHECK(out.image == (VkImage)0x101);
    CHECK((out.oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && out.newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL));
    CHECK((out.srcStageMask == VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT && out.srcAccessMask == VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT));
    CHECK((out.dstStageMask == VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT && (out.dstAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT)));
    // (an sRGB image without a UNORM view: the colours made linear as they are drawn)
    calls.clear(), barriers.clear(), srgb_target = true;
    pipeline_format = VK_FORMAT_B8G8R8A8_SRGB;
    record(cmd, 0, 640, 360, 0);
    CHECK((calls == "rUUB[LD]B" && barriers[0].image == (VkImage)0x100));
    calls.clear(), barriers.clear();
    CHECK(record_capture(cmd, (VkImage)0x100, (VkImageView)0x200, 640, 360, 0));
    CHECK(calls == "rUUB[SD]B");
    pipeline_format = VK_FORMAT_B8G8R8A8_UNORM;
    // (an HDR10 image: the colours as HDR10 shows them, at the paper white)
    calls.clear(), barriers.clear(), srgb_target = false, dev.hdr = true;
    record(cmd, 0, 640, 360, 0);
    CHECK(calls == "rUUB[HD]B");
    calls.clear(), barriers.clear();
    CHECK(record_capture(cmd, (VkImage)0x100, (VkImageView)0x200, 640, 360, 0));
    CHECK(calls == "rUUB[SD]B");
    calls.clear(), barriers.clear(), can_draw = false;
    CHECK(!record_capture(cmd, (VkImage)0x100, (VkImageView)0x200, 640, 360, 0));
    CHECK(calls == "rUUB[S]B");
    can_draw = true;
    dev.hdr = false;
    // (an image with no view, or past the views: nothing recorded on it)
    calls.clear(), barriers.clear();
    record(cmd, 2, 640, 360, 0);
    record(cmd, 7, 640, 360, 0);
    CHECK((calls == "rr" && barriers.empty()));
    // (a texture that could not be made: nothing drawn that frame, no barrier, no pass; made the next frame, all as before)
    calls.clear(), barriers.clear(), can_make = false;
    record(cmd, 0, 640, 360, 0);
    CHECK((calls == "rUU" && barriers.empty()));
    calls.clear(), can_make = true;
    record(cmd, 0, 640, 360, 0);
    CHECK(calls == "rUUB[D]B");
    // (a popped-out window's picture asked: drawn before the overlays' pass, in their Colour vision mode, once)
    List pop;
    calls.clear(), popouts_[7].list = &pop;
    CHECK(record_capture(cmd, (VkImage)0x100, (VkImageView)0x200, 640, 360, 1));
    CHECK((calls == "rUUB[SD]B" && popout_mode == -1 && popouts_[7].list == &pop));
    calls.clear();
    record(cmd, 0, 640, 360, 2);
    CHECK((calls == "rUUPB[D]B" && popout_mode == 2 && !popouts_[7].list));
    calls.clear();
    record(cmd, 0, 640, 360, 0);
    CHECK(calls == "rUUB[D]B");
    // (not drawn this frame: asked again the next)
    calls.clear(), popout_done = false, popouts_[7].list = &pop;
    record(cmd, 0, 640, 360, 0);
    CHECK((calls == "rUUPB[D]B" && popouts_[7].list == &pop));
    popouts_.clear();
    // Both offscreen jobs run before the window pass. The body belongs to one live frame.
    List labels, body;
    calls.clear();
    offscreen_next = {&labels, (VkImage)0x103, (VkImageView)0x203, 80, 40};
    pause_body_next = {&body, 640, 360};
    record(cmd, 0, 640, 360, 0);
    CHECK((calls == "rUUOAB[D]B" && offscreen_was_drawn && pause_visible && !pause_body_next.list));
    // A separate capture can neither consume a pending page nor hide the last live one on failure.
    pause_body_next = {&body, 640, 360};
    const auto live_presents = presents;
    CHECK(record_capture(cmd, (VkImage)0x100, (VkImageView)0x200, 640, 360, 0));
    CHECK((pause_visible && pause_body_next.list == &body));
    CHECK(!record_capture(cmd, VK_NULL_HANDLE, VK_NULL_HANDLE, 640, 360, 0));
    CHECK((presents == live_presents && capture_until == 61));
    CHECK((pause_visible && pause_body_next.list == &body));
    record(cmd, 2, 640, 360, 0);
    CHECK((!pause_visible && !pause_body_next.list));
    pause_body_next = {&body, 640, 360};
    record(cmd, 1, 640, 360, 0);
    CHECK(pause_visible);
    record(cmd, 1, 640, 360, 0);
    CHECK((!pause_visible && !offscreen_was_drawn));
}
}  // namespace rec

namespace view {
namespace paint {
using Col = uint32_t;
constexpr Col kAlphaShift = 24, kAlphaMask = 0xff000000;
struct Vec2 { float x, y; };
struct Vec4 { float x, y, z, w; };
struct Vertex { Vec2 pos, uv; Col col; };
struct Texture {};
struct Cmd { Vec4 ClipRect; Texture* tex; uint32_t IdxOffset, ElemCount; int gradient = -1; int VtxOffset = 0; };
template <class T> struct Buf {
    std::vector<T> v;
    int Size = 0;
    void clear() { v.clear(); Size = 0; }
    void push_back(const T& t) { v.push_back(t); ++Size; }
    T& operator[](int n) { return v[n]; }
};
class List {
    std::vector<Vec4> clips_;
    std::vector<Texture*> texs_;
    Vec4 full_{};
    int gradient_ = -1;
    uint32_t _VtxCurrentIdx = 0;
    void header();
public:
    Buf<Vertex> VtxBuffer;
    Buf<Cmd> CmdBuffer;
    Buf<uint32_t> IdxBuffer, Gradients;
    void reset(float w, float h);
    void set_full_clip(float w, float h);
    void PushClipRect(Vec2 a, Vec2 b, bool intersect);
    void PushClipRectFullScreen();
    void PopClipRect();
    void draw(float y, float x = 20, Col col = 0xffffffff) {
        header();
        VtxBuffer.push_back({{x, y}, {0, 0}, col});
        IdxBuffer.push_back(VtxBuffer.Size - 1);
        ++CmdBuffer.v.back().ElemCount;
    }
};
#include "cut/uiv_paint.inc"
}  // namespace paint
using namespace paint;
MkwUiFrame live{0, 2560, 1440};
const MkwUiFrame* frame = &live;
bool usable() { return true; }
struct { bool offscreen = false; VkExtent2D swap_extent{}; } dev;
std::atomic<bool> pause_header_shown{true}, pause_hosted{true};
uint64_t scene_display = 11;
uint64_t pause_scene_display() { return scene_display; }
std::string draws(const List& list) {
    std::string ids;
    for (const Vertex& v : list.VtxBuffer.v) ids += (char)v.col;
    return ids;
}
namespace ui {
std::string published;
Vec4 published_back;
void pause_body(const List* body, uint32_t, uint32_t, const float*, Vec4 back, uint64_t display) {
    CHECK(display == 11);
    published = draws(*body);
    published_back = back;
}
}
Vec4 picture;
void draw_batches(List* list, const MkwUiFrame*, uint32_t first, uint32_t) {
    list->PushClipRect({picture.x, picture.y}, {picture.x + picture.z, picture.y + picture.w}, true);
    list->draw(picture.y + 0.25f * picture.w, picture.x + first * 0.25f * picture.z, first);
    list->PopClipRect();
}
void draw_ui(List* list, const Vec4* shot);
#include "cut/uiv_capture.inc"
#include "cut/uiv_pause.inc"
void draw_ui(List* list, const Vec4* shot) {
    REQUIRE(shot != nullptr);
    if (frame->nroots) {
        const float pic[4]{picture.x, picture.y, picture.z, picture.w};
        draw_pause(list, frame, pic, shot);
        // An ordinary window that follows the pause groups stays in window coordinates.
        list->PushClipRectFullScreen();
        list->draw(0, 0);
        list->PopClipRect();
        return;
    }
    list->PushClipRect({10, 1300}, {100, 1400}, true);
    list->draw(1370);
    list->PopClipRect();
    list->PushClipRectFullScreen();
    list->draw(1380);
    list->PopClipRect();
}

TEST_CASE("the capture draws the UI in its own viewport") {
    List list;
    list.reset(1280, 720);
    ui_draw_capture(&list, 1280, 720);
    CHECK((list.CmdBuffer.Size == 2 && list.VtxBuffer.Size == 2));
    const auto first = list.CmdBuffer[0].ClipRect;
    const auto full = list.CmdBuffer[1].ClipRect;
    CHECK((first.y == 650 && first.w == 700));
    CHECK((full.z == 1280 && full.w == 720));
    CHECK((list.VtxBuffer[0].pos.y == 685 && list.VtxBuffer[1].pos.y == 690));
    list.PushClipRectFullScreen();
    list.draw(710);
    CHECK((list.CmdBuffer.v.back().ClipRect.w == 720));
}

TEST_CASE("an annotated shot maps the pause groups and their clips to the picture, with ordinary UI fitted separately") {
    MkwUiRoot roots[] = {{1, 1, MKW_UI_ROOT_PAUSE_HEADER}, {0, 1, MKW_UI_ROOT_PAUSE}, {4, 1, MKW_UI_ROOT_PAUSE_FOOTER},
                         {2, 1, MKW_UI_ROOT_PAUSE_BACK}};
    MkwUiFrame f{0, 1200, 900};
    f.roots = roots, f.nroots = 4, f.pause_display = 11;
    dev.swap_extent = {f.width, f.height};
    const auto near = [](float a, float b) { return std::abs(a - b) < 0.001f; };
    for (Vec4 rect : {Vec4{0, 112, 1200, 675}, Vec4{150, 0, 900, 900}, Vec4{0, 0, 1200, 900}}) {
        roots[3].rect[0] = rect.x + rect.z * 0.75f;
        roots[3].rect[1] = rect.y + rect.w * 0.875f;
        roots[3].rect[2] = rect.x + rect.z;
        roots[3].rect[3] = rect.y + rect.w;
        List list;
        list.reset(1280, 720);
        picture = rect;
        frame = &f;
        ui_draw_capture(&list, 1280, 720);
        frame = &live;
        REQUIRE((list.VtxBuffer.Size == 4 && list.CmdBuffer.Size == 2));
        CHECK(near(list.VtxBuffer[0].pos.x, 0));
        CHECK(near(list.VtxBuffer[1].pos.x, 320));
        CHECK(near(list.VtxBuffer[2].pos.x, 1280));
        CHECK(near(list.VtxBuffer[0].pos.y, 180));
        const Vec4 clip = list.CmdBuffer[0].ClipRect;
        CHECK((near(clip.x, 0) && near(clip.y, 0) && near(clip.z, 1280) && near(clip.w, 720)));
        const Vec4 window = list.CmdBuffer[1].ClipRect;
        CHECK((near(window.x, 160) && near(window.z, 1120) && near(list.VtxBuffer[3].pos.x, 160)));

        // A timer shot uses the target's own frame dimensions. The corresponding live window keeps its bars.
        const float pic[4]{rect.x, rect.y, rect.z, rect.w};
        for (bool timer : {false, true}) {
            list.reset(1200, 900);
            dev.offscreen = timer;
            scene_display = 0;
            draw_pause(&list, &f, pic, nullptr);
            if (!timer) {
                CHECK((near(ui::published_back.x, 0.75f) && near(ui::published_back.y, 0.875f)));
                CHECK((near(ui::published_back.z, 1) && near(ui::published_back.w, 1)));
            }
            scene_display = 11;
            dev.offscreen = false;
            REQUIRE(list.VtxBuffer.Size == 3);
            const Vec4 area = list.CmdBuffer[0].ClipRect;
            CHECK(near(area.x, timer ? 0 : rect.x));
            CHECK(near(area.y, timer ? 0 : rect.y));
            CHECK(near(area.z, timer ? 1200 : rect.x + rect.z));
            CHECK(near(area.w, timer ? 900 : rect.y + rect.w));
        }
    }
}

TEST_CASE("a sparse headless shot has its own body under its header and footer, never a previous shot's") {
    const float pic[4] = {0, 0, 640, 360};
    picture = {0, 0, 640, 360};
    dev.swap_extent = {640, 360};
    MkwUiRoot roots[] = {{'H', 1, MKW_UI_ROOT_PAUSE_HEADER}, {'A', 1, MKW_UI_ROOT_PAUSE}, {'F', 1, MKW_UI_ROOT_PAUSE_FOOTER},
                         {'K', 1, MKW_UI_ROOT_PAUSE_BACK}};
    MkwUiFrame f{};
    f.width = 640, f.height = 360, f.roots = roots, f.nroots = 4, f.pause_display = 11;
    const auto render = [&](bool live_frame) {
        List list;
        list.reset(640, 360);
        draw_pause(&list, &f, pic, live_frame ? nullptr : &picture);
        return draws(list);
    };
    scene_display = 10;
    CHECK((render(true) == "H" && ui::published == "AK"));
    ui::published.clear();
    // A windowed pair can see the previous nonzero UI visit before the next UI tick.
    CHECK((render(false) == "H" && ui::published.empty()));
    scene_display = 11;
    CHECK((render(true) == "HF" && ui::published == "AK"));
    ui::published.clear();
    CHECK((render(false) == "AHF" && ui::published.empty()));
    // A clean capture or a missed marker uses only the live UI. A stale body in the list
    // cannot show up over stock tabs or gameplay.
    scene_display = 0;
    CHECK((render(false) == "H" && ui::published.empty()));
    f.pause_display = 0;   // the last completed UI list belongs to a previous visit
    CHECK((render(true) == "H" && ui::published.empty()));
    CHECK((render(false) == "H" && ui::published.empty()));
    f.pause_display = 11;
    pause_hosted = false;
    CHECK((render(true) == "H" && ui::published.empty()));
    pause_hosted = true;
    pause_header_shown = false;
    CHECK((render(true).empty() && ui::published.empty()));
    pause_header_shown = true;
    CHECK((render(true) == "AHF" && ui::published == "AK"));
    scene_display = 11;
    ui::published.clear();
    dev.offscreen = true;
    CHECK((render(true) == "AHF" && ui::published.empty()));
    roots[1].first = 'B';
    CHECK((render(false) == "BHF" && ui::published.empty()));
    pause_hosted = false;
    CHECK((render(true) == "H" && ui::published.empty()));
    pause_hosted = true;
    dev.offscreen = false;
}
}  // namespace view
