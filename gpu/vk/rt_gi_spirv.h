// SPDX-License-Identifier: GPL-3.0-or-later
// Global illumination's way into the game's lighting (vk_rt_gi.cpp): a fragment module's SPIR-V with two texture
// lookups added to its ambient. Nothing of Vulkan here, so that tests/rt_gi_spirv_test.cpp can run it alone on modules pulled
// out of the program cache, and spirv-val can check what it makes.
//
// What every lit program of the game ends its diffuse ambient with, per colour channel c (read from the translated SPIR-V of
// 1a8719e2daaab273, b41334d638259d9e, a5f1042f8fc75223, 43ec86f35fd937b9 and the mesh-shader programs 68642bb810ee3e7c,
// 3b8c07f2eb4bb7d9, 89ca750f9852b7ca, d8e59341cf4f629c; docs/dev/reference/ray-tracing.md):
//     hemi_c    = fma(fma(normal.y, 0.5, 0.5), L[292 + c] - L[296 + c], L[296 + c])     (a sky / ground hemisphere ambient)
//     ambient_c = fma(SH_c, occlusion, hemi_c)                                          (SH: the baked probe of the object)
//     ... ambient_c * albedo_c ...
// L is the fragment stage's light block (NVN binding 1, 0x4240 bytes), its words 292..294 the sky's colour and 296..298 the
// ground's. The baked SH is per object, and in the mesh stage for the mesh-shader programs; the hemisphere term and the sum
// are in the fragment stage of all of them, with the same shape and the same words. ambient_c is the game's whole diffuse
// ambient, as irradiance over pi, before the albedo. That is where the bounce light goes in:
//     uv        = gl_FragCoord.xy / textureSize(scale, 0)
//     ambient_c = max(ambient_c * texture(scale, uv).c + texture(added, uv).c, 0)
// scale is how the rays say the ambient is spread over the place and coloured (the game's baked probe gives its level, one
// value an object), added is light put on top of it; vk_rt_gi.cpp makes both (its ENERGY comment) and the material's own
// albedo multiplies the result after. They are combined image samplers in descriptor set kSet, bindings 0 and 1, which
// vk_rt_gi.cpp binds: the frame's results at the scene's size for draws into the scene, a white and a black texel for any
// other target (the same programs draw the environment cube and the reflections, where gl_FragCoord is that target's): with
// those the ambient is the game's own.
// A program with the hemisphere term but no sum of that shape gets hemi_c += added.c instead.
//
// Why SPIR-V and not an IR pass in the translator: the recompiler's folders and vk_shader.cpp are in the
// translator's stamp (nx2/build.py), and a change there prepares every program of the game again, 54,634 records; and the IR
// cannot name a texture that is not the game's. This runs where a kept program's module is made (vk_progcache.cpp).
#pragma once

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace rt_gi_spirv {

constexpr uint32_t kSet = 1;        // (the descriptor set the texture is in: the programs' own are all in set 0)
constexpr uint32_t kSky = 292;      // (the light block's words: the hemisphere's sky colour, then at 296 its ground colour)
constexpr uint32_t kGround = 296;
constexpr uint32_t kVersion = 4;    // (what patch() makes: 1 added to the hemisphere term, 2 at the sum, 3 held at zero, 4 scaled)

namespace detail {
enum : uint32_t {
    OpExtInstImport = 11, OpExtInst = 12, OpEntryPoint = 15, OpCapability = 17, OpTypeInt = 21, OpTypeFloat = 22,
    OpTypeVector = 23, OpTypeImage = 25, OpTypeSampledImage = 27, OpTypePointer = 32, OpConstant = 43, OpFunction = 54,
    OpVariable = 59, OpLoad = 61, OpAccessChain = 65, OpDecorate = 71, OpMemberDecorate = 72, OpVectorShuffle = 79,
    OpCompositeExtract = 81, OpImageSampleExplicitLod = 88, OpImage = 100, OpImageQuerySizeLod = 103, OpConvertSToF = 111,
    OpFAdd = 129, OpFSub = 131, OpFMul = 133, OpFDiv = 136, OpLabel = 248,
};
constexpr uint32_t kMagic = 0x07230203, kFma = 50, kFMax = 40, kFragment = 4, kCapImageQuery = 50, kBuiltIn = 11, kFragCoord = 15,
                   kDescriptorSet = 34, kBinding = 33, kInput = 1, kUniformConstant = 0, kLod = 2;

struct Out {
    std::vector<uint32_t>& w;
    void op(uint32_t code, std::initializer_list<uint32_t> operands) {
        w.push_back((uint32_t)(operands.size() + 1) << 16 | code);
        w.insert(w.end(), operands);
    }
};
}   // namespace detail

/// in: a fragment module. out: the same with the lookup added, when the hemisphere ambient is in it (true); else out is left
/// alone and *why says what was missing (a program with no such ambient: about half of them, and no fault)
inline bool patch(const std::vector<uint32_t>& in, std::vector<uint32_t>& out, const char** why = nullptr) {
    using namespace detail;
    const char* dummy;
    const char*& reason = why ? *why : dummy;
    const size_t n = in.size();
    if (n < 6 || in[0] != kMagic) return reason = "not SPIR-V", false;
    uint32_t bound = in[3];

    struct Chain { uint32_t base, last; size_t indices; };
    std::unordered_map<uint32_t, uint32_t> constants;   // (32-bit integer constants: id -> value)
    std::unordered_map<uint32_t, Chain> chains;         // (access chains: id -> the variable and the last index's id)
    std::unordered_map<uint32_t, uint32_t> loads;       // (loads: id -> pointer)
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> adds;
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> ints;      // (id -> width, signed)
    uint32_t glsl = 0, f32 = 0, s32 = 0, f32x2 = 0, f32x4 = 0, s32x2 = 0, image = 0, sampled = 0, sampled_ptr = 0,
             in_f32x4_ptr = 0, frag_coord = 0, f32_zero = 0, s32_zero = 0;
    size_t entry_at = 0, last_capability_end = 0, last_decorate_end = 0, first_function = 0;
    bool image_query = false, fragment = false;
    // (a place the lookup's value goes in: at a hemisphere term (added), or at the sum it is the last operand of (a share
    // replaced); a hemisphere term whose sum was found is left as it is)
    struct Match { size_t at; uint32_t channel; bool sum; };
    std::vector<Match> matches;
    std::unordered_map<uint32_t, size_t> hemi;   // (a hemisphere term's id -> its match)

    for (size_t at = 5; at < n;) {
        const uint32_t count = in[at] >> 16, code = in[at] & 0xffff;
        if (!count || at + count > n) return reason = "a broken instruction", false;
        const uint32_t* a = &in[at];
        switch (code) {
        case OpCapability:
            if (a[1] == kCapImageQuery) image_query = true;
            last_capability_end = at + count;
            break;
        case OpExtInstImport:
            if (count >= 6 && !std::memcmp(&a[2], "GLSL.std.450", 12)) glsl = a[1];
            break;
        case OpEntryPoint:
            if (entry_at) return reason = "more than one entry point", false;
            entry_at = at, fragment = a[1] == kFragment;
            break;
        case OpDecorate:
            if (count == 4 && a[2] == kBuiltIn && a[3] == kFragCoord) frag_coord = a[1];
            last_decorate_end = at + count;
            break;
        case OpMemberDecorate: last_decorate_end = at + count; break;
        case OpTypeFloat:
            if (a[2] == 32) f32 = a[1];
            break;
        case OpTypeInt:
            ints[a[1]] = {a[2], a[3]};
            if (a[2] == 32 && a[3] == 1) s32 = a[1];
            break;
        case OpTypeVector:
            if (f32 && a[2] == f32 && a[3] == 2) f32x2 = a[1];
            if (f32 && a[2] == f32 && a[3] == 4) f32x4 = a[1];
            if (s32 && a[2] == s32 && a[3] == 2) s32x2 = a[1];
            break;
        case OpTypeImage:   // (a plain sampled 2D float image: 2D, no depth, not arrayed, one sample, sampled, no format)
            if (count == 9 && f32 && a[2] == f32 && a[3] == 1 && a[4] == 0 && a[5] == 0 && a[6] == 0 && a[7] == 1 && a[8] == 0)
                image = a[1];
            break;
        case OpTypeSampledImage:
            if (image && a[2] == image) sampled = a[1];
            break;
        case OpTypePointer:
            if (a[2] == kUniformConstant && sampled && a[3] == sampled) sampled_ptr = a[1];
            if (a[2] == kInput && f32x4 && a[3] == f32x4) in_f32x4_ptr = a[1];
            break;
        case OpConstant:
            if (count == 4) {
                if (ints.count(a[1])) constants[a[2]] = a[3];
                if (a[1] == f32 && a[3] == 0) f32_zero = a[2];
                if (a[1] == s32 && a[3] == 0) s32_zero = a[2];
            }
            break;
        case OpFunction:
            if (!first_function) first_function = at;
            break;
        case OpAccessChain:
            if (count >= 5) chains[a[2]] = {a[3], a[count - 1], (size_t)count - 4};
            break;
        case OpLoad: loads[a[2]] = a[3]; break;
        case OpFAdd: adds[a[2]] = {a[3], a[4]}; break;
        case OpExtInst:
            if (count == 8 && glsl && a[3] == glsl && a[4] == kFma) {
                // (the sum: an fma whose last operand is a hemisphere term found before it)
                if (const auto h = hemi.find(a[7]); h != hemi.end()) {
                    const uint32_t channel = matches[h->second].channel;
                    if (matches[h->second].at) {      // (its first sum; another fma of it later is left alone)
                        matches[h->second].at = 0;    // (the hemisphere term itself is left as it is)
                        matches.push_back({at, channel, true});
                    }
                    break;
                }
                // (the hemisphere term: the ground colour's word as the fma's last operand, loaded as a float; before it
                // the sky's less the ground's)
                const auto word_of = [&](uint32_t id, uint32_t* base) -> uint32_t {
                    const auto l = loads.find(id);
                    if (l == loads.end()) return ~0u;
                    const auto c = chains.find(l->second);
                    if (c == chains.end() || c->second.indices != 2) return ~0u;
                    const auto k = constants.find(c->second.last);
                    if (k == constants.end()) return ~0u;
                    *base = c->second.base;
                    return k->second;
                };
                uint32_t ground_base = 0, sky_base = 0;
                const uint32_t ground = word_of(a[7], &ground_base);
                if (ground < kGround || ground >= kGround + 3) break;
                const auto d = adds.find(a[6]);
                if (d == adds.end()) break;
                const uint32_t sky = kSky + (ground - kGround);
                if ((word_of(d->second.first, &sky_base) != sky || sky_base != ground_base) &&
                    (word_of(d->second.second, &sky_base) != sky || sky_base != ground_base))
                    break;
                hemi[a[2]] = matches.size();
                matches.push_back({at, ground - kGround, false});
            }
            break;
        }
        at += count;
    }
    if (!fragment || !entry_at) return reason = "not a fragment module", false;
    if (matches.empty()) return reason = "no hemisphere ambient", false;
    {
        bool have[3]{};
        for (const Match& m : matches) have[m.channel] = true;
        if (!have[0] || !have[1] || !have[2]) return reason = "the hemisphere ambient not in three channels", false;
    }
    if (!f32 || !first_function || !last_decorate_end || !last_capability_end) return reason = "no float type or no function", false;
    std::unordered_map<size_t, Match> places;   // (by the instruction's place)
    for (const Match& m : matches)
        if (m.at) places[m.at] = m;

    // ---- what the lookup needs that the module has not: each made once, in the order the types depend on each other ----
    std::vector<uint32_t> types;
    Out ty{types};
    bool new_frag_coord = false;
    if (!f32x2) ty.op(OpTypeVector, {f32x2 = bound++, f32, 2});
    if (!f32x4) ty.op(OpTypeVector, {f32x4 = bound++, f32, 4});
    if (!s32) ty.op(OpTypeInt, {s32 = bound++, 32, 1});
    if (!s32x2) ty.op(OpTypeVector, {s32x2 = bound++, s32, 2});
    if (!image) ty.op(OpTypeImage, {image = bound++, f32, 1, 0, 0, 0, 1, 0});
    if (!sampled) ty.op(OpTypeSampledImage, {sampled = bound++, image});
    if (!sampled_ptr) ty.op(OpTypePointer, {sampled_ptr = bound++, kUniformConstant, sampled});
    if (!f32_zero) ty.op(OpConstant, {f32, f32_zero = bound++, 0});
    if (!s32_zero) ty.op(OpConstant, {s32, s32_zero = bound++, 0});
    if (!frag_coord) {
        if (!in_f32x4_ptr) ty.op(OpTypePointer, {in_f32x4_ptr = bound++, kInput, f32x4});
        ty.op(OpVariable, {in_f32x4_ptr, frag_coord = bound++, kInput});
        new_frag_coord = true;
    }
    const uint32_t gi = bound++, gi_added = bound++;   // (scale, binding 0; added, binding 1)
    ty.op(OpVariable, {sampled_ptr, gi, kUniformConstant});
    ty.op(OpVariable, {sampled_ptr, gi_added, kUniformConstant});

    out.clear();
    out.reserve(n + types.size() + matches.size() * 64 + 48);
    Out o{out};
    out.insert(out.end(), in.begin(), in.begin() + 5);
    uint32_t texel = 0, texel_added = 0;   // (the lookups' values in this block, once made: the channels share a block)
    for (size_t at = 5; at < n;) {
        const uint32_t count = in[at] >> 16, code = in[at] & 0xffff;
        if (at == first_function) out.insert(out.end(), types.begin(), types.end());
        if (code == OpLabel) texel = texel_added = 0;
        const auto place = places.find(at);
        if (at == entry_at) {   // (SPIR-V 1.4 on: every global the entry point uses is in its interface)
            const uint32_t more = new_frag_coord ? 3 : 2;
            out.push_back((count + more) << 16 | code);
            out.insert(out.end(), in.begin() + at + 1, in.begin() + at + count);
            out.push_back(gi), out.push_back(gi_added);
            if (new_frag_coord) out.push_back(frag_coord);
        } else if (place != places.end()) {
            const Match& m = place->second;
            const uint32_t result = in[at + 2], inner = bound++;
            out.insert(out.end(), in.begin() + at, in.begin() + at + count);
            out[out.size() - count + 2] = inner;   // (the game's own value under a new name; its name goes to the new one)
            if (!texel) {
                const uint32_t fc = bound++, xy = bound++, si = bound++, im = bound++, size = bound++, sizef = bound++, uv = bound++,
                               si2 = bound++;
                o.op(OpLoad, {f32x4, fc, frag_coord});
                o.op(OpVectorShuffle, {f32x2, xy, fc, fc, 0, 1});
                o.op(OpLoad, {sampled, si, gi});
                o.op(OpImage, {image, im, si});
                o.op(OpImageQuerySizeLod, {s32x2, size, im, s32_zero});
                o.op(OpConvertSToF, {f32x2, sizef, size});
                o.op(OpFDiv, {f32x2, uv, xy, sizef});
                o.op(OpImageSampleExplicitLod, {f32x4, texel = bound++, si, uv, kLod, f32_zero});
                o.op(OpLoad, {sampled, si2, gi_added});
                o.op(OpImageSampleExplicitLod, {f32x4, texel_added = bound++, si2, uv, kLod, f32_zero});
            }
            const uint32_t more = bound++;
            o.op(OpCompositeExtract, {f32, more, texel_added, m.channel});
            if (m.sum) {
                const uint32_t scale = bound++, scaled = bound++, sum = bound++;
                o.op(OpCompositeExtract, {f32, scale, texel, m.channel});
                o.op(OpFMul, {f32, scaled, inner, scale});
                o.op(OpFAdd, {f32, sum, scaled, more});
                o.op(OpExtInst, {f32, result, glsl, kFMax, sum, f32_zero});
            } else {
                o.op(OpFAdd, {f32, result, inner, more});
            }
        } else {
            out.insert(out.end(), in.begin() + at, in.begin() + at + count);
        }
        at += count;
        if (at == last_capability_end && !image_query) o.op(OpCapability, {kCapImageQuery});
        if (at == last_decorate_end) {
            o.op(OpDecorate, {gi, kDescriptorSet, kSet});
            o.op(OpDecorate, {gi, kBinding, 0});
            o.op(OpDecorate, {gi_added, kDescriptorSet, kSet});
            o.op(OpDecorate, {gi_added, kBinding, 1});
            if (new_frag_coord) o.op(OpDecorate, {frag_coord, kBuiltIn, kFragCoord});
        }
    }
    out[3] = bound;
    return true;
}

}   // namespace rt_gi_spirv
