// The ray tracing's view is the scene's camera, not a probe's drawn before it (vk_rt_mask.cpp mask_note_draw, cut): Market_Child's
// 128 x 128 probe took the view each frame and logged a "camera jumped" cut 40 times a second. Nothing under 320 x 180 is a scene.
#include "check.h"
#include "src_rules.h"
#include "std_all.h"
#include <regex>

using VkFormat = int;
using VkImageView = void*;
constexpr VkFormat VK_FORMAT_UNDEFINED = 0, VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122;
#define VK_NULL_HANDLE nullptr

namespace mkwvk {
struct Texture { int id; };
struct Program { uint64_t key = 0; };
struct DrawArgs {};
struct nvn_p_bind_buf { uint64_t addr = 0, size = 0; };
struct NvnState { nvn_p_bind_buf ubo[6][18]; };

static uint64_t g_frame = 0;
static std::map<uint64_t, std::vector<float>> g_blocks;   // (the game's camera blocks, by address)
static std::vector<std::string> g_log;
uint64_t texture_frame_no() { return g_frame; }
uint64_t texture_destroy_generation() { return 0; }
bool ub_read(uint64_t addr, void* dst, uint64_t n) {
    auto it = g_blocks.find(addr);
    if (it == g_blocks.end() || it->second.size() * 4 < n) return false;
    std::memcpy(dst, it->second.data(), n);
    return true;
}
void logf(const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    g_log.push_back(line);
}

namespace rt {
inline bool log_on() { return false; }
uint64_t history_epoch() { return 0; }
inline bool scene_color(VkFormat f) { return f == VK_FORMAT_B10G11R11_UFLOAT_PACK32; }
#include "cut/view_floor.inc"
;
#include "cut/view_struct.inc"
;
#include "cut/view_targets.inc"
;
namespace {
#include "cut/view_mask_state.inc"
    // (the pass's fields are not the view's)
};
State& st() {
    static State s;
    return s;
}
#include "cut/view_inverse.inc"
}  // namespace
const View& view() { return st().view; }
#include "cut/view_note.inc"
}  // namespace rt
}  // namespace mkwvk

using namespace mkwvk;
using namespace mkwvk::rt;

static int failed = 0;
#define EXPECT(c, ...) do { if (!(c)) { failed++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

// A camera block as the game's (vk_temporal.cpp's rule): the view 3 x 4 at 0, the view-projection at 0x30, the projection at
// 0x70 (its w row 0 0 -1 0 at 0xa0), the target's size at 0x120. The camera looks down -z from `eye`
static uint64_t camera(uint64_t addr, uint32_t w, uint32_t h, float ex, float ey, float ez) {
    std::vector<float> c(0x230 / 4, 0.0f);
    const float V[16] = {1, 0, 0, -ex, 0, 1, 0, -ey, 0, 0, 1, -ez, 0, 0, 0, 1};
    const float n = 0.1f, f = 1000.0f, t = 1.0f / std::tan(0.5f), a = (float)w / (float)h;
    const float P[16] = {t / a, 0, 0, 0, 0, t, 0, 0, 0, 0, (f + n) / (n - f), 2 * f * n / (n - f), 0, 0, -1, 0};
    for (int i = 0; i < 12; i++) c[i] = V[i];
    for (int r = 0; r < 4; r++)
        for (int col = 0; col < 4; col++) {
            float s = 0;
            for (int i = 0; i < 4; i++) s += P[r * 4 + i] * V[i * 4 + col];
            c[0x30 / 4 + r * 4 + col] = s;
        }
    for (int i = 0; i < 16; i++) c[0x70 / 4 + i] = P[i];
    c[0x120 / 4] = (float)w, c[0x124 / 4] = (float)h;
    g_blocks[addr] = c;
    return addr;
}

static Texture colour{1}, depth{2};
static void draw(uint64_t key, uint32_t w, uint32_t h, uint64_t block) {
    NvnState s{};
    s.ubo[0][0].addr = block, s.ubo[0][0].size = 0x230;
    Program p;
    p.key = key;
    DrawArgs d;
    DrawTargets at{};
    at.n = 1, at.color[0] = &colour, at.color_format[0] = VK_FORMAT_B10G11R11_UFLOAT_PACK32, at.depth = &depth;
    at.width = w, at.height = h;
    mask_note_draw(s, p, d, at);
}
static bool eye_is(const float* e, float x, float y, float z) {
    return std::fabs(e[0] - x) < 0.01f && std::fabs(e[1] - y) < 0.01f && std::fabs(e[2] - z) < 0.01f;
}
static int cuts_logged() {
    int n = 0;
    for (const std::string& l : g_log) n += l.find("vk: rt: a cut") != std::string::npos;
    return n;
}

