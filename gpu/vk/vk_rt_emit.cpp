// What the scene's unlit draws give the lantern lights (vk_rt_emit.h). Each fragment program a blended draw uses is read once from its SPIR-V (the program cache's
// file, the shader store, or where a program translated in this run was saved: program_cache_stage_code): rt_emit_spirv.h says what it emits with the lights off, and
// rt_emit_eval.h folds that with the draw's own constant words. Everything here runs on the replay thread, with the draws.
#include "vk_rt_emit.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <unordered_map>

#include "rt_emit_eval.h"
#include "rt_emitters_policy.h"   // (front_only_screen)
#include "rt_emit_spirv.h"
#include "vk_internal.h"
#include "vk_progcache.h"
#include "vk_texture.h"

namespace mkwvk {
uint32_t stage_cbuf_word(const NvnState& s, const Stage& st, uint32_t index, uint32_t offset);   // (vk_shader.cpp)
}

namespace mkwvk::rt::emit {
namespace {

namespace re = rt_emit_spirv;

constexpr uint32_t kSamples = 384;           // (vertices read of a draw to bound it)
constexpr uint32_t kProgramsMax = 6000;      // (programs kept)
constexpr size_t kMeshesMax = 8192;          // (meshes whose bounds are kept)
constexpr uint64_t kRetry = 60;              // (frames before a program whose code could not be had is asked for again)
constexpr uint32_t kReadsAFrame = 1;         // (lit programs read a frame: a lit program's graph is large, so the reads are spread over the frames)

/// A fragment program as read: whether it is an unlit one with a colour of draw words alone, and then what it emits (the others' graphs are let go)
struct Program_ {
    bool read = false;
    bool unlit = false;
    bool emits = false;   // (a lit program that emits with the lights off: rt_emit_spirv.h's verdict kEmits; its graph is kept for lit_of)
    uint64_t retry_at = 0;   // (unread: the frame it is asked for again)
    re::Emission e;
};
struct State {
    std::unordered_map<uint64_t, std::unique_ptr<Program_>> programs;
    uint64_t read_frame = ~0ull;   // (the frame of the last lit program's read, and how many it has had)
    uint32_t read_now = 0;
    uint32_t lit_reads = 0;        // (lit programs read in all)
};
State& st() {
    static State s;
    return s;
}

/// A mesh's bounds in its own space (centre and radius of the sphere round the box of its vertices), by its key: read once
struct MeshBounds {
    float centre[3], radius;
};
std::unordered_map<uint64_t, MeshBounds>& mesh_bounds() {
    static std::unordered_map<uint64_t, MeshBounds> m;
    return m;
}

uint64_t mix_key(uint64_t a, uint64_t b, uint64_t c) {
    uint64_t h = 0x9e3779b97f4a7c15ull ^ a;
    for (const uint64_t v : {b, c}) {
        h = (h ^ v) * 0x100000001b3ull;
        h ^= h >> 29;
    }
    return h;
}

const Stage* fragment_of(const Program& p, size_t* index) {
    for (size_t i = 0; i < p.stages.size(); i++)
        if (p.stages[i].nvn_stage == 1) return *index = i, &p.stages[i];
    return nullptr;
}

float half_to_float(uint16_t h) {
    const uint32_t sign = static_cast<uint32_t>(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023;
    uint32_t u;
    if (e == 0) {
        const float f = static_cast<float>(m) / 16777216.0f;
        std::memcpy(&u, &f, 4);
        u |= sign;
    } else if (e == 31) {
        u = sign | 0x7f800000u | (m << 13);
    } else {
        u = sign | ((e + 112) << 23) | (m << 13);
    }
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

/// E folded with the draw's words: a word the program's block has no bytes for is missing (taken as 0, and counted)
re::Folded fold_for(const NvnState& s, const Stage& fs, const re::Emission& e) {
    const re::WordReader words = [&](uint32_t block, uint32_t word, uint32_t* bits) {
        if (block >= fs.info.constant_buffer_used_sizes.size() || !(fs.info.constant_buffer_mask & (1u << block)) || (static_cast<uint64_t>(word) + 1) * 4 > fs.info.constant_buffer_used_sizes[block])
            return false;
        *bits = stage_cbuf_word(s, fs, block, word * 4);
        return true;
    };
    return re::fold(e, words);
}

/// A key for a draw's mesh (its index range and position stream), 0 for a draw that is not an indexed triangle list with a position of RGB32F or RGBA16F. The first, middle and last
/// index and the vertices they name are read into it (6 small reads), so that a buffer another mesh is written into gives another key: what a key stands for need not be read again
/// every frame
uint64_t mesh_key(const NvnState& s, const DrawArgs& d) {
    if (d.mesh || !d.indexed || d.count < 3 || (d.itype != 1 && d.itype != 2) || s.nvattr < 1 || !d.ibuf) return 0;
    const nvn_va_st a = *reinterpret_cast<const nvn_va_st*>(&s.vattr[0]);
    const bool half = a.fmt == NVN_FORMAT_RGBA16F;
    if (a.fmt != NVN_FORMAT_RGB32F && !half) return 0;
    const uint32_t stream = a.stream & 15, stride = s.vstream[stream].stride, unit = half ? 2 : 4;
    const uint64_t vbuf = s.vbuf[stream].address;
    if (!vbuf || !stride || a.offset + 3 * unit > stride) return 0;
    const uint32_t isz = 1u << d.itype, count = static_cast<uint32_t>(d.count);
    uint64_t k = mix_key(d.ibuf, static_cast<uint64_t>(count) << 32 | static_cast<uint32_t>(d.base_vertex), vbuf);
    k = mix_key(k, a.offset | static_cast<uint64_t>(stride) << 32, static_cast<uint64_t>(a.fmt) | static_cast<uint64_t>(d.itype) << 16);
    for (const uint32_t i : {0u, count / 2, count - 1}) {
        uint32_t index = 0;
        uint8_t v[12]{};
        if (!memory_read_as_submitted(d.ibuf + static_cast<uint64_t>(i) * isz, &index, isz)) return 0;
        if (isz == 2) index &= 0xffffu;
        if (!memory_read_as_submitted(vbuf + static_cast<uint64_t>(static_cast<int64_t>(index) + d.base_vertex) * stride + a.offset, v, 3 * unit)) return 0;
        uint64_t lo = 0, hi = 0;
        std::memcpy(&lo, v, 8), std::memcpy(&hi, v + 8, 4);
        k = mix_key(k, lo, hi ^ index);
    }
    return k ? k : 1;
}

}  // namespace

Bounds bounds_of(const NvnState& s, const DrawArgs& d, bool add_origin) {
    Bounds b;
    if (d.mesh || !d.indexed || d.count < 3 || (d.itype != 1 && d.itype != 2) || s.nvattr < 1 || !d.ibuf) return b;
    const nvn_va_st a = *reinterpret_cast<const nvn_va_st*>(&s.vattr[0]);
    const bool half = a.fmt == NVN_FORMAT_RGBA16F;
    if (a.fmt != NVN_FORMAT_RGB32F && !half) return b;
    const uint32_t stream = a.stream & 15, stride = s.vstream[stream].stride, unit = half ? 2 : 4;
    const uint64_t vbuf = s.vbuf[stream].address;
    if (!vbuf || !stride || a.offset + 3 * unit > stride) return b;
    const uint32_t isz = 1u << d.itype, count = static_cast<uint32_t>(d.count);
    const uint32_t step = std::max<uint32_t>(1, count / kSamples);
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    std::vector<std::array<float, 3>> pts;
    const uint64_t mk = mesh_key(s, d);
    bool cached = false;
    if (mk) {
        const auto hit = mesh_bounds().find(mk);
        if (hit != mesh_bounds().end()) std::memcpy(b.centre, hit->second.centre, sizeof b.centre), b.radius = hit->second.radius, cached = true;
    }
    for (uint32_t i = 0; !cached && i < count; i += step) {
        uint32_t index = 0;
        if (!memory_read_as_submitted(d.ibuf + static_cast<uint64_t>(i) * isz, &index, isz)) return b;
        if (isz == 2) index &= 0xffffu;
        uint8_t v[12];
        if (!memory_read_as_submitted(vbuf + static_cast<uint64_t>(static_cast<int64_t>(index) + d.base_vertex) * stride + a.offset, v, 3 * unit)) return b;
        std::array<float, 3> p;
        for (int k = 0; k < 3; k++) {
            if (half) {
                uint16_t h;
                std::memcpy(&h, v + 2 * k, 2);
                p[static_cast<size_t>(k)] = half_to_float(h);
            } else {
                std::memcpy(&p[static_cast<size_t>(k)], v + 4 * k, 4);
            }
            if (!std::isfinite(p[static_cast<size_t>(k)])) return b;
            lo[k] = std::min(lo[k], p[static_cast<size_t>(k)]), hi[k] = std::max(hi[k], p[static_cast<size_t>(k)]);
        }
        pts.push_back(p);
    }
    if (!cached) {
        for (int k = 0; k < 3; k++) b.centre[k] = 0.5f * (lo[k] + hi[k]);
        for (const auto& p : pts)
            b.radius = std::max(b.radius, std::sqrt((p[0] - b.centre[0]) * (p[0] - b.centre[0]) + (p[1] - b.centre[1]) * (p[1] - b.centre[1]) + (p[2] - b.centre[2]) * (p[2] - b.centre[2])));
        if (mk) {
            if (mesh_bounds().size() >= kMeshesMax) mesh_bounds().clear();
            mesh_bounds()[mk] = MeshBounds{{b.centre[0], b.centre[1], b.centre[2]}, b.radius};
        }
    }
    const nvn_p_bind_buf& object = s.ubo[0][1];
    float block[19];
    if (!object.addr || object.size < sizeof block || !ub_read(object.addr, block, sizeof block)) return b;
    for (const float f : block)
        if (!std::isfinite(f)) return b;
    std::memcpy(b.m, block, sizeof b.m);
    std::memcpy(b.origin, block + 16, sizeof b.origin);
    if (add_origin) b.m[3] += block[16], b.m[7] += block[17], b.m[11] += block[18];
    b.ok = true;
    return b;
}

UnlitAnswer unlit_of(const NvnState& s, const Program& p, Unlit& out) {
    size_t at = 0;
    const Stage* fs = fragment_of(p, &at);
    // (a cheap test first: the programs of the lanterns' bulbs read no texture and no storage block, and none of the lit programs' blocks)
    if (!fs || !fs->info.texture_descriptors.empty() || !fs->info.storage_buffers_descriptors.empty() || fs->info.constant_buffer_used_sizes[5] ||
        fs->info.constant_buffer_used_sizes[6])
        return UnlitAnswer::kNo;
    State& S = st();
    const uint64_t frame = texture_frame_no();
    auto it = S.programs.find(p.key);
    if (it == S.programs.end()) {
        if (S.programs.size() >= kProgramsMax) return UnlitAnswer::kNo;
        it = S.programs.emplace(p.key, std::make_unique<Program_>()).first;
    }
    Program_& pg = *it->second;
    if (!pg.read) {
        if (frame < pg.retry_at) return UnlitAnswer::kUnread;
        std::vector<uint32_t> code;
        if (!program_cache_stage_code(p, at, code)) return pg.retry_at = frame + kRetry, UnlitAnswer::kUnread;   // (not in a file yet)
        re::emit_find(code.data(), code.size(), nullptr, 0, pg.e);
        pg.read = true;
        pg.unlit = pg.e.verdict == re::Verdict::kUnlit && pg.e.dep == re::Dep::kSolid;
        pg.emits = pg.e.verdict == re::Verdict::kEmits;
        if (!pg.unlit && !pg.emits) pg.e = re::Emission();   // (only an unlit program's graph, or a lit program's that emits, is folded again)
    }
    if (!pg.unlit) return UnlitAnswer::kNo;
    const re::Folded f = fold_for(s, *fs, pg.e);
    out = {};
    for (int c = 0; c < 3; c++) out.rgb[c] = f.v[c];
    out.alpha = f.alpha, out.exact = f.exact, out.alpha_exact = f.alpha_exact;
    out.src = static_cast<int>(s.blend[0].src_rgb), out.dst = static_cast<int>(s.blend[0].dst_rgb);
    out.blended = (s.color.blend_en & 1) != 0;
    return UnlitAnswer::kYes;
}

LitAnswer lit_of(const NvnState& s, const Program& p, Lit& out) {
    size_t at = 0;
    const Stage* fs = fragment_of(p, &at);
    // (a lit program reads the material block c5; a program with textures is as good as another: the glow's texture is taken as 1, an upper bound)
    if (!fs || !fs->info.constant_buffer_used_sizes[re::kMaterialBlock]) return LitAnswer::kNo;
    State& S = st();
    const uint64_t frame = texture_frame_no();
    auto it = S.programs.find(p.key);
    if (it == S.programs.end()) {
        if (S.programs.size() >= kProgramsMax) return LitAnswer::kNo;
        if (S.read_frame != frame) S.read_frame = frame, S.read_now = 0;
        if (S.read_now >= kReadsAFrame) return LitAnswer::kPending;   // (counted once, by the read below)
        it = S.programs.emplace(p.key, std::make_unique<Program_>()).first;
    }
    Program_& pg = *it->second;
    if (!pg.read) {
        if (frame < pg.retry_at) return LitAnswer::kPending;
        if (S.read_frame != frame) S.read_frame = frame, S.read_now = 0;
        if (S.read_now >= kReadsAFrame) return LitAnswer::kPending;
        S.read_now++;
        std::vector<uint32_t> code;
        if (!program_cache_stage_code(p, at, code)) return pg.retry_at = frame + kRetry, LitAnswer::kPending;   // (not in a file yet)
        const auto t0 = std::chrono::steady_clock::now();
        re::emit_find(code.data(), code.size(), nullptr, 0, pg.e);
        pg.read = true;
        pg.unlit = pg.e.verdict == re::Verdict::kUnlit && pg.e.dep == re::Dep::kSolid;
        pg.emits = pg.e.verdict == re::Verdict::kEmits;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        static uint32_t told = 0;
        static double total_ms = 0, worst_ms = 0;
        total_ms += ms, worst_ms = std::max(worst_ms, ms);
        S.lit_reads++;
        if (log_on() && (told < 12 || ms > 10.0) && told < 64) {   // (what a read of a lit program costs: it is on the replay thread, one a frame)
            told++;
            logf("vk: rt emit: lit program %016llx read in %.2f ms (verdict %s, class %s, dependence %s); %u read, %.1f ms in all, the slowest %.2f ms", static_cast<unsigned long long>(p.key), ms,
                 re::verdict_text(pg.e.verdict), re::cls_text(pg.e.cls), re::dep_text(pg.e.dep), S.lit_reads, total_ms, worst_ms);
        }
        if (!pg.unlit && !pg.emits) pg.e = re::Emission();
    }
    if (!pg.emits) return LitAnswer::kNo;
    // (a program that flips its normal by the front-facing flag reads that flag: the analysis calls it `screen`, but the flag only turns the normal the rim takes the absolute value of, so for
    // a pane it is the view's. Any other screen leaf (the fragment position, a derivative, a screen-space texture) still is one. A lantern's glow (a point of its own) is the family's)
    const re::Leaves& lv = pg.e.leaves;
    bool screen_tex = false;
    for (const auto& t : lv.tex) screen_tex = screen_tex || t.screen;
    bool gate_intensity = false, gate_scale = false;
    for (const auto& k : pg.e.kills) gate_intensity = gate_intensity || (k.block == 5 && k.word == 106), gate_scale = gate_scale || (k.block == 6 && k.word == re::kEmissionScaleWord);
    const bool front_only = rt_emitters::front_only_screen(pg.e.dep == re::Dep::kScreen, lv.front, lv.frag_coord, lv.derivatives, lv.wave, screen_tex, pg.e.point.found, gate_intensity && gate_scale);
    const bool solid = pg.e.cls == re::Cls::kSolid && pg.e.dep == re::Dep::kSolid, view = pg.e.cls == re::Cls::kPixel && (pg.e.dep == re::Dep::kView || front_only);
    if (!solid && !view) return LitAnswer::kNo;
    const re::WordReader words = [&](uint32_t block, uint32_t word, uint32_t* bits) {
        if (block >= fs->info.constant_buffer_used_sizes.size() || !(fs->info.constant_buffer_mask & (1u << block)) || (static_cast<uint64_t>(word) + 1) * 4 > fs->info.constant_buffer_used_sizes[block]) return false;
        *bits = stage_cbuf_word(s, *fs, block, word * 4);
        return true;
    };
    const re::Folded f = re::fold_bound(pg.e, words);   // (an upper bound: what depends on the pixel is taken as its largest, not as a function of ones)
    out = {};
    for (int c = 0; c < 3; c++) out.rgb[c] = f.v[c];
    out.exact = f.exact, out.view = view && !solid, out.shape = pg.e.shape;
    return LitAnswer::kYes;
}

uint64_t geometry_key(const NvnState& s, const DrawArgs& d) {
    uint64_t k = mesh_key(s, d);
    if (!k) return 0;
    const nvn_p_bind_buf& object = s.ubo[0][1];
    float block[19];
    if (!object.addr || object.size < sizeof block || !ub_read(object.addr, block, sizeof block)) return 0;
    k = mix_key(k, s.poly.front ? 1u : 0u, 0);
    for (int i = 0; i < 19; i += 3) {
        uint32_t w[3] = {0, 0, 0};
        std::memcpy(w, block + i, sizeof(float) * static_cast<size_t>(i + 3 <= 19 ? 3 : 1));
        k = mix_key(k, static_cast<uint64_t>(w[0]) << 32 | w[1], w[2]);
    }
    return k ? k : 1;
}

bool triangles_of(const NvnState& s, const DrawArgs& d, bool add_origin, uint32_t max_tris, std::vector<float>& out) {
    out.clear();
    if (d.mesh || !d.indexed || d.count < 3 || (d.itype != 1 && d.itype != 2) || s.nvattr < 1 || !d.ibuf || static_cast<uint32_t>(d.count) / 3 > max_tris) return false;
    const nvn_va_st a = *reinterpret_cast<const nvn_va_st*>(&s.vattr[0]);
    const bool half = a.fmt == NVN_FORMAT_RGBA16F;
    if (a.fmt != NVN_FORMAT_RGB32F && !half) return false;
    const uint32_t stream = a.stream & 15, stride = s.vstream[stream].stride, unit = half ? 2 : 4;
    const uint64_t vbuf = s.vbuf[stream].address;
    if (!vbuf || !stride || a.offset + 3 * unit > stride) return false;
    const nvn_p_bind_buf& object = s.ubo[0][1];
    float block[19];
    if (!object.addr || object.size < sizeof block || !ub_read(object.addr, block, sizeof block)) return false;
    for (const float f : block)
        if (!std::isfinite(f)) return false;
    float m[12];
    std::memcpy(m, block, sizeof m);
    if (add_origin) m[3] += block[16], m[7] += block[17], m[11] += block[18];
    const uint32_t isz = 1u << d.itype, count = static_cast<uint32_t>(d.count) / 3 * 3;
    out.reserve(static_cast<size_t>(count) * 3);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t index = 0;
        if (!memory_read_as_submitted(d.ibuf + static_cast<uint64_t>(i) * isz, &index, isz)) return out.clear(), false;
        if (isz == 2) index &= 0xffffu;
        uint8_t v[12];
        if (!memory_read_as_submitted(vbuf + static_cast<uint64_t>(static_cast<int64_t>(index) + d.base_vertex) * stride + a.offset, v, 3 * unit)) return out.clear(), false;
        float p[3];
        for (int k = 0; k < 3; k++) {
            if (half) {
                uint16_t h;
                std::memcpy(&h, v + 2 * k, 2);
                p[k] = half_to_float(h);
            } else {
                std::memcpy(&p[k], v + 4 * k, 4);
            }
            if (!std::isfinite(p[k])) return out.clear(), false;
        }
        for (int r = 0; r < 3; r++) out.push_back(m[4 * r] * p[0] + m[4 * r + 1] * p[1] + m[4 * r + 2] * p[2] + m[4 * r + 3]);
    }
    return true;
}

}  // namespace mkwvk::rt::emit
