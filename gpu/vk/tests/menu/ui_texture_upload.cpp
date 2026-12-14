// The painter's texture uploads (vk_paint.cpp upload, pixels, give_set, reap: cut) over a model of Vulkan and memory,
// coherent and not: the GPU sees the bytes (a dirty rect alone for a kept texture), failures stay retryable, and what is
// let go lives through every present of present_image's ring still in flight (or past the timeline with no window).
#include <vulkan/vulkan.h>
#include "self_run.h"
#include "source_text.h"
#include "settings_stand_in.h"
#include "std_all.h"
static void require(bool ok, const char* why) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", why); std::exit(1); }
}
using VmaAllocation = void*;
using Col = uint32_t;
enum class Format { kAlpha8, kRgba8 };
struct { VkDevice device{}; bool hdr=false; bool offscreen=false; } dev;
// (with no window, what the overlays let go waits for the timeline too: vk_replay.cpp's two, as a test sets them)
uint64_t retirement=0, timeline_done=0;
uint64_t vk_retirement_value() { return retirement; }
uint64_t vk_timeline_completed() { return timeline_done; }
static float encoded_white;
Col hdr10_of(Col c, float white) { encoded_white = white; return c; }
bool srgb_target=false, coherent=false;
std::atomic<bool> present_native_pq{false};
int64_t presents=0;
constexpr int kPresentSlotsMax = 8;   // (vk_internal.h's: ui_texture_upload_wiring checks it)
#include "cut/uit_ring.inc"
#include "cut/uit_texture.inc"
;
#include "cut/uit_state.inc"
struct Buffer { std::vector<uint8_t> cpu, visible; bool coherent; };
struct Image { unsigned w,h,bpp; std::vector<uint8_t> bytes; VmaAllocation allocation; };
struct Copy { VkBuffer buffer; VkImage image; std::vector<VkBufferImageCopy> regions; };
std::map<VkBuffer, Buffer> buffers;
std::map<VkImage, Image> images;
std::map<VkImageView, VkImage> views;
std::map<VkDescriptorSet, VkImageView> sets;
std::vector<Copy> pending;
uintptr_t serial=10;
unsigned flushes=0, barriers=0;
uint64_t flushed_bytes=0;
std::string fault;
template<class T> T handle() { return reinterpret_cast<T>(++serial); }
bool create_buffer(uint64_t size, VkBufferUsageFlags usage, bool host_visible, VkBuffer& buffer, VmaAllocation& allocation, void** mapped) {
    require(size && usage==VK_BUFFER_USAGE_TRANSFER_SRC_BIT && host_visible,"mapped transfer staging request");
    if(fault=="buffer") return false;
    buffer=handle<VkBuffer>(); auto& b=buffers[buffer]; b.cpu.assign((size_t)size,0x99); b.visible.assign((size_t)size,0xcc); b.coherent=coherent;
    allocation=&b; *mapped=b.cpu.data(); return true;
}
void flush_mapped(VmaAllocation allocation,uint64_t size) {
    auto found=std::find_if(buffers.begin(),buffers.end(),[&](auto& item){return &item.second==allocation;});
    require(found!=buffers.end(),"flush must name the staging allocation");
    auto& b=found->second; require(size && size<=b.cpu.size(),"flush range must be within the staging allocation");
    std::copy_n(b.cpu.begin(),(size_t)size,b.visible.begin()); flushes++; flushed_bytes=size;
}
bool create_image(const VkImageCreateInfo& ci,VkImage& image,VmaAllocation& allocation) {
    if(fault=="image") return false;
    const unsigned bpp=ci.format==VK_FORMAT_R8_UNORM?1:4;
    image=handle<VkImage>(); allocation=reinterpret_cast<void*>(++serial);
    images[image]={ci.extent.width,ci.extent.height,bpp,std::vector<uint8_t>((size_t)ci.extent.width*ci.extent.height*bpp,0x77),allocation};
    return true;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice,const VkImageViewCreateInfo* ci,const VkAllocationCallbacks*,VkImageView* view) {
    if(fault=="view") return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    require(images.count(ci->image),"view must refer to a live image");
    if(images.at(ci->image).bpp==1) require(ci->components.a==VK_COMPONENT_SWIZZLE_R && ci->components.r==VK_COMPONENT_SWIZZLE_ONE,"coverage seen as white, its alpha the R channel");
    *view=handle<VkImageView>(); views[*view]=ci->image; return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice,const VkDescriptorSetAllocateInfo* ai,VkDescriptorSet* out) {
    require(ai->descriptorSetCount==1,"one set a texture");
    if(fault=="descriptor") return VK_ERROR_OUT_OF_POOL_MEMORY;
    *out=handle<VkDescriptorSet>(); sets[*out]=VK_NULL_HANDLE; return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice,uint32_t n,const VkWriteDescriptorSet* w,uint32_t,const VkCopyDescriptorSet*) {
    require(n==1 && sets.count(w->dstSet) && views.count(w->pImageInfo->imageView) &&
            w->pImageInfo->imageLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,"descriptor names the texture's view");
    sets[w->dstSet]=w->pImageInfo->imageView;
}
VKAPI_ATTR VkResult VKAPI_CALL vkFreeDescriptorSets(VkDevice,VkDescriptorPool,uint32_t n,const VkDescriptorSet* s) {
    for(uint32_t i=0;i<n;i++) require(sets.erase(s[i])==1,"set lifetime");
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice,VkImageView view,const VkAllocationCallbacks*) {
    for(auto& s:sets) require(s.second!=view,"set must be freed before its view");
    require(views.erase(view)==1,"view lifetime");
}
void destroy_image(VkImage image,VmaAllocation allocation) {
    require(images.count(image) && images.at(image).allocation==allocation,"image allocation ownership");
    for(auto& v:views) require(v.second!=image,"view must be destroyed before image");
    images.erase(image);
}
void destroy_buffer(VkBuffer buffer,VmaAllocation allocation) {
    require(buffers.count(buffer) && &buffers.at(buffer)==allocation,"staging allocation ownership"); buffers.erase(buffer);
}
void layout(VkCommandBuffer,VkImage image,VkImageLayout,VkImageLayout,VkPipelineStageFlags2,VkAccessFlags2,VkPipelineStageFlags2,VkAccessFlags2) {
    require(images.count(image),"barrier image must be live"); barriers++;
}
VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(VkCommandBuffer,VkBuffer buffer,VkImage image,VkImageLayout layout,uint32_t count,const VkBufferImageCopy* copies) {
    require(buffers.count(buffer) && images.count(image) && count && layout==VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,"valid copy resources");
    pending.push_back({buffer,image,std::vector<VkBufferImageCopy>(copies,copies+count)});
}
void submit() {
    // GPU execution happens after recording returns, not at vkCmdCopyBufferToImage.
    // A flush after recording but before submission is also valid Vulkan usage.
    for(auto& c:pending) {
        require(buffers.count(c.buffer) && images.count(c.image),"submitted resources must remain live");
        auto& b=buffers.at(c.buffer); auto& im=images.at(c.image); auto& bytes=b.coherent?b.cpu:b.visible;
        for(auto& r:c.regions) {
            require(r.bufferOffset%4==0 && r.imageOffset.x>=0 && r.imageOffset.y>=0,"copy offset/alignment");
            require(r.imageOffset.x+r.imageExtent.width<=im.w && r.imageOffset.y+r.imageExtent.height<=im.h,"copy rectangle bounds");
            for(unsigned y=0;y<r.imageExtent.height;y++) {
                const size_t src=(size_t)r.bufferOffset+(size_t)y*r.imageExtent.width*im.bpp;
                const size_t dst=((size_t)(r.imageOffset.y+y)*im.w+r.imageOffset.x)*im.bpp;
                require(src+r.imageExtent.width*im.bpp<=bytes.size(),"staging copy bounds");
                std::copy_n(bytes.begin()+src,r.imageExtent.width*im.bpp,im.bytes.begin()+dst);
            }
        }
    }
    pending.clear();
}
static void logf(const char*, ...) {}   // (give_set's line, once: no log here)
#include "cut/uit_uploader.inc"

