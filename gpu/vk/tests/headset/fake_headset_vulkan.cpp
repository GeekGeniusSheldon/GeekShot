// The fake OpenXR runtime (scripts/fake_headset/fake_openxr.cpp) runs a whole session on a real Vulkan device, as an app
// runs one, and what it shows of the frames is right. It proves:
//   - frames with a quad and a projection layer are ended, and the one frame whose swapchain had no image
//     released yet is refused (OpenXR's XR_ERROR_LAYER_INVALID), no other; a static swapchain has one image, acquired once;
//   - the controllers read while it runs: the right controller's A held and its trigger pulled (FAKE_XR_PRESS), its aim
//     tracked; its queue is stalled now and then (FAKE_XR_STALL_S) and the session still ends and is destroyed;
//   - a dump asked for in the input file is written, of the frame it was asked at, and is what each eye sees: a correct one
//     is the eye's own picture filling it (the left eye's green, the right's blue) with the quad, 2 m ahead and 2 m wide,
//     over it in the middle of both, yellow (that frame's: every other frame's quad is red), and a half-clear sRGB glass to
//     its left blended in linear light (137 red over the picture's 188 green or blue). Checked at those places of each eye.
// The output is the report: one line a check, "ok" or "FAIL" with what was expected and what was seen, and where the
// pictures are (kept when a check fails). LS_GPU=1 only (lavapipe in CI, with the validation layer: the runtime's own
// Vulkan use is checked there).
#include <vulkan/vulkan.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>
#include "cut/fake_openxr.inc"
#include "ls_paths.h"
using namespace fake_xr;

#define NEED(x)                                                                                                              \
    do {                                                                                                                     \
        if (!(x)) {                                                                                                          \
            std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x);                                                             \
            std::exit(1);                                                                                                    \
        }                                                                                                                    \
    } while (0)
#define OK(x) NEED((x) == VK_SUCCESS)
#define XR(x) NEED((x) == XR_SUCCESS)
// (each check one line of the report: "ok: <what it proves>", or "FAIL: <what>: <expected>, <seen>" and the run stops)
#define EXPECT(cond, what, ...)                                                                                              \
    do {                                                                                                                     \
        if (cond) {                                                                                                          \
            std::printf("ok: %s\n", what);                                                                                  \
        } else {                                                                                                             \
            std::printf("FAIL: %s: ", what);                                                                                 \
            std::printf(__VA_ARGS__);                                                                                        \
            std::printf("\n");                                                                                               \
            std::exit(1);                                                                                                    \
        }                                                                                                                    \
    } while (0)

namespace {
VkDevice device;
VkQueue queue;
VkCommandPool pool;
VkCommandBuffer cmd;
VkFence fence;

/// One of a swapchain's images cleared to a colour, as an app writes one: in COLOR_ATTACHMENT_OPTIMAL before and after
void clear(VkImage image, uint32_t layer, const float rgba[4]) {
    OK(vkResetCommandBuffer(cmd, 0));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    OK(vkBeginCommandBuffer(cmd, &bi));
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image, b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkClearColorValue c;
    std::memcpy(c.float32, rgba, sizeof c.float32);
    vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &b.subresourceRange);
    std::swap(b.oldLayout, b.newLayout);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    OK(vkEndCommandBuffer(cmd));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1, si.pCommandBuffers = &cmd;
    OK(vkResetFences(device, 1, &fence));
    OK(vkQueueSubmit(queue, 1, &si, fence));
    OK(vkWaitForFences(device, 1, &fence, VK_TRUE, 5000000000ull));
}

