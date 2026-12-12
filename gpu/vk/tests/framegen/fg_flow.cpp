// gpu/vk/shaders/fg_flow.comp (frame generation's optical flow) compiled as C++ over a 64-invocation workgroup with real
// shared memory and barriers, at RADIUS 1..16 on synthetic pictures: 0-ULP the scalar search's vectors, every lane at
// every barrier, no fetch or store out of bounds, fetches within the LDS tile budget, and the exact SAD early-out working.
// (A failure prints why and exits 1.)
#include "check.h"
#include "std_all.h"
#include <condition_variable>
#include <tuple>
namespace glsl {
struct uvec2 { uint32_t x = 0, y = 0; };
struct uvec3 {
    uint32_t x = 0, y = 0, z = 0;
    uvec2 xy{};
    void set(uint32_t a, uint32_t b, uint32_t c = 0) { x = a; y = b; z = c; xy = {a, b}; }
};
struct ivec2 {
    int x = 0, y = 0;
    ivec2() = default;
    explicit ivec2(int v) : x(v), y(v) {}
    ivec2(int a, int b) : x(a), y(b) {}
    explicit ivec2(uvec2 v) : x((int)v.x), y((int)v.y) {}
};
struct bvec2 { bool x = false, y = false; };
struct vec2 {
    float x = 0.0f, y = 0.0f;
    vec2() = default;
    vec2(float a, float b) : x(a), y(b) {}
    explicit vec2(ivec2 v) : x((float)v.x), y((float)v.y) {}
};
struct vec4 {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
    vec4() = default;
    vec4(float x, float y, float z, float w) : r(x), g(y), b(z), a(w) {}
    vec4(vec2 xy, float z, float w) : r(xy.x), g(xy.y), b(z), a(w) {}
};
inline ivec2 operator+(ivec2 a, ivec2 b) { return {a.x + b.x, a.y + b.y}; }
inline ivec2 operator-(ivec2 a, ivec2 b) { return {a.x - b.x, a.y - b.y}; }
inline ivec2 operator+(ivec2 a, int b) { return {a.x + b, a.y + b}; }
inline ivec2 operator-(ivec2 a, int b) { return {a.x - b, a.y - b}; }
inline ivec2 operator*(ivec2 a, int b) { return {a.x * b, a.y * b}; }
inline vec2 operator*(vec2 a, float b) { return {a.x * b, a.y * b}; }
inline bvec2 greaterThanEqual(ivec2 a, ivec2 b) { return {a.x >= b.x, a.y >= b.y}; }
inline bool any(bvec2 b) { return b.x || b.y; }
inline int abs(int x) { return x < 0 ? -x : x; }
[[maybe_unused]] inline thread_local uvec3 gl_WorkGroupID;
[[maybe_unused]] inline thread_local uvec3 gl_LocalInvocationID;
[[maybe_unused]] inline thread_local uvec3 gl_GlobalInvocationID;
[[maybe_unused]] inline thread_local uint32_t gl_LocalInvocationIndex = 0;
inline thread_local uint64_t tl_sad_ops = 0;
inline thread_local uint64_t tl_fetches = 0;
inline thread_local uint64_t tl_undefined = 0;
inline float abs(float x) {
    tl_sad_ops++;
    return std::fabs(x);
}
inline ivec2 clamp(ivec2 v, ivec2 lo, ivec2 hi) {
    if (lo.x > hi.x || lo.y > hi.y) tl_undefined++;
    return {std::min(std::max(v.x, lo.x), hi.x), std::min(std::max(v.y, lo.y), hi.y)};
}
struct LumaImg {
    int w = 0, h = 0;
    std::vector<float> px;
    float at(int x, int y) const { return px[(size_t)y * (size_t)w + (size_t)x]; }
};
struct sampler2D { const LumaImg* img = nullptr; };
struct image2D {
    int w = 0, h = 0;
    std::vector<vec4> px;
    std::vector<int> stores;
};
inline ivec2 textureSize(const sampler2D& s, int lod) {
    if (lod != 0) tl_undefined++;
    return {s.img->w, s.img->h};
}
inline vec4 texelFetch(const sampler2D& s, ivec2 p, int lod) {
    tl_fetches++;
    if (lod != 0 || p.x < 0 || p.y < 0 || p.x >= s.img->w || p.y >= s.img->h) {
        tl_undefined++;
        return {};
    }
    return {s.img->at(p.x, p.y), 0.0f, 0.0f, 1.0f};
}
inline ivec2 imageSize(const image2D& i) { return {i.w, i.h}; }
inline void imageStore(image2D& i, ivec2 g, vec4 v) {
    if (g.x < 0 || g.y < 0 || g.x >= i.w || g.y >= i.h) {
        tl_undefined++;
        return;
    }
    const size_t idx = (size_t)g.y * (size_t)i.w + (size_t)g.x;
    i.px[idx] = v;
    i.stores[idx]++;
}
// 64-thread workgroup pool with real barrier() and divergent-barrier detection.
struct WorkgroupPool {
    static constexpr int N = 64;
    std::mutex mu;
    std::condition_variable cv_work, cv_bar, cv_done;
    std::vector<std::thread> workers;
    void (*fn)() = nullptr;
    int wg_x = 0, wg_y = 0, local_x = 8;
    int job_gen = 0;
    int active_finished = 0;
    int bar_arrived = 0, bar_exited = 0, bar_gen = 0;
    bool divergent_barrier = false;
    bool stop = false;
    std::atomic<uint64_t> total_fetches{0}, total_sad_ops{0}, total_undefined{0};
    WorkgroupPool() {
        workers.reserve(N);
        for (int idx = 0; idx < N; idx++) {
            workers.emplace_back([this, idx] { worker(idx); });
        }
    }
    ~WorkgroupPool() {
        {
            std::lock_guard<std::mutex> lk(mu);
            stop = true;
            job_gen++;
        }
        cv_work.notify_all();
        for (auto& t : workers) t.join();
    }
    void barrier_wait() {
        std::unique_lock<std::mutex> lk(mu);
        const int gen = bar_gen;
        bar_arrived++;
        if (bar_arrived + bar_exited == N) {
            if (bar_exited > 0) divergent_barrier = true;
            bar_arrived = 0;
            bar_gen++;
            cv_bar.notify_all();
        } else {
            cv_bar.wait(lk, [&] { return bar_gen != gen; });
        }
    }
    void worker(int idx) {
        int seen_gen = 0;
        for (;;) {
            void (*run)() = nullptr;
            int wx = 0, wy = 0, lx = 8;
            {
                std::unique_lock<std::mutex> lk(mu);
                cv_work.wait(lk, [&] { return job_gen != seen_gen; });
                seen_gen = job_gen;
                if (stop) return;
                run = fn;
                wx = wg_x;
                wy = wg_y;
                lx = local_x;
            }
            const uint32_t lid_x = (uint32_t)(idx % lx);
            const uint32_t lid_y = (uint32_t)(idx / lx);
            gl_WorkGroupID.set((uint32_t)wx, (uint32_t)wy, 0);
            gl_LocalInvocationID.set(lid_x, lid_y, 0);
            gl_GlobalInvocationID.set((uint32_t)(wx * lx) + lid_x, (uint32_t)(wy * (N / lx)) + lid_y, 0);
            gl_LocalInvocationIndex = (uint32_t)idx;
            tl_sad_ops = 0;
            tl_fetches = 0;
            tl_undefined = 0;
            run();
            total_fetches.fetch_add(tl_fetches, std::memory_order_relaxed);
            total_sad_ops.fetch_add(tl_sad_ops, std::memory_order_relaxed);
            total_undefined.fetch_add(tl_undefined, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lk(mu);
                bar_exited++;
                if (bar_arrived > 0 && bar_arrived + bar_exited == N) {
                    divergent_barrier = true;
                    bar_arrived = 0;
                    bar_gen++;
                    cv_bar.notify_all();
                }
                active_finished++;
                if (active_finished == N) cv_done.notify_one();
            }
        }
    }
    void run_group(void (*f)(), int wx, int wy, int lx) {
        std::unique_lock<std::mutex> lk(mu);
        fn = f;
        wg_x = wx;
        wg_y = wy;
        local_x = lx;
        active_finished = 0;
        bar_arrived = 0;
        bar_exited = 0;
        job_gen++;
        cv_work.notify_all();
        cv_done.wait(lk, [&] { return active_finished == N; });
    }
};
inline WorkgroupPool* g_pool = nullptr;
inline void barrier() { g_pool->barrier_wait(); }
template <int RADIUS>
struct Shader {
#include "cut/fg_flow_shader.inc"
};
}   // namespace glsl
using glsl::LumaImg;
using glsl::Shader;
using glsl::WorkgroupPool;
using glsl::g_pool;
using glsl::vec4;
static vec4 baseline_pixel(const LumaImg& a, const LumaImg& b, int gx, int gy, int radius) {
    const int lmx = a.w - 1, lmy = a.h - 1;
    const int cx = gx * 4 + 2, cy = gy * 4 + 2;
    float pa[64];
    for (int i = 0; i < 64; i++) {
        const int x = std::min(std::max(cx + (i % 8 - 4), 0), lmx);
        const int y = std::min(std::max(cy + (i / 8 - 4), 0), lmy);
        pa[i] = a.at(x, y);
    }
    float best = 1e9f;
    int bvx = 0, bvy = 0;
    for (int dy = -radius; dy <= radius; dy++)
        for (int dx = -radius; dx <= radius; dx++) {
            float sad = 0.0f;
            for (int i = 0; i < 64; i++) {
                const int x = std::min(std::max(cx + (i % 8 - 4 + dx), 0), lmx);
                const int y = std::min(std::max(cy + (i / 8 - 4 + dy), 0), lmy);
                sad += std::fabs(pa[i] - b.at(x, y));
            }
            const float cost = sad + 0.12f * (float)(std::abs(dx) + std::abs(dy)) + (dx != 0 || dy != 0 ? 0.6f : 0.0f);
            if (cost < best) best = cost, bvx = dx, bvy = dy;
        }
    return {(float)bvx * 4.0f, (float)bvy * 4.0f, best / 64.0f, 1.0f};
}
static bool bits_equal(const vec4& a, const vec4& b) {
    return std::memcmp(&a, &b, sizeof(vec4)) == 0;
}
static uint32_t lcg(uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    return s;
}
static LumaImg make_gradient(int w, int h, int shift_x, int shift_y) {
    LumaImg img{w, h, std::vector<float>((size_t)w * (size_t)h)};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const float u = (float)(x - shift_x) * 0.07f;
            const float v = (float)(y - shift_y) * 0.11f;
            img.px[(size_t)y * (size_t)w + (size_t)x] = 0.5f + 0.35f * std::sin(u) * std::cos(v) + 0.15f * std::sin(u * 2.3f + v * 1.7f);
        }
    return img;
}
static LumaImg make_edges(int w, int h, int shift_x, int shift_y) {
    LumaImg img{w, h, std::vector<float>((size_t)w * (size_t)h)};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int sx = x - shift_x, sy = y - shift_y;
            const bool box = (sx >= w / 4 && sx < 3 * w / 4 && sy >= h / 4 && sy < 3 * h / 4);
            const bool stripe = ((sx + sy) & 7) < 3;
            img.px[(size_t)y * (size_t)w + (size_t)x] = box ? (stripe ? 1.25f : 0.10f) : (stripe ? 0.85f : 0.0f);
        }
    return img;
}
static LumaImg make_flat(int w, int h, float val) {
    return LumaImg{w, h, std::vector<float>((size_t)w * (size_t)h, val)};
}

