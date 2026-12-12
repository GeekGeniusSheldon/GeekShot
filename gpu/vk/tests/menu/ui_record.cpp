// The overlays' render pass (vk_paint.cpp record, layout: cut): the textures uploaded first, TRANSFER_DST to
// COLOR_ATTACHMENT after the transfers, one pass that loads and stores, back for the present; sRGB and HDR10 targets,
// a capture, pop-outs, nothing recorded without a view or a texture. And ui_draw_capture's viewport (vk_ui.cpp: cut).
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "check.h"
#include "std_all.h"
namespace rec {
bool can_make = true, can_draw = true;
void logf(const char*, ...) {}
std::string calls;
struct Texture { int id; };
struct List { struct { int Size = 1; } IdxBuffer; };
List frame;
std::vector<Texture*> live;
bool upload(VkCommandBuffer, Texture&) { calls += "U"; return can_make; }
struct { std::vector<VkImageView> swap_views; std::vector<VkImage> swap_images; bool hdr = false; } dev;
struct LsSettings { int hdr_paper_white = 200; } now_settings;   // (the game's snapshot)
const LsSettings& settings_now() { return now_settings; }
int64_t presents = 0;
bool ready = true, srgb_target = false;
VkFormat pipeline_format = VK_FORMAT_B8G8R8A8_UNORM;
struct Colours { int mode = 0; bool hdr = false; float white = 200; };
void reap(bool) { calls += "r"; }
// (the colours as the target wants them: L linear for an sRGB image, H HDR10's; then the list drawn)
bool draw(VkCommandBuffer, const List&, uint32_t, uint32_t, VkFormat format, Colours& c) {
    if (format == VK_FORMAT_R8G8B8A8_UNORM) calls += "S";
    calls += srgb_target ? "L" : c.hdr ? "H" : "";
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
#include "cut/uir_offscreen.inc"

// (the frame's offscreen list: none asked for here)
void draw_offscreen(VkCommandBuffer, const Offscreen&, Colours&) { calls += "O"; }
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
    record(cmd, 0, 640, 360, 0);
    CHECK((calls == "rUUB[LD]B" && barriers[0].image == (VkImage)0x100));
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
    void draw(float y) {
        header();
        VtxBuffer.push_back({{20, y}, {0, 0}, 0xffffffff});
        IdxBuffer.push_back(VtxBuffer.Size - 1);
        ++CmdBuffer.v.back().ElemCount;
    }
};
#include "cut/uiv_paint.inc"
}  // namespace paint
using namespace paint;
struct MkwUiFrame { unsigned width, height; } live{2560, 1440};
const MkwUiFrame* frame = &live;
bool usable() { return true; }
void draw_ui(List* list, bool popouts) {
    REQUIRE_FALSE(popouts);
    list->PushClipRect({10, 1300}, {100, 1400}, true);
    list->draw(1370);
    list->PopClipRect();
    list->PushClipRectFullScreen();
    list->draw(1380);
    list->PopClipRect();
}
#include "cut/uiv_capture.inc"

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
}  // namespace view
