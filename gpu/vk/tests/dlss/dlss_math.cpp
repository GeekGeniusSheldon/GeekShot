// NVIDIA DLSS's camera math (gpu/vk/dlss_math.h): the jitter's Halton sequence, the reprojection that makes the motion
// vectors, the jitter taken off the motion and in DLSS's pixels, and which projections get it. The header is also built
// as C (dlss_math_c.c), as host/rx_backend.c includes it.
#include "check.h"
#include "gpu/vk/dlss_math.h"
#include "std_all.h"
namespace dm = mkwvk::dlss_math;
static bool near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }
static void mul(const float* a, const float* b, float* out) {   // (row major 4x4: out = a * b)
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            float v = 0;
            for (int k = 0; k < 4; k++) v += a[r * 4 + k] * b[k * 4 + c];
            out[r * 4 + c] = v;
        }
}
static void apply(const float* m, const float* v, float* out) {
    for (int r = 0; r < 4; r++) out[r] = m[r * 4] * v[0] + m[r * 4 + 1] * v[1] + m[r * 4 + 2] * v[2] + m[r * 4 + 3] * v[3];
}
/// The game's projection: 45 degrees high, 16:9, near 0.1, far 1000, depth -1 to 1 (w row 0 0 -1 0)
static void projection(float p[16]) {
    const float f = 2.41421f, a = 16.0f / 9.0f, n = 0.1f, fa = 1000.0f;
    const float q[16] = {f / a, 0, 0, 0, 0, f, 0, 0, 0, 0, -(fa + n) / (fa - n), -2 * fa * n / (fa - n), 0, 0, -1, 0};
    std::memcpy(p, q, sizeof q);
}
/// A camera as the game's: its projection after a view of yaw and a position (x, z; y 0, looking down -z at yaw 0), plus
/// a jitter
static void camera(float yaw, float x, float z, const float jitter[2], float out[16]) {
    float p[16];
    projection(p);
    p[2] += jitter[0] * -1.0f, p[6] += jitter[1] * -1.0f;   // (sead's offset: in the third column, times -w's -1)
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float v[16] = {c, 0, -s, -(c * x - s * z), 0, 1, 0, 0, s, 0, c, -(s * x + c * z), 0, 0, 0, 1};
    mul(p, v, out);
}
/// dlss_prep.comp's motion for a pixel at clip (x, y) and depth d: in render pixels (size w x h)
static void motion(const float reproject[16], float x, float y, float d, const float jitter[2], float w, float h, float out[2]) {
    const float clip[4] = {x, y, d, 1.0f};
    float before[4];
    apply(reproject, clip, before);
    const float then[2] = {before[0] / before[3], before[1] / before[3]};
    const float now[2] = {x - jitter[0], y - jitter[1]};
    out[0] = (then[0] - now[0]) * 0.5f * w, out[1] = (now[1] - then[1]) * 0.5f * h;
}

