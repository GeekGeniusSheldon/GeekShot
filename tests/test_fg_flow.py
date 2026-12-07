"""Built-in frame generation optical flow (gpu/vk/shaders/fg_flow.comp): LDS-tiled block matching and exact SAD early-out.

Compiles the real fg_flow.comp as C++20 over a 64-invocation workgroup harness (with real workgroup shared memory and
barrier divergence detection) and runs it across RADIUS = 1, 4, 8, 12, 16 on synthetic textures (shifted gradients,
sharp edges, flat regions, periodic tie-breaking patterns, high-frequency random luma, and clamped border / odd sizes).
Checks:
  - 0-ULP bit-exact vec4 output equivalence against the baseline scalar algorithm (same loop order, float order, and
    tie-breaking);
  - every workgroup thread reaches barrier() uniformly (even out-of-bounds lanes), zero invalid clamp/texelFetch/store;
  - LDS tiling keeps texelFetch calls per 8x8 workgroup within the (36x36 + (36+2*R)^2) tile budget;
  - exact SAD early-out cuts inner-loop SAD evaluations well below the brute-force (2*R+1)^2 * 64 count;
  - glslang compiles fg_flow.comp to Vulkan 1.2 SPIR-V (twice to the same bytes), recipes.toml keeps its entry, and the
    emitted SPIR-V uses Workgroup shared memory (<= 16 KB at RADIUS=8, <= 32 KB at RADIUS=16) + OpControlBarrier,
    preserves SpecId 0 (RADIUS), and drops the Function-scope pa[64] register array.

python -I -B tests/test_fg_flow.py [--cxx g++] [--glslang glslangValidator] [--spirv-val spirv-val]
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compiler_command import parse_compiler  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--glslang", "{glslang}"]

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "gpu" / "vk" / "shaders"

FLOAT_LITERAL = re.compile(r"(?<![\w.])(\d+\.\d*(?:[eE][+-]?\d+)?|\.\d+(?:[eE][+-]?\d+)?|\d+[eE][+-]?\d+)(?![\w.])")

HARNESS_HEAD = r'''
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <tuple>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)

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
@SHADER_BODY@
};
}   // namespace glsl
using glsl::LumaImg;
using glsl::Shader;
using glsl::WorkgroupPool;
using glsl::g_pool;
using glsl::vec4;
'''

HARNESS_TAIL = r'''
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

int main() {
    WorkgroupPool pool;
    g_pool = &pool;
    test_radius<1>();
    test_radius<4>();
    test_radius<8>();
    test_radius<12>();
    test_radius<16>();
    return 0;
}
'''


def shader_as_cpp(text):
    """Turn gpu/vk/shaders/fg_flow.comp into the body of `template <int RADIUS> struct Shader`."""
    t = re.sub(r"(?m)^#version.*$", "", text)
    size = re.search(r"layout\s*\(\s*local_size_x\s*=\s*(\d+)\s*,\s*local_size_y\s*=\s*(\d+)\s*\)\s*in\s*;", t)
    if not size:
        raise SystemExit("fg_flow.comp: missing layout(local_size_x = ..., local_size_y = ...) in;")
    t = t[:size.start()] + "static constexpr int kLocalX = %s, kLocalY = %s;" % (size.group(1), size.group(2)) + t[size.end():]
    rad = re.search(r"layout\s*\(\s*constant_id\s*=\s*0\s*\)\s*const\s+int\s+RADIUS\s*=\s*(\d+)\s*;", t)
    if not rad:
        raise SystemExit("fg_flow.comp: missing layout(constant_id = 0) const int RADIUS = ...;")
    t = t[:rad.start()] + "static constexpr int kDefaultRadius = %s;" % rad.group(1) + t[rad.end():]
    t = re.sub(r"layout\([^)]*\)\s*uniform\s+(?:writeonly\s+|readonly\s+)?", "static inline ", t)
    main_pos = t.find("void main()")
    if main_pos < 0:
        raise SystemExit("fg_flow.comp: missing void main()")
    head, body = t[:main_pos], t[main_pos:]
    head = re.sub(r"(?m)^\s*const\s+int\s+", "static constexpr int ", head)
    head = re.sub(r"(?m)^\s*shared\s+", "static inline ", head)
    body = re.sub(r"\bvoid\s+main\s*\(\s*(?:void\s*)?\)", "static void shader_main()", body, count=1)
    t = FLOAT_LITERAL.sub(r"\1f", head + body)
    for leftover in ("layout(", "uniform "):
        if leftover in t:
            raise SystemExit("fg_flow.comp: `%s` left after C++ translation" % leftover)
    return t


def check_spirv(spv_bytes):
    """Inspect compiled Vulkan 1.2 SPIR-V: Workgroup LDS size, OpControlBarrier, SpecId 0, no Function pa[64]."""
    if len(spv_bytes) < 20 or len(spv_bytes) % 4 != 0:
        raise SystemExit("fg_flow.comp SPIR-V is truncated")
    words = struct.unpack("<%dI" % (len(spv_bytes) // 4), spv_bytes)
    if words[0] != 0x07230203:
        raise SystemExit("fg_flow.comp output is not SPIR-V")
    types, ptrs, consts, spec_ids = {}, {}, {}, {}
    wg_vars, fn_vars = [], []
    barriers = 0
    i = 5
    while i < len(words):
        cnt, op = words[i] >> 16, words[i] & 0xFFFF
        if cnt == 0 or i + cnt > len(words):
            raise SystemExit("fg_flow.comp SPIR-V has malformed instruction")
        a = words[i + 1:i + cnt]
        if op == 21:   # OpTypeInt
            types[a[0]] = ("int", a[1])
        elif op == 22:  # OpTypeFloat
            types[a[0]] = ("float", a[1])
        elif op == 28:  # OpTypeArray
            types[a[0]] = ("array", a[1], a[2])
        elif op == 32:  # OpTypePointer
            ptrs[a[0]] = (a[1], a[2])
        elif op == 43:  # OpConstant
            consts[a[1]] = ("const", a[2])
        elif op == 50:  # OpSpecConstant
            consts[a[1]] = ("spec", a[2])
        elif op == 52:  # OpSpecConstantOp
            consts[a[1]] = ("specop", a[2], a[3:])
        elif op == 71 and len(a) >= 3 and a[1] == 1:  # OpDecorate SpecId
            spec_ids[a[0]] = a[2]
        elif op == 59:  # OpVariable
            if a[2] == 4:   # Workgroup
                wg_vars.append((a[1], ptrs.get(a[0])))
            elif a[2] == 7:  # Function
                fn_vars.append((a[1], ptrs.get(a[0])))
        elif op == 224:  # OpControlBarrier
            barriers += 1
        i += cnt

    if 0 not in spec_ids.values():
        raise SystemExit("fg_flow.comp SPIR-V lost SpecId 0 (RADIUS)")
    if barriers < 1:
        raise SystemExit("fg_flow.comp SPIR-V has no OpControlBarrier (missing barrier() after LDS cooperative load)")
    if not wg_vars:
        raise SystemExit("fg_flow.comp SPIR-V has no Workgroup (shared) LDS variables")

    def eval_const(cid, radius):
        node = consts.get(cid)
        if not node:
            raise SystemExit("fg_flow.comp SPIR-V: cannot evaluate array length id %d" % cid)
        if node[0] == "const":
            return node[1]
        if node[0] == "spec":
            return radius if spec_ids.get(cid) == 0 else node[1]
        subop, ops = node[1], node[2]
        vals = [eval_const(x, radius) for x in ops]
        if subop == 128:   # OpIAdd
            return vals[0] + vals[1]
        if subop == 130:   # OpISub
            return vals[0] - vals[1]
        if subop == 132:   # OpIMul
            return vals[0] * vals[1]
        raise SystemExit("fg_flow.comp SPIR-V: unsupported OpSpecConstantOp %d" % subop)

    def elem_bytes(tid):
        t = types.get(tid)
        if t and t[0] in ("float", "int"):
            return t[1] // 8
        raise SystemExit("fg_flow.comp SPIR-V: unexpected Workgroup element type %r" % (t,))

    for _, pt in fn_vars:
        t = types.get(pt[1]) if pt else None
        if t and t[0] == "array":
            n = eval_const(t[2], 8)
            if n >= 16:
                raise SystemExit("fg_flow.comp SPIR-V still allocates Function-scope array of %d elements (register spill)" % n)

    for radius, limit in ((8, 16384), (16, 32768)):
        total = 0
        for _, pt in wg_vars:
            t = types.get(pt[1]) if pt else None
            if not t or t[0] != "array":
                raise SystemExit("fg_flow.comp SPIR-V: unexpected Workgroup variable type %r" % (t,))
            total += eval_const(t[2], radius) * elem_bytes(t[1])
        if total > limit:
            raise SystemExit("fg_flow.comp SPIR-V Workgroup LDS at RADIUS=%d is %d bytes (limit %d)" % (radius, total, limit))
        if radius == 8:
            lds_r8 = total
        else:
            lds_r16 = total
    print("PASS: fg_flow.comp SPIR-V: Workgroup LDS %d B (R=8) / %d B (R=16), %d barrier, SpecId 0 intact, 0 Function array spill"
          % (lds_r8, lds_r16, barriers))


def check_spirv_untiled(spv_bytes):
    if len(spv_bytes) < 20 or len(spv_bytes) % 4 != 0:
        raise SystemExit("fg_flow.comp (-DFG_FLOW_UNTILED=1): invalid SPIR-V byte length")
    words = struct.unpack("<%dI" % (len(spv_bytes) // 4), spv_bytes)
    if words[0] != 0x07230203:
        raise SystemExit("fg_flow.comp (-DFG_FLOW_UNTILED=1): bad SPIR-V magic")
    spec_ids = {}
    wg_vars = 0
    pos = 5
    while pos < len(words):
        wc = words[pos] >> 16
        op = words[pos] & 0xFFFF
        inst = words[pos : pos + wc]
        pos += wc
        if op == 71 and len(inst) >= 4 and inst[2] == 1:  # OpDecorate SpecId
            spec_ids[inst[1]] = inst[3]
        elif op == 59 and len(inst) >= 4 and inst[3] == 4:  # OpVariable Workgroup
            wg_vars += 1
    if 0 not in spec_ids.values():
        raise SystemExit("fg_flow.comp (-DFG_FLOW_UNTILED=1): SpecId 0 (RADIUS) missing")
    if wg_vars != 0:
        raise SystemExit("fg_flow.comp (-DFG_FLOW_UNTILED=1): expected 0 Workgroup LDS variables, got %d" % wg_vars)
    print("PASS: fg_flow_untiled_comp SPIR-V: 0 B Workgroup LDS, SpecId 0 intact")


def check_flow_fallback_selection(cxx_cmd, tmp):
    fg_cpp = (ROOT / "gpu" / "vk" / "vk_framegen.cpp").read_text(encoding="utf-8")
    def cut_fn(sig):
        start = fg_cpp.index(sig)
        end = fg_cpp.index("{", start) + 1
        depth = 1
        while depth:
            depth += (fg_cpp[end] == "{") - (fg_cpp[end] == "}")
            end += 1
        return fg_cpp[start:end]

    init_body = cut_fn("bool init()")
    for need in ("flow_tiled_fits(radius, dev.props.limits.maxComputeSharedMemorySize)", "FG_FLOW_UNTILED_COMP_SPV"):
        if need not in init_body:
            raise SystemExit("vk_framegen.cpp: init() missing %r" % (need,))

    src = """#include <cassert>