// Periodic checkerboard: multiple (dx, dy) offsets produce bit-identical SAD and equal |dx|+|dy|, testing tie-breaking order.
static LumaImg make_periodic_ties(int w, int h) {
    LumaImg img{w, h, std::vector<float>((size_t)w * (size_t)h)};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            img.px[(size_t)y * (size_t)w + (size_t)x] = (((x & 3) < 2) ^ ((y & 3) < 2)) ? 1.0f : 0.0f;
    return img;
}
static LumaImg make_random(int w, int h, uint32_t seed) {
    LumaImg img{w, h, std::vector<float>((size_t)w * (size_t)h)};
    for (float& v : img.px) {
        const uint32_t r = lcg(seed) >> 8;
        v = ((float)r / 16777216.0f) * 1.6f - 0.1f;   // (includes negative and >1.0 HDR-like luma)
    }
    return img;
}
struct Stats {
    uint64_t fetches = 0, sad_ops = 0, groups = 0, active = 0;
};
template <int RADIUS>
static Stats run_case(const char* name, const LumaImg& a, const LumaImg& b, int fw, int fh) {
    static_assert(Shader<RADIUS>::kLocalX == 8 && Shader<RADIUS>::kLocalY == 8, "fg_flow.comp must stay 8x8");
    Shader<RADIUS>::la.img = &a;
    Shader<RADIUS>::lb.img = &b;
    Shader<RADIUS>::flow.w = fw;
    Shader<RADIUS>::flow.h = fh;
    Shader<RADIUS>::flow.px.assign((size_t)fw * (size_t)fh, vec4(-999.0f, -999.0f, -999.0f, -999.0f));
    Shader<RADIUS>::flow.stores.assign((size_t)fw * (size_t)fh, 0);
    g_pool->divergent_barrier = false;
    g_pool->total_fetches = 0;
    g_pool->total_sad_ops = 0;
    g_pool->total_undefined = 0;
    const int gx_groups = (fw + 7) / 8;
    const int gy_groups = (fh + 7) / 8;
    for (int wy = 0; wy < gy_groups; wy++)
        for (int wx = 0; wx < gx_groups; wx++)
            g_pool->run_group(&Shader<RADIUS>::shader_main, wx, wy, Shader<RADIUS>::kLocalX);
    if (g_pool->divergent_barrier) {
        std::fprintf(stderr, "FAIL: %s (R=%d, %dx%d): divergent barrier (invocation returned before barrier())\n",
                     name, RADIUS, fw, fh);
        std::exit(1);
    }
    if (g_pool->total_undefined.load() != 0) {
        std::fprintf(stderr, "FAIL: %s (R=%d, %dx%d): %llu undefined GLSL ops (OOB fetch/store or invalid clamp)\n",
                     name, RADIUS, fw, fh, (unsigned long long)g_pool->total_undefined.load());
        std::exit(1);
    }
    for (int y = 0; y < fh; y++) {
        for (int x = 0; x < fw; x++) {
            const size_t idx = (size_t)y * (size_t)fw + (size_t)x;
            if (Shader<RADIUS>::flow.stores[idx] != 1) {
                std::fprintf(stderr, "FAIL: %s (R=%d): pixel (%d,%d) stored %d times, want 1\n",
                             name, RADIUS, x, y, Shader<RADIUS>::flow.stores[idx]);
                std::exit(1);
            }
            const vec4 got = Shader<RADIUS>::flow.px[idx];
            const vec4 want = baseline_pixel(a, b, x, y, RADIUS);
            if (!bits_equal(got, want)) {
                uint32_t gbits[4], wbits[4];
                std::memcpy(gbits, &got, 16);
                std::memcpy(wbits, &want, 16);
                std::fprintf(stderr, "FAIL: %s (R=%d) pixel (%d,%d) 0-ULP mismatch:\n"
                             "  got  = (%.9g, %.9g, %.9g, %.9g) [%08x %08x %08x %08x]\n"
                             "  want = (%.9g, %.9g, %.9g, %.9g) [%08x %08x %08x %08x]\n",
                             name, RADIUS, x, y,
                             got.r, got.g, got.b, got.a, gbits[0], gbits[1], gbits[2], gbits[3],
                             want.r, want.g, want.b, want.a, wbits[0], wbits[1], wbits[2], wbits[3]);
                std::exit(1);
            }
        }
    }
    const uint64_t groups = (uint64_t)gx_groups * (uint64_t)gy_groups;
    const uint64_t tile_budget = 36ull * 36ull + (uint64_t)(36 + 2 * RADIUS) * (uint64_t)(36 + 2 * RADIUS);
    const uint64_t fetches = g_pool->total_fetches.load();
    if (fetches > groups * tile_budget) {
        std::fprintf(stderr, "FAIL: %s (R=%d): texelFetch count %llu exceeds LDS tile budget %llu (%llu/wg vs max %llu/wg)\n",
                     name, RADIUS, (unsigned long long)fetches, (unsigned long long)(groups * tile_budget),
                     (unsigned long long)(fetches / groups), (unsigned long long)tile_budget);
        std::exit(1);
    }
    return Stats{fetches, g_pool->total_sad_ops.load(), groups, (uint64_t)fw * (uint64_t)fh};
}
template <int RADIUS>
static void test_radius() {
    // Tiny clamped border, odd non-multiple-of-8 flow, odd non-multiple-of-4 luma, and multi-workgroup cases.
    run_case<RADIUS>("tiny-1x1", make_edges(4, 4, 0, 0), make_edges(4, 4, 1, -1), 1, 1);
    run_case<RADIUS>("border-3x3", make_gradient(12, 12, 0, 0), make_gradient(12, 12, -2, 3), 3, 3);
    run_case<RADIUS>("odd-luma-8x5", make_random(35, 23, 101 + RADIUS), make_random(35, 23, 202 + RADIUS), 8, 5);
    run_case<RADIUS>("flat-13x9", make_flat(52, 36, 0.42f), make_flat(52, 36, 0.42f), 13, 9);
    run_case<RADIUS>("ties-13x9", make_periodic_ties(52, 36), make_periodic_ties(52, 36), 13, 9);
    const int sx = std::min(3, RADIUS), sy = -std::min(2, RADIUS);
    const Stats s_grad = run_case<RADIUS>("grad-17x11", make_gradient(68, 44, 0, 0), make_gradient(68, 44, sx, sy), 17, 11);
    const Stats s_edge = run_case<RADIUS>("edges-16x16", make_edges(64, 64, 0, 0), make_edges(64, 64, -sx, -sy), 16, 16);
    const Stats s_rand = run_case<RADIUS>("rand-16x16", make_random(64, 64, 777 + RADIUS), make_random(64, 64, 888 + RADIUS), 16, 16);
    // Exact SAD early-out must cut inner-loop SAD work significantly on correlated motion and still fire on pure noise.
    if (RADIUS >= 4) {
        const uint64_t cands = (uint64_t)(2 * RADIUS + 1) * (uint64_t)(2 * RADIUS + 1);
        for (const auto& [label, st, max_pct] : {std::tuple{"grad-17x11", s_grad, 65ull},
                                                 std::tuple{"edges-16x16", s_edge, 65ull},
                                                 std::tuple{"rand-16x16", s_rand, 98ull}}) {
            const uint64_t brute = st.active * cands * 64ull;
            if (st.sad_ops * 100ull >= brute * max_pct) {
                std::fprintf(stderr, "FAIL: %s (R=%d): SAD early-out ineffective (%llu ops vs %llu brute-force, %.1f%% >= %llu%%)\n",
                             label, RADIUS, (unsigned long long)st.sad_ops, (unsigned long long)brute,
                             100.0 * (double)st.sad_ops / (double)brute, (unsigned long long)max_pct);
                std::exit(1);
            }
        }
    }
    const uint64_t brute_e = s_edge.active * (uint64_t)(2 * RADIUS + 1) * (uint64_t)(2 * RADIUS + 1) * 64ull;
    std::printf("PASS: R=%2d 0-ULP bit-exact across 8 scenes; fetches/wg=%llu; edges early-out=%.1f%% of brute-force\n",
                RADIUS, (unsigned long long)(s_edge.fetches / s_edge.groups),
                100.0 * (double)s_edge.sad_ops / (double)brute_e);
}

TEST_CASE("fg_flow.comp's tiled block matching is the scalar search's, bit for bit, in its fetch budget") {
    WorkgroupPool pool;
    g_pool = &pool;
    SUBCASE("RADIUS 1") { test_radius<1>(); }
    SUBCASE("RADIUS 4") { test_radius<4>(); }
    SUBCASE("RADIUS 8") { test_radius<8>(); }
    SUBCASE("RADIUS 12") { test_radius<12>(); }
    SUBCASE("RADIUS 16") { test_radius<16>(); }
    g_pool = nullptr;
}