TEST_CASE("DLSS's camera math") {
    // the Halton sequence
    CHECK_MESSAGE((near(dlss_halton(1, 2), 0.5f) && near(dlss_halton(2, 2), 0.25f) && near(dlss_halton(3, 2), 0.75f) &&
                               near(dlss_halton(4, 2), 0.125f)), "halton base 2");
    CHECK_MESSAGE((near(dlss_halton(1, 3), 1 / 3.0f) && near(dlss_halton(2, 3), 2 / 3.0f) && near(dlss_halton(3, 3), 1 / 9.0f)), "halton base 3");
    CHECK_MESSAGE((dlss_halton(0, 2) == 0.0f), "halton of 0");
    for (int phases : {8, 16, 32, 64}) {
        float sum[2] = {0, 0};
        for (int i = 0; i < phases; i++) {
            float j[2];
            dlss_jitter_pixels((unsigned)i, phases, j);
            CHECK_MESSAGE((j[0] >= -0.5f && j[0] < 0.5f && j[1] >= -0.5f && j[1] < 0.5f), "jitter within the pixel");
            for (int k = 0; k < i; k++) {
                float o[2];
                dlss_jitter_pixels((unsigned)k, phases, o);
                CHECK_MESSAGE((!(near(o[0], j[0]) && near(o[1], j[1]))), "each phase its own offset");
            }
            sum[0] += j[0], sum[1] += j[1];
        }
        CHECK_MESSAGE((std::fabs(sum[0] / phases) < 0.07f && std::fabs(sum[1] / phases) < 0.07f), "jitter centred on the pixel");
        float a[2], b[2];
        dlss_jitter_pixels(3, phases, a), dlss_jitter_pixels(3 + phases, phases, b);
        CHECK_MESSAGE((a[0] == b[0] && a[1] == b[1]), "the sequence repeats");
    }
    {   // (the same as host/rx_backend.c's sequence before it moved here)
        for (int frame = 0; frame < 40; frame++) {
            const int i = frame % 16 + 1;
            float x = 0.0f, y = 0.0f, f = 0.5f;
            for (int k = i; k > 0; k /= 2, f *= 0.5f) x += f * (float)(k % 2);
            f = 1.0f / 3.0f;
            for (int k = i; k > 0; k /= 3, f /= 3.0f) y += f * (float)(k % 3);
            float j[2];
            dlss_jitter_pixels((unsigned)frame, 16, j);
            CHECK_MESSAGE((near(j[0], x - 0.5f) && near(j[1], y - 0.5f)), "the sequence as before");
        }
    }
    CHECK_MESSAGE(([] { float j[2]; dlss_jitter_pixels(5, 0, j); return near(j[0], 0.0f) && near(j[1], 1 / 3.0f - 0.5f); }()), "no phases is one");
    // the sequence's length: 8 x (output / render) squared, 8 to 64
    CHECK_MESSAGE((dlss_jitter_phases(2560, 1440, 2560, 1440) == 8), "DLAA: 8");
    CHECK_MESSAGE((dlss_jitter_phases(1707, 960, 2560, 1440) == 18), "Quality (2/3): 18");
    CHECK_MESSAGE((dlss_jitter_phases(1536, 864, 2048, 1152) == 14), "the game's 3/4: 14");
    CHECK_MESSAGE((dlss_jitter_phases(1280, 720, 2560, 1440) == 32), "Performance (1/2): 32");
    CHECK_MESSAGE((dlss_jitter_phases(683, 384, 2048, 1152) == 64), "Ultra Performance (1/3): 64 at most");
    CHECK_MESSAGE((dlss_jitter_phases(0, 0, 2048, 1152) == 8), "no size: 8");
    // the reprojection: previous * inverse(current)
    const float none[2] = {0, 0};
    float cur[16], prev[16], r[16];
    camera(0.3f, 1.0f, 2.0f, none, cur);
    CHECK_MESSAGE((dm::reprojection(cur, cur, r)), "same camera: identity");
    for (int i = 0; i < 16; i++) CHECK_MESSAGE((near(r[i], i % 5 == 0 ? 1.0f : 0.0f, 1e-4f)), "identity");
    camera(0.35f, 1.2f, 1.9f, none, prev);
    CHECK_MESSAGE((dm::reprojection(cur, prev, r)), "another camera");
    float back[16];
    mul(r, cur, back);
    for (int i = 0; i < 16; i++) CHECK_MESSAGE((near(back[i], prev[i], 1e-3f)), "reprojection * current = previous");
    const float singular[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    CHECK_MESSAGE((!dm::reprojection(singular, prev, r)), "a singular camera");
    // the jitter taken off: a jittered camera unjittered is the camera
    const float jit[2] = {0.0013f, -0.0021f};
    float jittered[16], plain[16];
    camera(0.3f, 1.0f, 2.0f, jit, jittered);
    camera(0.3f, 1.0f, 2.0f, none, plain);
    dm::unjitter(jittered, jit);
    for (int i = 0; i < 16; i++) CHECK_MESSAGE((near(jittered[i], plain[i], 1e-5f)), "unjitter");
    // the motion of a still camera with a different jitter each frame is none, anywhere on the screen
    {
        const float j0[2] = {-0.0009f, 0.0016f}, j1[2] = {0.0012f, -0.0004f};
        float c1[16], c0[16], m[16], mv[2];
        camera(0.3f, 1.0f, 2.0f, j1, c1);
        camera(0.3f, 1.0f, 2.0f, j0, c0);
        dm::unjitter(c0, j0);
        CHECK_MESSAGE((dm::reprojection(c1, c0, m)), "still camera");
        for (float x : {-0.9f, 0.0f, 0.7f})
            for (float y : {-0.5f, 0.3f})
                for (float d : {0.2f, 0.9f}) {
                    motion(m, x, y, d, j1, 1536, 864, mv);
                    CHECK_MESSAGE((near(mv[0], 0.0f, 1e-2f) && near(mv[1], 0.0f, 1e-2f)), "no motion from the jitter");
                }
    }
    // a camera that turns: the motion is the turn's, the same with or without jitter
    {
        const float j0[2] = {-0.0009f, 0.0016f}, j1[2] = {0.0012f, -0.0004f};
        float a1[16], a0[16], b1[16], b0[16], ma[16], mb[16], va[2], vb[2];
        camera(0.32f, 1.0f, 2.0f, j1, a1), camera(0.3f, 1.0f, 2.0f, j0, a0);
        camera(0.32f, 1.0f, 2.0f, none, b1), camera(0.3f, 1.0f, 2.0f, none, b0);
        dm::unjitter(a0, j0);
        CHECK_MESSAGE((dm::reprojection(a1, a0, ma) && dm::reprojection(b1, b0, mb)), "turning camera");
        // (the same point of the scene: on the jittered screen it is at the plain screen's place plus the jitter)
        float p[4] = {0.5f, 0.2f, -3.0f, 1.0f}, cb[4], ca[4];
        apply(b1, p, cb), apply(a1, p, ca);
        const float xb = cb[0] / cb[3], yb = cb[1] / cb[3], db = cb[2] / cb[3], xa = ca[0] / ca[3], ya = ca[1] / ca[3];
        motion(mb, xb, yb, db, none, 1536, 864, vb);
        motion(ma, xa, ya, db, j1, 1536, 864, va);
        CHECK_MESSAGE((std::fabs(vb[0]) > 1.0f && near(va[0], vb[0], 0.05f) && near(va[1], vb[1], 0.05f)), "the turn's motion");
    }
    // a camera cut (camera_cut): the frame before (yaw0 at x0, z0) saw less than half of this frame's picture (yaw at x, z;
    // forward is -(sin yaw, cos yaw)); seen: how many of the 75 points it saw
    {
        float p[16];
        projection(p);
        const auto cut = [&](float yaw0, float x0, float z0, float yaw, float x, float z, const float* jitter, int* seen) {
            float c[16], b[16], m[16];
            camera(yaw, x, z, jitter, c), camera(yaw0, x0, z0, none, b);
            return dm::reprojection(c, b, m) && dm::camera_cut(m, p, seen);
        };
        const float yaw = 0.3f, x = 1.0f, z = 2.0f, fx = -std::sin(yaw), fz = -std::cos(yaw);   // (f: forward)
        int seen = -1;
        CHECK_MESSAGE((!cut(yaw, x, z, yaw, x, z, none, &seen) && seen == 75), "a still camera: no cut, every point seen");
        CHECK_MESSAGE((!cut(yaw, x, z, yaw, x, z, jit, &seen) && seen == 75), "a still camera with a jitter: no cut");
        CHECK_MESSAGE((!cut(yaw, x, z, yaw + 0.01f, x + 0.1f * fx, z + 0.1f * fz, none, &seen)), "a walk (0.1 a frame, a small turn): no cut");
        CHECK_MESSAGE((!cut(yaw, x, z, yaw, x + 0.6f * fx, z + 0.6f * fz, none, &seen)), "the hookshot's pull (0.6 a frame): no cut");
        CHECK_MESSAGE((!cut(yaw, x, z, yaw, x + 0.3f * fz, z - 0.3f * fx, none, &seen)), "a sideways step (0.3): no cut");
        CHECK_MESSAGE((!cut(yaw, x, z, yaw + 0.5236f, x, z, none, &seen) && seen > 37), "a fast turn (30 degrees in a frame): no cut");
        CHECK_MESSAGE((!cut(yaw, x, z, yaw - 0.5236f, x, z, none, &seen)), "the same the other way");
        CHECK_MESSAGE((!cut(yaw, x, z, yaw + 0.7854f, x, z, none, &seen)), "a turn of 45 degrees in a frame: no cut");
        // (the camera's quick swing behind Link: in the game 25 to 36 points seen a frame, for several frames. Here an orbit
        // of 50 degrees in a frame around a point 4 metres ahead, the camera still facing it)
        {
            const float cx = x + 4 * fx, cz = z + 4 * fz, a = yaw + 0.8727f;   // (the point; the camera's yaw after)
            CHECK_MESSAGE((!cut(yaw, x, z, a, cx + 4 * std::sin(a), cz + 4 * std::cos(a), none, &seen) && seen >= 15), "the swing behind Link: no cut");
        }
        CHECK_MESSAGE((cut(yaw, x, z, yaw + 1.2217f, x, z, none, &seen) && seen < 15), "a turn of 70 degrees: a cut");
        CHECK_MESSAGE((cut(yaw, x, z, yaw + 1.5708f, x, z, none, &seen) && seen == 0), "a turn of 90 degrees: a cut");
        CHECK_MESSAGE((cut(yaw, x, z, yaw + 3.1416f, x, z, none, &seen) && seen == 0), "the reverse shot (180 degrees): a cut, nothing seen");
        CHECK_MESSAGE((!cut(yaw, x, z, yaw, x + 4 * fx, z + 4 * fz, none, &seen)), "4 metres forward: no cut (the far points still match)");
        CHECK_MESSAGE((cut(yaw, x, z, yaw, x + 10 * fx, z + 10 * fz, none, &seen)), "10 metres forward: a cut");
        CHECK_MESSAGE((cut(yaw, x, z, yaw, x - 10 * fx, z - 10 * fz, none, &seen)), "10 metres back: a cut");
        CHECK_MESSAGE((cut(yaw, x, z, -1.2f, x + 30.0f, z - 12.0f, jit, &seen)), "another place altogether: a cut");
        float m[16], c[16];
        camera(yaw + 3.1416f, x, z, none, c), camera(yaw, x, z, none, plain);
        const float ortho[16] = {0.0984f, 0, 0, 5.78f, 0, 0.1535f, 0, 0.31f, 0, 0, -0.11f, 10.66f, 0, 0, 0, 1};
        CHECK_MESSAGE((dm::reprojection(c, plain, m) && dm::camera_cut(m, p)), "the reverse shot's reprojection");
        CHECK_MESSAGE((!dm::camera_cut(m, ortho, &seen) && seen == 0), "not a perspective projection: no decision");
    }
    // the jitter as DLSS takes it: render pixels, y down
    float px[2];
    const float clip[2] = {2.0f / 1536, 2.0f / 864};
    dm::jitter_to_pixels(clip, 1536, 864, px);
    CHECK_MESSAGE((near(px[0], 1.0f) && near(px[1], -1.0f)), "jitter in pixels");
    // which projections get the jitter (the hook sites jitter.view*: the game's views' uniform buffers): the picture's perspective ones
    {
        const float f = 2.14451f, n = 0.1f;
        float scene[16] = {f / (16.0f / 9.0f), 0, 0, 0, 0, f, 0, 0, 0, 0, -1.00001f, -n, 0, 0, -1, 0};
        float out[2], expect[2];
        dlss_jitter_pixels(5, 8, expect);
        CHECK_MESSAGE((dlss_jitter_clip(scene, 0.0f, 5, 8, 3840, 2160, out) &&
                                            near(out[0], 2 * expect[0] / 3840) && near(out[1], 2 * expect[1] / 2160)), "the scene's projection");
        // (in the jitter's clip units: the picture moves by out * w / 2 pixels, what jitter_to_pixels gives back)
        dm::jitter_to_pixels(out, 3840, 2160, px);
        CHECK_MESSAGE((near(px[0], expect[0]) && near(px[1], -expect[1])), "a sub-pixel offset");
        CHECK_MESSAGE((!dlss_jitter_clip(scene, 0.0f, 5, 8, 0, 0, out)), "none while DLSS is not drawing");
        const float ortho[16] = {0.0984f, 0, 0, 5.78f, 0, 0.1535f, 0, 0.31f, 0, 0, -0.11f, 10.66f, 0, 0, 0, 1};
        CHECK_MESSAGE((!dlss_jitter_clip(ortho, 0.0f, 5, 8, 3840, 2160, out)), "not a shadow map's (orthographic)");
        float square[16];
        std::memcpy(square, scene, sizeof square);
        square[0] = f;   // (1:1: the per-character shadow projector, a portrait)
        CHECK_MESSAGE((!dlss_jitter_clip(square, 0.0f, 5, 8, 3840, 2160, out)), "not another ratio's");
        float wide[16];
        std::memcpy(wide, scene, sizeof wide);
        wide[0] = f / (21.0f / 9.0f);   // (an ultrawide window's: the hook sites wide.*Ratio give the picture's cameras its ratio)
        CHECK_MESSAGE((!dlss_jitter_clip(wide, 0.0f, 5, 8, 3840, 2160, out)), "not 21:9 on a 16:9 window");
        CHECK_MESSAGE((dlss_jitter_clip(wide, 21.0f / 9.0f, 5, 8, 5040, 2160, out)), "21:9 on a 21:9 window");
        CHECK_MESSAGE((dlss_jitter_clip(scene, 21.0f / 9.0f, 5, 8, 5040, 2160, out)), "16:9 still, on a 21:9 window");
    }
}