struct Vec2 { float x, y; };
struct Vec4 { float x, y, z, w; };
namespace paint { using ::Vec2; using ::Vec4; }
struct Vertex { Vec2 pos, uv; Col col; };
struct IntelDriverGate { ~IntelDriverGate() {} };
struct List {};
struct Offscreen {
    const List* list;
    VkImage image;
    VkImageView view;
    uint32_t w, h;
    bool fresh;
};
struct Colours { bool hdr = false, srgb = false; float white = 0; };
static bool painted_hdr, fresh;
static VkImage last_painted;
static bool draw_offscreen(VkCommandBuffer, const Offscreen& off, VkFormat, Colours& c) {
    painted_hdr = c.hdr;
    fresh = off.fresh;
    last_painted = off.image;
    return true;
}
static int builds, decode;
static std::map<VkPipeline, VkPipelineColorBlendAttachmentState> blends;
static VkResult extern_guarded_graphics(VkPipelineCache, const VkGraphicsPipelineCreateInfo* info, VkPipeline* pipeline) {
    ++builds;
    if (fault == "pipeline") return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    const auto* spec = info->pStages[1].pSpecializationInfo;
    decode = 0;
    if (spec) {
        int constants[2];
        require(spec->dataSize == sizeof constants && spec->mapEntryCount == 2, "colour conversion and alpha mode");
        std::memcpy(constants, spec->pData, sizeof constants);
        decode = constants[0];
        const auto src = info->pColorBlendState->pAttachments[0].srcColorBlendFactor;
        require(constants[1] == (src == VK_BLEND_FACTOR_ONE), "shader alpha mode matches the blend");
    }
    *pipeline = handle<VkPipeline>();
    blends[*pipeline] = info->pColorBlendState->pAttachments[0];
    return VK_SUCCESS;
}
static void check_blend(VkPipeline pipeline, VkBlendFactor source) {
    const auto& blend = blends.at(pipeline);
    require(blend.blendEnable && blend.srcColorBlendFactor == source &&
            blend.dstColorBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, "colour is premultiplied exactly once");
    require(blend.srcAlphaBlendFactor == VK_BLEND_FACTOR_ONE &&
            blend.dstAlphaBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, "coverage accumulates over the destination");
}
#include "cut/uit_fixture.inc"
;
static float pushed_white;
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags stages,
                                             uint32_t offset, uint32_t size, const void* values) {
    require(stages == VK_SHADER_STAGE_FRAGMENT_BIT && offset == 16 && size == sizeof(float), "image shader paper white");
    std::memcpy(&pushed_white, values, size);
}
#include "cut/uit_pause.inc"
#include "cut/uit_vertices.inc"