struct Chain {
    XrSwapchain chain = XR_NULL_HANDLE;
    std::vector<VkImage> images;
};
Chain make_chain(XrSession s, uint32_t w, uint32_t h, uint32_t layers, VkFormat format = VK_FORMAT_R8G8B8A8_UNORM) {
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    ci.format = format, ci.sampleCount = 1, ci.width = w, ci.height = h;
    ci.faceCount = 1, ci.arraySize = layers, ci.mipCount = 1;
    Chain c;
    XR(x_CreateSwapchain(s, &ci, &c.chain));
    uint32_t n = 0;
    XR(x_EnumerateSwapchainImages(c.chain, 0, &n, nullptr));
    std::vector<XrSwapchainImageVulkanKHR> images(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
    XR(x_EnumerateSwapchainImages(c.chain, n, &n, (XrSwapchainImageBaseHeader*)images.data()));
    for (const auto& i : images) c.images.push_back(i.image);
    return c;
}
/// The next image of a chain written with each layer's colour and released
void fill(const Chain& c, std::initializer_list<const float*> colours) {
    uint32_t index = 0;
    XR(x_AcquireSwapchainImage(c.chain, nullptr, &index));
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = XR_INFINITE_DURATION;
    XR(x_WaitSwapchainImage(c.chain, &wi));
    uint32_t layer = 0;
    for (const float* rgba : colours) clear(c.images[index], layer++, rgba);
    XR(x_ReleaseSwapchainImage(c.chain, nullptr));
}
/// A PPM's pixel
struct Ppm {
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> rgb;
    explicit Ppm(const std::string& file) {
        FILE* f = std::fopen(file.c_str(), "rb");
        NEED(f);
        NEED(std::fscanf(f, "P6 %u %u 255", &w, &h) == 2);
        std::fgetc(f);
        rgb.resize((size_t)w * h * 3);
        NEED(std::fread(rgb.data(), 1, rgb.size(), f) == rgb.size());
        std::fclose(f);
    }
    const uint8_t* at(float u, float v) const { return &rgb[((size_t)(v * h) * w + (size_t)(u * w)) * 3]; }
};
bool near(const uint8_t* px, int r, int g, int b) { return std::abs(px[0] - r) < 3 && std::abs(px[1] - g) < 3 && std::abs(px[2] - b) < 3; }
#define RGB(px) (px)[0], (px)[1], (px)[2]
}  // namespace