TEST_CASE("the view stays the scene's when a probe or a second camera draws first; one cut logged a jump") {
    const float EX = -1.74f, EY = 103.81f, EZ = 67.79f;     // (the Market's scene camera)
    const float PX = -1.74f, PY = 103.48f, PZ = 64.00f;     // (its probe's, at the player)
    const uint64_t scene = camera(0x1000, 1280, 720, EX, EY, EZ), probe = camera(0x2000, 128, 128, PX, PY, PZ);
    for (g_frame = 1; g_frame <= 3; g_frame++) draw(0xa, 1280, 720, scene);
    const uint64_t epoch = view().cut_epoch;
    const int before = cuts_logged();
    EXPECT(view().valid && view().width == 1280 && eye_is(view().eye, EX, EY, EZ), "the scene's view is not taken");
    for (g_frame = 4; g_frame <= 9; g_frame++) {
        draw(0xb, 128, 128, probe);   // (the probe first, as in the Market)
        EXPECT(view().width == 1280 && eye_is(view().eye, EX, EY, EZ),
              "frame %llu: after the 128 x 128 probe's draw the view is %ux%u at %.2f %.2f %.2f, not the scene's",
              (unsigned long long)g_frame, view().width, view().height, view().eye[0], view().eye[1], view().eye[2]);
        EXPECT(view().cut_epoch == epoch, "frame %llu: the probe's draw moved the cut count %llu -> %llu",
              (unsigned long long)g_frame, (unsigned long long)epoch, (unsigned long long)view().cut_epoch);
        draw(0xa, 1280, 720, scene);
        EXPECT(view().width == 1280 && view().frame == g_frame && view().cut_epoch == epoch,
              "frame %llu: the scene's draw did not leave its own view and no cut", (unsigned long long)g_frame);
    }
    g_frame = 10;
    draw(0xa, 1280, 720, scene);
    EXPECT(cuts_logged() == before, "the probe's frames logged %d cuts (none were)", cuts_logged() - before);
    const size_t mark = g_log.size();

    // (a real jump: 10 m in a frame. One cut, counted at once, logged once for frame 11 by the next frame's start)
    const uint64_t far = camera(0x3000, 1280, 720, EX + 10.0f, EY, EZ);
    g_frame = 11;
    draw(0xa, 1280, 720, far);
    EXPECT(view().cut_epoch == epoch + 1, "a 10 m jump was not a cut at once (count %llu, was %llu)",
          (unsigned long long)view().cut_epoch, (unsigned long long)epoch);
    for (g_frame = 12; g_frame <= 13; g_frame++) draw(0xa, 1280, 720, far);
    EXPECT(view().cut_epoch == epoch + 1, "the cut count moved again after the jump");
    {
        int n = 0, at11 = 0;
        for (size_t i = mark; i < g_log.size(); i++)
            if (g_log[i].find("vk: rt: a cut") != std::string::npos) n++, at11 += g_log[i].find("(frame 11)") != std::string::npos;
        EXPECT(n == 1 && at11 == 1, "the jump was logged %d times (%d for frame 11), not once for frame 11", n, at11);
    }

    // (a larger second camera, 640 x 360, over the floor, before the scene: the frame still ends on the scene's, no cut)
    const uint64_t half = camera(0x4000, 640, 360, EX + 10.0f, EY + 5.0f, EZ);
    const uint64_t e2 = view().cut_epoch;
    const int logged = cuts_logged();
    for (g_frame = 14; g_frame <= 17; g_frame++) {
        draw(0xc, 640, 360, half);
        draw(0xa, 1280, 720, far);
        EXPECT(view().cut_epoch == e2 && view().width == 1280, "frame %llu: a 640 x 360 camera before the scene left a cut",
              (unsigned long long)g_frame);
    }
    g_frame = 18;
    draw(0xa, 1280, 720, far);
    EXPECT(cuts_logged() == logged, "a 640 x 360 camera drawn before the scene logged %d cuts (the frames ended on none)",
          cuts_logged() - logged);

    // (the lowest dynamic resolution: 1280 x 720 at a third is still a scene)
    const uint64_t low = camera(0x5000, 427, 240, EX + 10.0f, EY, EZ);
    for (g_frame = 19; g_frame <= 20; g_frame++) draw(0xa, 427, 240, low);
    EXPECT(view().width == 427 && view().frame == 20, "a 427 x 240 scene (720p at a third) is not the view");

    CHECK(failed == 0);
    CHECK(std::regex_search(read_repo_file("gpu/vk/vk_rt_scene.cpp"), std::regex(R"(area < kSceneMinArea\b)")));
}
