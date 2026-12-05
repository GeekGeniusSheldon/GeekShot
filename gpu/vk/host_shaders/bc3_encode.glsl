// NOT a Nintendo file, and nothing in it comes from the game. Longshot's BC3, BC1 and BC5 encoder of a 4x4 block's texels
// (packed R | G << 8 | B << 16 | A << 24 in px), as bc3_from_texels.comp describes it: #included by it and by the ASTC
// decoder built with ASTC_TO_BC, after their `blocks` buffer of 16-byte units.

uint px[16];

vec3 rgb_of(uint v) { return vec3(float(v & 0xFFu), float((v >> 8u) & 0xFFu), float((v >> 16u) & 0xFFu)); }
float alpha_of(uint v) { return float(v >> 24u); }

// A 5- or 6-bit channel's value as the decoder expands it (bit replication)
float expand5(uint q) { return float((q << 3u) | (q >> 2u)); }
float expand6(uint q) { return float((q << 2u) | (q >> 4u)); }
vec3 expand565(uint c) { return vec3(expand5(c >> 11u), expand6((c >> 5u) & 63u), expand5(c & 31u)); }

// The 5-6-5 colour nearest c (rounding each channel; the bit-replicated expansion is within a step of linear)
uint quant565(vec3 c) {
    const uvec3 q = uvec3(clamp(round(c * vec3(31.0 / 255.0, 63.0 / 255.0, 31.0 / 255.0)), vec3(0.0), vec3(31.0, 63.0, 31.0)));
    return q.r << 11u | q.g << 5u | q.b;
}

// The texels' indices for endpoints c0, c1 (the four colours evenly on the line between them: each texel the step nearest its
// projection)
uint fit_indices(uint c0, uint c1) {
    const vec3 e0 = expand565(c0), d = expand565(c1) - e0;
    const float k = 3.0 / max(dot(d, d), 1e-6);
    uint idx = 0u;
    for (uint i = 0u; i < 16u; i++) {
        const vec3 p = rgb_of(px[i]) - e0;
        const float j = clamp(round(dot(p, d) * k), 0.0, 3.0);
        // (step 0 is c0, code 0; step 3 c1, code 1; steps 1 and 2 the 2/3 and 1/3 points of c0, codes 2 and 3)
        const uint code = j == 0.0 ? 0u : j == 3.0 ? 1u : uint(j) + 1u;
        idx |= code << (2u * i);
    }
    return idx;
}

uvec2 encode_color() {
    vec3 lo = vec3(255.0), hi = vec3(0.0), mean = vec3(0.0);
    for (uint i = 0u; i < 16u; i++) {
        const vec3 p = rgb_of(px[i]);
        lo = min(lo, p), hi = max(hi, p), mean += p;
    }
    mean *= 1.0 / 16.0;
    uint c0, c1, idx;
    if (all(equal(lo, hi))) {
        c0 = c1 = quant565(lo), idx = 0u;
    } else {
        float xx = 0.0, xy = 0.0, xz = 0.0, yy = 0.0, yz = 0.0, zz = 0.0;
        for (uint i = 0u; i < 16u; i++) {
            const vec3 d = rgb_of(px[i]) - mean;
            xx += d.x * d.x, xy += d.x * d.y, xz += d.x * d.z, yy += d.y * d.y, yz += d.y * d.z, zz += d.z * d.z;
        }
        vec3 axis = hi - lo;
        for (int it = 0; it < 2; it++) {
            const vec3 n = vec3(xx * axis.x + xy * axis.y + xz * axis.z, xy * axis.x + yy * axis.y + yz * axis.z,
                                xz * axis.x + yz * axis.y + zz * axis.z);
            const float m = max(max(abs(n.x), abs(n.y)), abs(n.z));
            if (m < 1e-6) break;
            axis = n / m;
        }
        if (dot(axis, axis) < 1e-12) axis = vec3(0.299, 0.587, 0.114);
        axis = normalize(axis);
        float tmin = 1e30, tmax = -1e30;
        for (uint i = 0u; i < 16u; i++) {
            const float t = dot(rgb_of(px[i]) - mean, axis);
            tmin = min(tmin, t), tmax = max(tmax, t);
        }
        c0 = quant565(mean + axis * tmax);
        c1 = quant565(mean + axis * tmin);
        idx = fit_indices(c0, c1);
    }
    // (BC3's colour block is always the four-colour one, which needs c0 > c1: swapping the endpoints swaps codes 0 and 1, 2 and 3;
    // equal endpoints decode every code but 0 as something else, so all texels take code 0)
    if (c0 < c1) {
        const uint t = c0;
        c0 = c1, c1 = t;
        idx ^= 0x55555555u;
    } else if (c0 == c1) {
        idx = 0u;
    }
    return uvec2(c0 | c1 << 16u, idx);
}

