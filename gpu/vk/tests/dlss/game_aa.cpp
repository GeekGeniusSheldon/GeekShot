// While NVIDIA DLSS draws, the game's own anti-aliasing is left out (vk_draw.cpp game_aa_left_out, cut): its weights
// dispatch replaced by a clear, the edges always run; nothing left out when DLSS did not draw, for another program, with
// RX_VK_DLSS_GAME_AA=1 or another image. The Anti-aliasing row's Off leaves it out whatever draws. What "DLSS draws"
// means (vk_temporal.cpp dlss_drew_upscale), and the row's declaration. The switch is read once: a process a case.
#include "std_all.h"
#include "self_run.h"
#include <filesystem>
#undef NDEBUG
#include <cassert>
#include "gpu/vk/compat/longshot_env.h"
using VkCommandBuffer = int;
using VkImage = int;
using VkImageViewType = int;
constexpr int VK_IMAGE_VIEW_TYPE_2D = 1, VK_FORMAT_UNDEFINED = 0, VK_FORMAT_R8G8B8A8_UNORM = 37,
              VK_IMAGE_ASPECT_COLOR_BIT = 1, VK_IMAGE_LAYOUT_GENERAL = 1;
struct VkClearColorValue { float float32[4]; };
struct VkImageSubresourceRange { int aspectMask; uint32_t baseMipLevel, levelCount, baseArrayLayer, layerCount; };
struct NvnState {};
struct ImageDescriptor { int format = 0; };
struct Stage { struct { std::vector<ImageDescriptor> image_descriptors{ImageDescriptor{}}; } info; };
struct Program { uint64_t key = 0; std::vector<Stage> stages{Stage{}}; };
struct Texture { VkImage image = 7; int aspect = 1, format = VK_FORMAT_R8G8B8A8_UNORM; } weights;
enum class ViewUse { Sample, Storage };
bool drawing = true, have_texture = true;
std::vector<std::string> events;
bool temporal_dlss_drawing() { return drawing; }
struct LsSettings { int32_t game_aa = 0; } snapshot;   // (the Anti-aliasing row: 0 the game's own, 1 Off)
const LsSettings& settings_now() { return snapshot; }
uint32_t handle_of(const NvnState&, const Stage&, const ImageDescriptor&, int) { return 3; }
int image_format(int f) { return f; }
void texture_view_of(uint32_t, int, ViewUse use, int, Texture** out, uint32_t* level) {
    assert(use == ViewUse::Storage);
    if (have_texture) *out = &weights, *level = 0;
}
void end_pass(VkCommandBuffer) { events.push_back("end"); }
void full_barrier(VkCommandBuffer) { events.push_back("barrier"); }
void vkCmdClearColorImage(VkCommandBuffer, VkImage i, int layout, const VkClearColorValue* c, uint32_t n,
                          const VkImageSubresourceRange* r) {
    assert(i == 7 && layout == VK_IMAGE_LAYOUT_GENERAL && n == 1 && r->baseMipLevel == 0 && r->levelCount == 1);
    for (float v : c->float32) assert(v == 0.0f);
    events.push_back("clear");
}
void texture_written(Texture* t) { assert(t == &weights); events.push_back("written"); }
void logf(const char*, ...) {}
#include "cut/dlss_game_aa_left_out.inc"
static int run_case(const char* name) {
    const std::string mode = name;
    Program edges, blend_weights, blend, other;
    edges.key = 0x26fe0c70ab9fc547ull, blend_weights.key = 0x685adb41edc19de7ull;
    blend.key = 0x6637ac1d052d22d4ull, other.key = 0x9dc98871eb7fc101ull;
    NvnState s;
    auto left = [&](const Program& p) { return game_aa_left_out(1, s, p); };
    assert(!left(blend) && !left(other) && events.empty());
    if (mode == "kept") {
        assert(!left(edges) && !left(blend_weights) && events.empty());
        snapshot.game_aa = 1;   // (the row's Off over the switch)
        assert(!left(edges) && left(blend_weights) && !events.empty());
    } else if (mode == "on") {
        drawing = false, snapshot.game_aa = 1;   // (the row's Off: whatever draws the upscale)
        assert(!left(edges) && events.empty() && left(blend_weights));
        const std::vector<std::string> off = {"end", "barrier", "clear", "barrier", "written"};
        assert(events == off);
        events.clear();
        assert(!left(blend) && !left(other) && events.empty());
        snapshot.game_aa = 0;   // (back at once)
        drawing = false;
        assert(!left(edges) && !left(blend_weights) && events.empty());   // (DLSS not drawing: the game's pass runs)
        drawing = true;
        assert(!left(edges) && events.empty());   // (the edges always: a weights dispatch not replaced reads them)
        assert(left(blend_weights));
        const std::vector<std::string> want = {"end", "barrier", "clear", "barrier", "written"};
        assert(events == want);
        events.clear();
        weights.format = 99;
        assert(!left(blend_weights) && events.empty());   // (another image: the pass runs)
        weights.format = VK_FORMAT_R8G8B8A8_UNORM, have_texture = false;
        assert(!left(blend_weights) && events.empty());
    }
    printf("PASS: %s\n", mode.c_str());
    return 0;
}

TEST_CASE("the game's anti-aliasing under DLSS, by RX_VK_DLSS_GAME_AA") {
    const char* runs[][2] = {{"on", nullptr}, {"on", "0"}, {"kept", "1"}};
    for (auto& r : runs) {
        CAPTURE(r[0]);
        CAPTURE((r[1] ? r[1] : "(unset)"));
        ScopedEnv sw("RX_VK_DLSS_GAME_AA", r[1]);
        const SelfRun got = run_self(r[0]);
        CHECK(got.status == 0);
        CHECK(got.out.find(std::string("PASS: ") + r[0]) != std::string::npos);
    }
}
LS_SELF_MAIN(run_case)