#include <cstdint>
#include <cstdio>
""" + cut_fn("constexpr uint32_t flow_lds_bytes(") + "\n" + cut_fn("constexpr bool flow_tiled_fits(") + r"""
int main() {
    assert(flow_lds_bytes(8) == 16000u);
    assert(flow_lds_bytes(9) == 16848u);
    assert(flow_lds_bytes(16) == 23680u);
    assert(flow_tiled_fits(1, 16384u));
    assert(flow_tiled_fits(8, 16384u));
    assert(!flow_tiled_fits(9, 16384u));
    assert(!flow_tiled_fits(16, 16384u));
    assert(flow_tiled_fits(12, 20000u));
    assert(!flow_tiled_fits(13, 20000u));
    assert(flow_tiled_fits(16, 23680u));
    assert(flow_tiled_fits(16, 32768u));
    assert(flow_tiled_fits(16, 65536u));
    std::puts("PASS: vk_framegen.cpp flow_tiled_fits selects tiled for R<=8 at 16 KB and untiled fallback when R=9..16 exceeds maxComputeSharedMemorySize");
    return 0;
}
"""
    cpp = tmp / "fg_flow_select_test.cpp"
    exe = tmp / ("fg_flow_select_test.exe" if os.name == "nt" else "fg_flow_select_test")
    cpp.write_text(src, encoding="utf-8")
    r = subprocess.run(cxx_cmd + ["-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)],
                       capture_output=True, text=True)
    if r.returncode:
        raise SystemExit("fg_flow_select_test.cpp did not compile:\n" + r.stdout + r.stderr)
    env = dict(os.environ)
    found_cxx = shutil.which(cxx_cmd[-1]) or shutil.which(cxx_cmd[0])
    if found_cxx:
        env["PATH"] = os.path.dirname(found_cxx) + os.pathsep + env.get("PATH", "")
    r = subprocess.run([str(exe)], env=env)
    if r.returncode:
        raise SystemExit(r.returncode)


def default_cxx():
    return os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++") or shutil.which("c++") or "g++"


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default=default_cxx())
    p.add_argument("--glslang", default=shutil.which("glslangValidator") or shutil.which("glslang"))
    p.add_argument("--no-glslang", action="store_true", help="skip SPIR-V compilation and LDS/barrier checks")
    p.add_argument("--spirv-val", default=shutil.which("spirv-val"))
    a = p.parse_args()
    cxx_cmd = parse_compiler(a.cxx) or [a.cxx]

    comp = SHADERS / "fg_flow.comp"
    source = comp.read_text(encoding="utf-8")
    recipe = (SHADERS / "recipes.toml").read_text(encoding="utf-8")
    if '{ name = "fg_flow_comp", source = "fg_flow.comp", target = "vulkan1.2" }' not in recipe:
        raise SystemExit("recipes.toml lost fg_flow_comp vulkan1.2 entry")
    if '{ name = "fg_flow_untiled_comp", source = "fg_flow.comp", target = "vulkan1.2", defines = ["FG_FLOW_UNTILED=1"] }' not in recipe:
        raise SystemExit("recipes.toml lost fg_flow_untiled_comp vulkan1.2 entry")

    with tempfile.TemporaryDirectory(prefix="fg-flow-") as tmp:
        t = Path(tmp)
        cpp = t / "fg_flow_test.cpp"
        exe = t / ("fg_flow_test.exe" if os.name == "nt" else "fg_flow_test")
        body = shader_as_cpp(source)
        cpp.write_text(HARNESS_HEAD.replace("@SHADER_BODY@", body) + HARNESS_TAIL, encoding="utf-8")
        r = subprocess.run(cxx_cmd + ["-std=c++20", "-O2", "-ffp-contract=off", "-pthread", "-Wall", "-Wextra", "-Werror",
                            str(cpp), "-o", str(exe)], capture_output=True, text=True)
        if r.returncode:
            raise SystemExit("fg_flow_test.cpp did not compile:\n" + r.stdout + r.stderr)
        env = dict(os.environ)
        found_cxx = shutil.which(cxx_cmd[-1]) or shutil.which(cxx_cmd[0])
        if found_cxx:
            env["PATH"] = os.path.dirname(found_cxx) + os.pathsep + env.get("PATH", "")
        r = subprocess.run([str(exe)], env=env)
        if r.returncode:
            raise SystemExit(r.returncode)

        check_flow_fallback_selection(cxx_cmd, t)

        if not a.no_glslang:
            if not a.glslang:
                raise SystemExit("glslangValidator/glslang not found (pass --glslang PATH or --no-glslang to skip SPIR-V checks)")
            spv1, spv2 = t / "fg_flow_1.spv", t / "fg_flow_2.spv"
            for out in (spv1, spv2):
                r = subprocess.run([a.glslang, "-V", "--target-env", "vulkan1.2", "-o", str(out), str(comp)],
                                   capture_output=True, text=True)
                if r.returncode:
                    raise SystemExit("glslang failed on fg_flow.comp:\n" + r.stdout + r.stderr)
            b1, b2 = spv1.read_bytes(), spv2.read_bytes()
            if b1 != b2:
                raise SystemExit("fg_flow.comp did not compile deterministically (two glslang runs differed)")
            if a.spirv_val:
                r = subprocess.run([a.spirv_val, "--target-env", "vulkan1.2", str(spv1)], capture_output=True, text=True)
                if r.returncode:
                    raise SystemExit("spirv-val failed on fg_flow.comp:\n" + r.stdout + r.stderr)
                print("PASS: spirv-val (--target-env vulkan1.2)")
            check_spirv(b1)

            spv_u = t / "fg_flow_untiled.spv"
            r = subprocess.run([a.glslang, "-V", "--target-env", "vulkan1.2", "-DFG_FLOW_UNTILED=1", "-o", str(spv_u), str(comp)],
                               capture_output=True, text=True)
            if r.returncode:
                raise SystemExit("glslang failed on fg_flow.comp (-DFG_FLOW_UNTILED=1):\n" + r.stdout + r.stderr)
            if a.spirv_val:
                r = subprocess.run([a.spirv_val, "--target-env", "vulkan1.2", str(spv_u)], capture_output=True, text=True)
                if r.returncode:
                    raise SystemExit("spirv-val failed on fg_flow_untiled_comp:\n" + r.stdout + r.stderr)
            check_spirv_untiled(spv_u.read_bytes())


if __name__ == "__main__":
    main()