// BC1 (RX_VK_ASTC_BC1) holds textures of opaque ASTC blocks, but for the error blocks the decoder writes as transparent black:
// a block with a texel of alpha under 128 takes BC1's three-colour form (c0 <= c1: c0, c1, their middle, and transparent
// black, code 3), so those stay transparent. The endpoints: the corners of the other texels' bounding box
bool any_transparent() {
    for (uint i = 0u; i < 16u; i++)
        if (alpha_of(px[i]) < 128.0) return true;
    return false;
}
uvec2 encode_punch_through() {
    vec3 lo = vec3(255.0), hi = vec3(0.0);
    for (uint i = 0u; i < 16u; i++) {
        if (alpha_of(px[i]) < 128.0) continue;
        const vec3 p = rgb_of(px[i]);
        lo = min(lo, p), hi = max(hi, p);
    }
    lo = min(lo, hi);   // (no other texel: black)
    const uint c0 = quant565(lo), c1 = quant565(hi);   // (rounded channel by channel, lo <= hi: c0 <= c1)
    const vec3 e0 = expand565(c0), d = expand565(c1) - e0;
    const float k = 2.0 / max(dot(d, d), 1e-6);
    uint idx = 0u;
    for (uint i = 0u; i < 16u; i++) {
        uint code = 3u;
        if (alpha_of(px[i]) >= 128.0) {
            const float j = clamp(round(dot(rgb_of(px[i]) - e0, d) * k), 0.0, 2.0);
            code = j == 0.0 ? 0u : j == 2.0 ? 1u : 2u;
        }
        idx |= code << (2u * i);
    }
    return uvec2(c0 | c1 << 16u, idx);
}

// The alpha block for endpoints a0, a1 (a0 > a1: eight values; else six, then 0 and 255), its indices and summed squared error
uvec2 fit_alpha(uint a0, uint a1, out float err) {
    const bool eight = a0 > a1;
    const float f0 = float(a0), f1 = float(a1), steps = eight ? 7.0 : 5.0, span = f1 - f0;
    uvec2 bits = uvec2(a0 | a1 << 8u, 0u);
    err = 0.0;
    for (uint i = 0u; i < 16u; i++) {
        const float a = alpha_of(px[i]);
        const float s = span == 0.0 ? 0.0 : clamp(round((a - f0) / span * steps), 0.0, steps);
        uint code = s == 0.0 ? 0u : s == steps ? 1u : uint(s) + 1u;
        float d = abs(a - mix(f0, f1, s / steps));
        if (!eight) {
            if (a < d) d = a, code = 6u;
            if (255.0 - a < d) d = 255.0 - a, code = 7u;
        }
        err += d * d;
        const uint at = 16u + 3u * i;   // (texel i's three bits, from bit 16 of the 64-bit block)
        if (at < 32u) {
            bits.x |= code << at;
            if (at > 29u) bits.y |= code >> (32u - at);
        } else {
            bits.y |= code << (at - 32u);
        }
    }
    return bits;
}

uvec2 encode_alpha() {
    float lo = 255.0, hi = 0.0, lo_mid = 255.0, hi_mid = 0.0;
    bool ends = false;
    for (uint i = 0u; i < 16u; i++) {
        const float a = alpha_of(px[i]);
        lo = min(lo, a), hi = max(hi, a);
        if (a == 0.0 || a == 255.0) ends = true;
        else lo_mid = min(lo_mid, a), hi_mid = max(hi_mid, a);
    }
    if (lo == hi) return uvec2(uint(lo) | uint(lo) << 8u, 0u);
    float err8;
    uvec2 best = fit_alpha(uint(hi), uint(lo), err8);
    if (ends && err8 > 0.0) {
        const bool mids = lo_mid <= hi_mid;
        float err6;
        const uvec2 six = fit_alpha(mids ? uint(lo_mid) : 0u, mids ? uint(hi_mid) : 0u, err6);
        if (err6 < err8) best = six;
    }
    return best;
}

/// The block of the 16 texels in px, in `mode` (0 BC3, 1 BC1: two blocks a 16-byte unit, each lane writing its own half, 2 BC5),
/// at block `at` from out_offset's 16-byte unit
void bc_store(uint mode, uint out_offset, uint at) {
    if (mode == 2u) {   // (the alpha's block, then the red's, from the texels with their red in the alpha's place)
        const uvec2 alpha = encode_alpha();
        for (uint k = 0u; k < 16u; k++) px[k] = (px[k] & 0x00FFFFFFu) | (px[k] << 24u);
        blocks[out_offset + at] = uvec4(encode_alpha(), alpha);
        return;
    }
    if (mode == 1u) {
        const uvec2 color = any_transparent() ? encode_punch_through() : encode_color();
        if ((at & 1u) == 0u) blocks[out_offset + (at >> 1u)].xy = color;
        else blocks[out_offset + (at >> 1u)].zw = color;
        return;
    }
    const uvec2 alpha = encode_alpha();
    const uvec2 color = encode_color();
    blocks[out_offset + at] = uvec4(alpha, color);
}