int main() {
    if (const char* gpu = std::getenv("LS_GPU"); !gpu || std::strcmp(gpu, "1")) {
        std::puts("SKIP: a Vulkan device check (LS_GPU=1)");
        return 0;
    }
    const std::filesystem::path dir = std::filesystem::path(LS_BUILD) / "tmp" / ("fake-headset-" + std::to_string(getpid()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string input = (dir / "input.txt").string();
    // (the switches: fast frames, a press held, the queue stalled now and then, the input file for a dump)
    setenv("FAKE_XR_HZ", "500", 1);
    setenv("FAKE_XR_TURN", "0", 1);
    setenv("FAKE_XR_PRESS", "0:RA+RTRIGGER/60000", 1);
    setenv("FAKE_XR_STALL_S", "0.05", 1);
    setenv("FAKE_XR_STALL_MS", "30", 1);
    setenv("FAKE_XR_DUMP", dir.string().c_str(), 1);
    setenv("FAKE_XR_DUMP_W", "64", 1);
    setenv("FAKE_XR_EYE", "640x640", 1);
    setenv("FAKE_XR_INPUT", input.c_str(), 1);

    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strcpy(ci.applicationInfo.applicationName, "check");
    ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    const char* ext = XR_KHR_VULKAN_ENABLE_EXTENSION_NAME;
    ci.enabledExtensionCount = 1, ci.enabledExtensionNames = &ext;
    XrInstance xi = XR_NULL_HANDLE;
    XR(x_CreateInstance(&ci, &xi));
    XrSystemGetInfo gi{XR_TYPE_SYSTEM_GET_INFO};
    gi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId sys;
    XR(x_GetSystem(xi, &gi, &sys));
    XrGraphicsRequirementsVulkanKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
    XR(x_GetVulkanGraphicsRequirementsKHR(xi, sys, &req));

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "fake headset check", app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    VkInstance vi;
    if (vkCreateInstance(&ici, nullptr, &vi) != VK_SUCCESS) return std::puts("UNAVAILABLE: no Vulkan instance"), 1;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    XR(x_GetVulkanGraphicsDeviceKHR(xi, sys, vi, &physical));   // (the device the runtime drives: the app makes its own on it)
    uint32_t families = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
    std::vector<VkQueueFamilyProperties> fam(families);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, fam.data());
    uint32_t family = 0;
    while (family < families && !(fam[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) family++;
    NEED(family < families);
    const float priority = 1;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = family, qci.queueCount = 1, qci.pQueuePriorities = &priority;
    VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    v12.timelineSemaphore = VK_TRUE;   // (FAKE_XR_STALL_S's wait)
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &v12, dci.queueCreateInfoCount = 1, dci.pQueueCreateInfos = &qci;
    if (vkCreateDevice(physical, &dci, nullptr, &device) != VK_SUCCESS) return std::puts("UNAVAILABLE: no Vulkan device"), 1;
    vkGetDeviceQueue(device, family, 0, &queue);
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, pci.queueFamilyIndex = family;
    OK(vkCreateCommandPool(device, &pci, nullptr, &pool));
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = pool, cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, cai.commandBufferCount = 1;
    OK(vkAllocateCommandBuffers(device, &cai, &cmd));
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    OK(vkCreateFence(device, &fci, nullptr, &fence));

    XrGraphicsBindingVulkanKHR gb{XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
    gb.instance = vi, gb.physicalDevice = physical, gb.device = device, gb.queueFamilyIndex = family, gb.queueIndex = 0;
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &gb, sci.systemId = sys;
    XrSession s = XR_NULL_HANDLE;
    XR(x_CreateSession(xi, &sci, &s));
    XrSpace room, head;
    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.poseInReferenceSpace.orientation.w = 1, rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XR(x_CreateReferenceSpace(s, &rs, &room));
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    XR(x_CreateReferenceSpace(s, &rs, &head));

    // (the controllers: A and the trigger of the right hand, its aim)
    XrActionSet set;
    XrActionSetCreateInfo asi{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(asi.actionSetName, "check"), std::strcpy(asi.localizedActionSetName, "Check");
    XR(x_CreateActionSet(xi, &asi, &set));
    XrPath right, a_click, trigger_value, aim_pose, touch;
    XR(x_StringToPath(xi, "/user/hand/right", &right));
    XR(x_StringToPath(xi, "/user/hand/right/input/a/click", &a_click));
    XR(x_StringToPath(xi, "/user/hand/right/input/trigger/value", &trigger_value));
    XR(x_StringToPath(xi, "/user/hand/right/input/aim/pose", &aim_pose));
    XR(x_StringToPath(xi, "/interaction_profiles/oculus/touch_controller", &touch));
    XrAction act[3];
    const XrActionType types[3] = {XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_FLOAT_INPUT, XR_ACTION_TYPE_POSE_INPUT};
    const char* names[3] = {"a", "trigger", "aim"};
    for (int i = 0; i < 3; i++) {
        XrActionCreateInfo aci{XR_TYPE_ACTION_CREATE_INFO};
        std::strcpy(aci.actionName, names[i]), std::strcpy(aci.localizedActionName, names[i]);
        aci.actionType = types[i], aci.countSubactionPaths = 1, aci.subactionPaths = &right;
        XR(x_CreateAction(set, &aci, &act[i]));
    }
    const XrActionSuggestedBinding binds[3] = {{act[0], a_click}, {act[1], trigger_value}, {act[2], aim_pose}};
    XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    sb.interactionProfile = touch, sb.countSuggestedBindings = 3, sb.suggestedBindings = binds;
    XR(x_SuggestInteractionProfileBindings(xi, &sb));
    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1, at.actionSets = &set;
    XR(x_AttachSessionActionSets(s, &at));
    XrSpace aim;
    XrActionSpaceCreateInfo asc{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    asc.action = act[2], asc.subactionPath = right, asc.poseInActionSpace.orientation.w = 1;
    XR(x_CreateActionSpace(s, &asc, &aim));

    // (a quad 2 m ahead, 2 m wide: red; over the projection layer's eyes, green and blue)
    const Chain quad = make_chain(s, 32, 32, 1), eyes = make_chain(s, 64, 64, 2);
    // (a half-clear sRGB glass, left of the quad (x -2.0 to -1.2 m, u 0.07 to 0.26 of either eye): cleared to 0.5 red as light at alpha 0.5, stored sRGB 188,0,0,128)
    const Chain glass = make_chain(s, 8, 8, 1, VK_FORMAT_R8G8B8A8_SRGB);
    // (a static swapchain: one image, acquired, written and released once; a second acquire refused)
    uint32_t static_images = 0;
    XrResult static_again = XR_SUCCESS;
    {
        XrSwapchainCreateInfo sci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sci.createFlags = XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT;
        sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
        sci.format = VK_FORMAT_R8G8B8A8_UNORM, sci.sampleCount = 1, sci.width = sci.height = 8, sci.faceCount = sci.arraySize = sci.mipCount = 1;
        Chain st;
        XR(x_CreateSwapchain(s, &sci, &st.chain));
        XR(x_EnumerateSwapchainImages(st.chain, 0, &static_images, nullptr));
        std::vector<XrSwapchainImageVulkanKHR> images(static_images, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
        XR(x_EnumerateSwapchainImages(st.chain, static_images, &static_images, (XrSwapchainImageBaseHeader*)images.data()));
        for (const auto& i : images) st.images.push_back(i.image);
        const float grey[4] = {0.5f, 0.5f, 0.5f, 1};
        fill(st, {grey});
        uint32_t index = 0;
        static_again = x_AcquireSwapchainImage(st.chain, nullptr, &index);
        XR(x_DestroySwapchain(st.chain));
    }
    const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 1}, yellow[4] = {1, 1, 0, 1};
    const float half_red[4] = {0.5f, 0, 0, 0.5f};

    XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    bool running = false, focused = false, exiting = false, quad_refused = false, dumped = false, asked = false;
    bool a_held = false, a_active = false, aim_tracked = false;
    XrResult first_end = XR_SUCCESS;   // (the first frame's end, its swapchain with no image released yet)
    XrDuration period = 0;              // (the frame period xrWaitFrame tells)
    float trigger = -1;
    int frames = 0;
    const int64_t start = now_ns();
    while (!exiting) {
        NEED(now_ns() - start < 20000000000LL);
        XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
        while (x_PollEvent(xi, &ev) == XR_SUCCESS) {
            if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                const XrSessionState st = ((XrEventDataSessionStateChanged*)&ev)->state;
                if (st == XR_SESSION_STATE_READY) {
                    XR(x_BeginSession(s, &bi));
                    running = true;
                }
                if (st == XR_SESSION_STATE_FOCUSED) focused = true;
                if (st == XR_SESSION_STATE_STOPPING) {
                    XR(x_EndSession(s));
                    running = false;
                }
                if (st == XR_SESSION_STATE_EXITING) exiting = true;
            }
            ev = {XR_TYPE_EVENT_DATA_BUFFER};
        }
        if (!running) continue;
        XrFrameState fs{XR_TYPE_FRAME_STATE};
        XR(x_WaitFrame(s, nullptr, &fs));
        period = fs.predictedDisplayPeriod;
        XR(x_BeginFrame(s, nullptr));
        std::vector<const XrCompositionLayerBaseHeader*> layers;
        XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
        XrCompositionLayerProjection proj{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        XrCompositionLayerQuad q{XR_TYPE_COMPOSITION_LAYER_QUAD}, g{XR_TYPE_COMPOSITION_LAYER_QUAD};
        g.space = room, g.eyeVisibility = XR_EYE_VISIBILITY_BOTH, g.pose = {{0, 0, 0, 1}, {-1.6f, 0, -2}}, g.size = {0.8f, 0.8f};
        g.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
        g.subImage.swapchain = glass.chain, g.subImage.imageRect = {{0, 0}, {8, 8}};
        q.space = room, q.eyeVisibility = XR_EYE_VISIBILITY_BOTH, q.pose = {{0, 0, 0, 1}, {0, 0, -2}}, q.size = {2, 2};
        q.subImage.swapchain = quad.chain, q.subImage.imageRect = {{0, 0}, {32, 32}};
        // (the frame the dump is asked for has a yellow screen, every other a red one: a dump of another frame shows red)
        const bool dump_frame = fs.shouldRender && quad_refused && frames == 20 && !asked;
        if (fs.shouldRender) {
            if (!quad_refused) {   // (a layer whose swapchain has no image released yet: the frame is refused, once)
                const XrCompositionLayerBaseHeader* only[] = {(const XrCompositionLayerBaseHeader*)&q};
                XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
                ei.displayTime = fs.predictedDisplayTime, ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
                ei.layerCount = 1, ei.layers = only;
                first_end = x_EndFrame(s, &ei);
                quad_refused = true;
                continue;
            }
            fill(quad, {dump_frame ? yellow : red});
            fill(glass, {half_red});
            fill(eyes, {green, blue});
            XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
            li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, li.displayTime = fs.predictedDisplayTime, li.space = room;
            XrViewState vs{XR_TYPE_VIEW_STATE};
            XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            uint32_t n = 0;
            XR(x_LocateViews(s, &li, &vs, 2, &n, views));
            for (uint32_t e = 0; e < 2; e++) {
                pv[e].pose = views[e].pose, pv[e].fov = views[e].fov;
                pv[e].subImage.swapchain = eyes.chain, pv[e].subImage.imageRect = {{0, 0}, {64, 64}}, pv[e].subImage.imageArrayIndex = e;
            }
            proj.space = room, proj.viewCount = 2, proj.views = pv;
            layers = {(const XrCompositionLayerBaseHeader*)&proj, (const XrCompositionLayerBaseHeader*)&q,
                      (const XrCompositionLayerBaseHeader*)&g};
        }
        if (focused) {
            const XrActiveActionSet active{set, XR_NULL_PATH};
            XrActionsSyncInfo sy{XR_TYPE_ACTIONS_SYNC_INFO};
            sy.countActiveActionSets = 1, sy.activeActionSets = &active;
            XR(x_SyncActions(s, &sy));
            XrActionStateGetInfo agi{XR_TYPE_ACTION_STATE_GET_INFO};
            agi.action = act[0], agi.subactionPath = right;
            XrActionStateBoolean b{XR_TYPE_ACTION_STATE_BOOLEAN};
            XR(x_GetActionStateBoolean(s, &agi, &b));
            a_active = b.isActive, a_held = b.currentState;
            agi.action = act[1];
            XrActionStateFloat f{XR_TYPE_ACTION_STATE_FLOAT};
            XR(x_GetActionStateFloat(s, &agi, &f));
            trigger = f.isActive ? f.currentState : -1;
            XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
            XR(x_LocateSpace(aim, room, fs.predictedDisplayTime, &l));
            aim_tracked = l.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
        }
        XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
        ei.displayTime = fs.predictedDisplayTime, ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        ei.layerCount = (uint32_t)layers.size(), ei.layers = layers.data();
        if (dump_frame) {   // (a dump asked: at this frame's end)
            asked = true;
            FILE* f = std::fopen((input + ".new").c_str(), "w");
            NEED(f);
            std::fputs("dump\n", f);
            std::fclose(f);
            std::filesystem::rename(input + ".new", input);
        }
        XR(x_EndFrame(s, &ei));
        if (!layers.empty()) frames++;
        if (!dumped && std::filesystem::exists(dir / "dump1-right.ppm")) dumped = true;
        if (frames == 60) XR(x_RequestExitSession(s));   // (60 frames, 0.12 s at 500 Hz: past two stalls)
    }
    std::printf("the report (the pictures: %s, removed when every check passes):\n", dir.c_str());
    EXPECT(frames >= 60, "60 frames with a quad and a projection layer were ended (their pace is checked game-free)",
           "expected 60 frames ended with layers, saw %d", frames);
    EXPECT(period == 2000000, "the session's frame period is FAKE_XR_HZ's (500 Hz: 2 ms), as xrCreateSession set it",
           "expected 2000000 ns, saw %lld", (long long)period);
    EXPECT(static_images == 1, "a static swapchain has one image", "expected 1, saw %u", static_images);
    EXPECT(static_again == XR_ERROR_CALL_ORDER_INVALID, "its one image, once released, is not acquired again",
           "expected XR_ERROR_CALL_ORDER_INVALID (%d), saw %d", (int)XR_ERROR_CALL_ORDER_INVALID, (int)static_again);
    EXPECT(first_end == XR_ERROR_LAYER_INVALID, "a frame whose swapchain has no image released yet is refused",
           "expected XR_ERROR_LAYER_INVALID (%d), saw %d", (int)XR_ERROR_LAYER_INVALID, (int)first_end);
    EXPECT(sess->refused == 1, "the one frame whose swapchain had no image released yet was refused, and no other",
           "expected 1 frame refused, saw %llu", (unsigned long long)sess->refused);
    EXPECT(a_active && a_held, "the right controller's A, pressed by FAKE_XR_PRESS, reads held",
           "expected active and held, saw active %d held %d", a_active, a_held);
    EXPECT(trigger == 1, "its trigger reads pulled all the way", "expected 1, saw %.3f (-1: inactive)", trigger);
    EXPECT(aim_tracked, "its aim is located and tracked", "expected the position tracked, saw it not");
    EXPECT(gpu.stall_value >= 1, "its queue was stalled (FAKE_XR_STALL_S) and the frames went on after",
           "expected 1 stall or more, saw %llu", (unsigned long long)gpu.stall_value);
    EXPECT(dumped, "a dump asked for in the input file was written", "expected %s, saw none", (dir / "dump1-right.ppm").c_str());
    {   // (what a correct dump is: each eye's own picture, the left green and the right blue, filling the eye, and the red
        // quad 2 m ahead, 2 m wide, over it in the middle of both; the files are kept when a check fails)
        const Ppm l((dir / "dump1-left.ppm").string()), r((dir / "dump1-right.ppm").string());
        EXPECT(near(l.at(0.5f, 0.5f), 255, 255, 0), "the left eye's dump: the quad in its middle, yellow: the frame the dump was asked for",
               "expected 255,255,0 (red: another frame's), saw %d,%d,%d", RGB(l.at(0.5f, 0.5f)));
        EXPECT(near(l.at(0.05f, 0.05f), 0, 255, 0), "the left eye's dump: its own picture, green, round it",
               "expected 0,255,0 at its top left, saw %d,%d,%d", RGB(l.at(0.05f, 0.05f)));
        EXPECT(near(r.at(0.5f, 0.5f), 255, 255, 0), "the right eye's dump: the same yellow quad in its middle",
               "expected 255,255,0, saw %d,%d,%d", RGB(r.at(0.5f, 0.5f)));
        EXPECT(near(r.at(0.95f, 0.95f), 0, 0, 255), "the right eye's dump: its own picture, blue, round it",
               "expected 0,0,255 at its bottom right, saw %d,%d,%d", RGB(r.at(0.95f, 0.95f)));
        // (the sRGB glass, half clear, over the picture, blended in light: 0.5 x 0.5 = 0.25 red, 0.5 of the picture's
        // green or blue; as sRGB 137, 188. Read as its bytes it would be 164 red)
        EXPECT(std::abs(l.at(0.16f, 0.5f)[0] - 137) <= 3 && std::abs(l.at(0.16f, 0.5f)[1] - 188) <= 3,
               "the left eye's dump: the half-clear sRGB glass over its green, blended in light",
               "expected 137,188,0, saw %d,%d,%d", RGB(l.at(0.16f, 0.5f)));
        EXPECT(std::abs(r.at(0.16f, 0.5f)[0] - 137) <= 3 && std::abs(r.at(0.16f, 0.5f)[2] - 188) <= 3,
               "the right eye's dump: the same glass over its blue", "expected 137,0,188, saw %d,%d,%d", RGB(r.at(0.16f, 0.5f)));
    }

    XR(x_DestroySwapchain(quad.chain));
    XR(x_DestroySwapchain(glass.chain));
    XR(x_DestroySwapchain(eyes.chain));
    XR(x_DestroySession(s));
    XR(x_DestroyInstance(xi));
    vkDestroyFence(device, fence, nullptr);
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyDevice(device, nullptr);
    vkDestroyInstance(vi, nullptr);
    std::filesystem::remove_all(dir);
    std::puts("ok: the session, its swapchains and its stalls ended and destroyed with the device's work done");
    return 0;
}