static VkPipeline choose_pipeline(VkCommandBuffer cmd, VkFormat format, VkPipeline pipe, const Texture* tex, const Colours& colours) {
    struct { int gradient = -1; } c;
#include "cut/uit_choose.inc"
    return use;
}

static void check_pause() {
    const auto cmd = handle<VkCommandBuffer>();
    VkCommandBufferSubmitInfo infos[2]{};
    infos[0].commandBuffer = handle<VkCommandBuffer>();
    infos[1].commandBuffer = cmd;
    VkSubmitInfo2 submission{};
    submission.pCommandBufferInfos = infos;
    List list;
    PauseBody body{&list, 64, 36, {0.1f, 0}, {0.9f, 1}, {0.75f, 0.875f, 1, 1}, 11};
    const auto target = VK_FORMAT_R8G8B8A8_UNORM;
    auto publish = [&](bool ok) {
        submission.commandBufferInfoCount = 2;
        pause_body_submitted(submission, ok);
    };
    dev.hdr = true;
    mkwvk::test_settings().hdr_paper_white = 240;
    for (const char* fail : {"image", "view", "descriptor"}) {
        fault = fail;
        paint_pause_surface(cmd, body);
        require(!pause_binding(target, 1, body.display).pipe, "a failed pause allocation stays hidden");
    }
    fault.clear();
    paint_pause_surface(cmd, body);
    require(painted_hdr && fresh, "HDR text uses the uploaded images' encoding");
    submission.commandBufferInfoCount = 1;
    pause_body_submitted(submission, true);
    require(!pause_binding(target, 1, body.display).pipe, "an unrelated submission does not publish");
    publish(false);
    require(!pause_binding(target, 1, body.display).pipe, "a refused submission stays hidden");
    paint_pause_surface(cmd, body);
    require(fresh, "a refused submission did not change the layout");
    publish(true);
    fault = "pipeline";
    require(!pause_binding(target, 1, body.display).pipe, "a pipeline failure skips the draw");
    fault.clear();
    require(!pause_binding(target, 1, body.display).pipe && builds == 1, "at most one pipeline attempt per frame");
    ++presents;
    paint_pause_surface(cmd, body);
    require(fresh, "a second surface is independent of the last submitted one");
    publish(true);
    retirement = 29;
    const auto sampled = pause_binding(target, 28, body.display);
    require(sampled.back.x == 0.75f && sampled.back.y == 0.875f, "the native Back bounds follow the sampled surface");
    require(sampled.pipe && sampled.white == 240 && decode == 3 && sampled.uv0.x == 0.1f, "retry, decode PQ for Expanded HDR");
    check_blend(sampled.pipe, VK_BLEND_FACTOR_ONE);
    require(pause_binding(VK_FORMAT_R16G16B16A16_SFLOAT, 28, body.display).pipe && decode == 2, "PQ into a linear scene");
    require(pause_binding(VK_FORMAT_A2B10G10R10_UNORM_PACK32, 28, body.display).pipe && decode == 3, "a 10-bit target alone does not mean PQ");
    present_native_pq = true;
    require(pause_binding(VK_FORMAT_A2B10G10R10_UNORM_PACK32, 28, body.display).pipe && decode == 0, "native PQ stays PQ");
    require(pause_binding(VK_FORMAT_B8G8R8A8_UNORM, 28, body.display).pipe && decode == 3, "native PQ does not extend to an SDR scene");
    present_native_pq = false;
    // A replay can still be recording its draw while frame generation submits the next overlay.
    const auto old_image = views.at(sets.at(sampled.set));
    body.display = 12;
    body.uv0.x = 0.2f;
    body.back = {};
    mkwvk::test_settings().hdr_paper_white = 320;
    paint_pause_surface(cmd, body);
    require(last_painted != old_image, "an outstanding read still owns its pixels, even at the same size");
    const auto before = pause_binding(target, 28, 11);
    require(!pause_binding(target, 28, body.display).pipe, "a pending new visit must not bind the previous body");
    require(before.back.x == 0.75f, "a pending write leaves Back bounds intact");
    require(before.set == sampled.set && before.white == 240 && before.uv0.x == 0.1f, "a pending write leaves the old binding intact");
    publish(true);
    retirement = 31;
    const auto after = pause_binding(target, 30, body.display);
    require(after.back.z == 0.0f, "a new frame can drop the native Back bounds");
    require(after.set != sampled.set && after.white == 320 && after.uv0.x == 0.2f, "a new submission publishes pixels and metadata together");
    last_painted = VK_NULL_HANDLE;
    require(!pause_binding(target, 30, 11).pipe, "an older marker must not draw a newer visit");
    timeline_done = 28;
    paint_pause_surface(cmd, body);
    require(!last_painted && sets.size() == 2, "a delayed replay blocks reuse without growing the pool");
    require(!pause_binding(target, 30, 13).pipe, "a busy GPU cannot borrow another visit's body");
    timeline_done = 29;
    paint_pause_surface(cmd, body);
    require(last_painted == old_image && !fresh, "the completed replay releases its image with the submitted layout");
    publish(false);
    require(!pause_binding(target, 30, body.display).pipe, "a refused update cannot display the previous page");
    body.w++;
    paint_pause_surface(cmd, body);
    require(fresh && !pause_binding(target, 30, body.display).pipe, "a resized image is private until submitted");
    hide_pause_surface();
    publish(true);
    require(!pause_binding(target, 31, body.display).pipe, "a late submission cannot revive a hidden body");
    hide_pause_surface();
    presents += kFramesLater;
    capture_until = 30;
    reap(false);
    require(sets.size() == 3, "a capture in flight still owns the painter's resources");
    timeline_done = 30;
    reap(false);
    require(sets.size() == 1 && sets.count(after.set), "last replay read protects the old descriptor");
    timeline_done = 31;
    reap(false);
    require(sets.empty() && images.empty() && views.empty(), "all hidden images are released");

    // A window with only an sRGB view gives us a linear sample even on an SDR desktop.
    dev.hdr = false;
    srgb_target = true;
    paint_pause_surface(cmd, body);
    publish(true);
    const auto srgb = VK_FORMAT_R8G8B8A8_SRGB;
    require(pause_binding(target, 32, body.display).pipe && decode == 4, "encode linear samples for an SDR UNORM scene");
    require(pause_binding(srgb, 32, body.display).pipe && decode == 0, "an sRGB attachment encodes the sample itself");
    srgb_target = false;
    paint_pause_surface(cmd, body);
    publish(true);
    require(pause_binding(srgb, 33, body.display).pipe && decode == 1, "decode an SDR UNORM sample before blending in linear light");
    const auto matching = pause_binding(target, 33, body.display);
    require(matching.pipe && decode == 0, "matching UNORM targets keep the original encoding");
    check_blend(matching.pipe, VK_BLEND_FACTOR_ONE);
    hide_pause_surface();
    timeline_done = 33;
    presents += kFramesLater;
    reap(false);
    require(sets.empty() && images.empty() && views.empty(), "the SDR images are released");
}

static void check_vertices() {
    std::set<Ring*> in_flight;
    for (presents = 1; presents <= kPresentSlotsMax; ++presents) {
        start_lists(true);
        // A world atlas, the pause body, eight animated pop-outs and the window all use the same allocator.
        for (int i = 0; i < 11; ++i) {
            Ring& r = next_vertices();
            require(!r.buf, "a list cannot overwrite a buffer still in flight");
            r.buf = handle<VkBuffer>();
            in_flight.insert(&r);
        }
        start_lists(false);
        require(!in_flight.count(&next_vertices()), "a paired capture has separate buffers");
    }
    presents = 1 + kRing;
    start_lists(true);
    require(in_flight.count(&next_vertices()), "a new frame reuses a completed list's storage");
}
static std::vector<uint8_t> pattern(unsigned w,unsigned h,bool alpha,unsigned seed) {
    std::vector<uint8_t> px((size_t)w*h*(alpha?1:4));
    for(unsigned y=0;y<h;y++) for(unsigned x=0;x<w;x++) {
        const size_t i=(size_t)y*w+x;
        if(alpha) { px[i]=uint8_t(x*23+y*31+seed*53); continue; }
        px[i*4]=uint8_t(x*17+y*3+seed*13); px[i*4+1]=uint8_t(x*5+y*19+seed*29);
        px[i*4+2]=uint8_t(x*11+y*7+seed*41); px[i*4+3]=uint8_t(x*23+y*31+seed*53);
    }
    return px;
}
static void init_pixels(Texture& tex,bool alpha,bool kept,unsigned seed) {
    tex.w=8; tex.h=6; tex.format=alpha?Format::kAlpha8:Format::kRgba8; tex.kept=kept; tex.pixels=pattern(8,6,alpha,seed);
}
/// tex as up on the GPU already, its image holding pattern seed 1
static void install_existing(Texture& tex,bool alpha) {
    tex.image=handle<VkImage>(); tex.alloc=reinterpret_cast<void*>(++serial); tex.view=handle<VkImageView>(); tex.set=handle<VkDescriptorSet>();
    images[tex.image]={8,6,alpha?1u:4u,pattern(8,6,alpha,1),tex.alloc}; views[tex.view]=tex.image; sets[tex.set]=tex.view; tex.up=true;
}
/// tex given back as user_texture_release gives it (vk_paint.cpp): its image, view and set to the dead list
static void release(Texture& tex) {
    Dead d{presents}; d.image=tex.image, d.alloc=tex.alloc, d.view=tex.view, d.set=tex.set; dead.push_back(d);
    tex.image=VK_NULL_HANDLE; tex.view=VK_NULL_HANDLE; tex.set=VK_NULL_HANDLE;
}
// In a window the overlays are recorded into each present's copy (vk_replay.cpp present_image), and the CPU knows a copy is
// done on the GPU only from present_image's wait for its frame slot: at present M, the copy of present M - S, S the ring's
// slots (present_slots_for: 3, and while frame generation's sets are on the game's timeline a slot per frame of two sets, up
// to kPresentSlotsMax). Presented ahead, a set's copies go to the GPU together, behind the game's next frame, so the GPU may
// be that far behind. What the copy of present used_at used (gone(): let go) must live through every ring's presents in
// flight, and still be let go after them
template<class Gone> static void ring_retire(int64_t used_at, Gone gone, const char* what) {
    int most=0, most_fg=0; bool most_two=false;
    for(int fg=0; fg<=8; fg++) for(bool two:{false,true}) {
        const int s=present_slots_for(fg,two);
        if(s>most) most=s, most_fg=fg, most_two=two;
    }
    for(int64_t m=used_at+1; m<=used_at+2*kPresentSlotsMax+2; m++) {
        presents=m; reap(false);
        if(gone() && m-used_at<most) {
            std::fprintf(stderr,"FAIL: %s, let go %lld presents after the copy that used it, while present_image keeps %d copies "
                         "in flight (frame generation %dx%s, present_slots_for): the GPU could still read it\n",what,
                         (long long)(m-used_at),most,most_fg,most_two?", two sets on the game's timeline":"");
            std::exit(1);
        }
    }
    require(gone(),"what the overlays let go is let go once the presents in flight are done");
}
static void finish(Texture& tex) {
    release(tex); reap(true);
    require(buffers.empty() && images.empty() && views.empty() && sets.empty() && dead.empty(),"retirement must release all resources");
}
static void check_image_targets() {
    const auto target = VK_FORMAT_R8G8B8A8_UNORM;
    const auto plain = pipeline_for(target, false);
    check_blend(plain, VK_BLEND_FACTOR_SRC_ALPHA);
    for (bool hdr : {false, true}) for (bool srgb : {false, true}) for (bool mask : {false, true}) {
        if (hdr && srgb) continue;
        Texture tex;
        init_pixels(tex, mask, false, 1);
        srgb_target = srgb;
        dev.hdr = hdr;
        encoded_white = pushed_white = 0;
        mkwvk::test_settings().hdr_paper_white = 240;
        require(upload({}, tex), "capture source upload");
        submit();
        dev.hdr = srgb_target = false;
        mkwvk::test_settings().hdr_paper_white = 320;
        Colours colours;
        const auto pipe = choose_pipeline({}, target, plain, &tex, colours);
        require(pipe != VK_NULL_HANDLE, "capture image pipeline");
        check_blend(pipe, VK_BLEND_FACTOR_SRC_ALPHA);
        if (mask || (!srgb && !hdr))
            require(pipe == plain && !encoded_white && !pushed_white, "coverage and SDR UNORM need no conversion");
        else if (srgb)
            require(pipe != plain && decode == 4 && !pushed_white, "sRGB view samples are linear and need encoding");
        else
            require(pipe != plain && decode == 3 && pushed_white == 240 && encoded_white == 240, "PQ uses its upload paper white");
        require(tex.pixels.empty(), "the original bytes are gone after upload");
        colours.hdr = true;
        colours.white = 320;
        pushed_white = 0;
        const auto live = choose_pipeline({}, target, plain, &tex, colours);
        require(live != VK_NULL_HANDLE, "live image pipeline");
        check_blend(live, VK_BLEND_FACTOR_SRC_ALPHA);
        if (mask)
            require(live == plain && !pushed_white, "HDR coverage uses only vertex colour");
        else if (hdr)
            require(live != plain && decode == 7 && pushed_white == 320.f / 240.f, "the live image follows paper white");
        else
            require(live != plain && decode == (srgb ? 6 : 5) && pushed_white == 320, "SDR images follow a live switch to HDR");
        colours.hdr = false;
        pushed_white = 0;
        require(choose_pipeline({}, target, plain, &tex, colours) == pipe, "a live SDR target uses the same conversion as the shot");
        colours.srgb = true;
        const auto linear = choose_pipeline({}, VK_FORMAT_R8G8B8A8_SRGB, plain, &tex, colours);
        if (mask || srgb)
            require(linear == plain, "a linear sample in a linear target keeps its colour");
        else
            require(linear && linear != plain && decode == (hdr ? 2 : 1), "the sRGB view needs linear samples");
        colours.srgb = srgb;
        colours.hdr = hdr;
        colours.white = 240;
        require(choose_pipeline({}, target, plain, &tex, colours) == plain, "matching images need no shader conversion");
        finish(tex);
    }
}
static int run(const std::string& mode, bool is_coherent) {
    coherent=is_coherent;
    if (mode == "pause") { check_pause(); return 0; }
    if (mode == "capture") { check_image_targets(); return 0; }
    if (mode == "vertices") { check_vertices(); return 0; }
    if(mode=="headless") dev.offscreen=true, retirement=7;   // (no window: RX_VK_SHOT_MENU's overlays, recorded on the timeline)
    const bool alpha=mode.rfind("alpha",0)==0;
    const bool dirty=mode.find("dirty")!=std::string::npos;
    Texture tex; init_pixels(tex,alpha,dirty,2);
    if(mode=="idle") {   // (up, nothing changed: no upload)
        install_existing(tex,alpha); require(upload({},tex) && buffers.empty() && pending.empty() && !flushes,"an unchanged texture has no upload");
        finish(tex); return 0;
    }
    if(mode=="destroy") { install_existing(tex,alpha); finish(tex); require(!flushes && pending.empty(),"destroy has no staging upload"); return 0; }
    if(mode=="ring-destroy") {   // (a texture given back: last sampled by the copy of present 5)
        install_existing(tex,alpha); presents=5; release(tex);
        ring_retire(5,[]{ return images.empty() && views.empty() && sets.empty(); },"a texture given back");
        require(buffers.empty() && dead.empty(),"ring-destroy: all released");
        return 0;
    }
    auto expected=pattern(8,6,alpha,2);
    if(dirty) {   // (a kept texture, up, two rects of it changed: those alone uploaded)
        install_existing(tex,alpha); expected=pattern(8,6,alpha,1);
        const std::vector<Texture::Rect> rects{{0,1,2,2},{5,4,3,2}};
        tex.updates=rects;
        const unsigned bpp=alpha?1:4;
        for(auto& r:rects) for(int y=r.y;y<r.y+r.h;y++) for(int x=r.x;x<r.x+r.w;x++)
            for(unsigned ch=0;ch<bpp;ch++) expected[((size_t)y*8+x)*bpp+ch]=tex.pixels[((size_t)y*8+x)*bpp+ch];
    }
    if(mode=="failure-descriptor") {   // (no set to be had, the pool spent: the image is uploaded, its draws wait for one)
        fault="descriptor"; srgb_target=alpha;
        require(upload({},tex),"a texture with no descriptor set is still uploaded");
        require(tex.up && tex.image && tex.view && !tex.set && pending.size()==1,"no set: uploaded, only its draws wait");
        fault.clear();
        require(upload({},tex) && tex.set && pending.size()==1,"its set made at the next upload, nothing copied again");
        VkImage image=pending[0].image; submit();
        require(images.at(image).bytes==expected,"GPU must see the texture's bytes");
        finish(tex);
        return 0;
    }
    if(mode.rfind("failure-",0)==0) {
        fault=mode.substr(8);
        require(!upload({},tex),"a failed create says so");
        require(!tex.up && !tex.image && !tex.view && !tex.set && !tex.pixels.empty(),"failed create must remain retryable");
        require(buffers.empty() && images.empty() && views.empty() && sets.empty() && dead.empty() && pending.empty() && !flushes,
                "failed create must not flush or record");
        fault.clear();
    }
    srgb_target=alpha;
    require(upload({},tex),"upload");
    require(tex.up && tex.set && pending.size()==1 && barriers==2,"successful upload publication/recording");
    require(dirty ? tex.updates.empty() && !tex.pixels.empty() : tex.pixels.empty(),"a kept texture keeps its pixels, another lets them go");
    require(flushes<=1,"one staging range is sufficient");
    auto& staged=buffers.at(pending[0].buffer); if(flushes) require(flushed_bytes<=staged.cpu.size() && flushed_bytes>0,"flush must cover the packed staging range");
    VkImage image=pending[0].image; submit();
    require(images.at(image).bytes==expected,"GPU must see expected RGBA/alpha bytes and preserve untouched pixels");
    if(dev.offscreen) {
        presents=kFramesLater; timeline_done=6;   // (the presents counted too, and the timeline)
        reap(false); require(!buffers.empty(),"headless: staging must live until the timeline is past its last use");
        timeline_done=7; reap(false); require(buffers.empty(),"headless: staging retires once the timeline is past it");
    } else {
        ring_retire(0,[]{ return buffers.empty(); },"an upload's staging buffer");
    }
    finish(tex);
    return 0;
}

static int run_case(const char* name) {
  const std::string s = name;
  const size_t sp = s.find(' ');
  return run(s.substr(0, sp), s.substr(sp + 1) == "coherent");
}
TEST_CASE("UI texture uploads and their retirement") {
  for (const char* cache : {"coherent", "noncoherent"})
    for (const char* c : {"rgba-create", "alpha-create", "rgba-dirty", "alpha-dirty", "failure-buffer", "failure-image", "failure-view",
                          "failure-descriptor", "destroy", "ring-destroy", "idle", "headless", "pause", "capture", "vertices"}) {
      const SelfRun r = run_self(std::string(c) + " " + cache);
      CHECK_MESSAGE(r.status == 0, c, " ", cache, ": ", r.out);
    }
  CHECK(src_has(read_repo_file("gpu/vk/vk_internal.h"), "constexpr int kPresentSlotsMax = 8;"));
}
LS_SELF_MAIN(run_case)
