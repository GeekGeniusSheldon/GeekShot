#version 450
// (longshot) The painter's colour (gpu/vk/vk_paint.cpp): the vertex's times its texture's. Coverage textures (glyphs) are R8
// images seen through a view swizzled to (1, 1, 1, R): white, their coverage as alpha. Blended straight alpha over the target.
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec4 v_col;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_col;
// Conversion in vk_paint.cpp. The finished pause surface is premultiplied. Uploaded images have straight alpha.
layout(constant_id = 0) const int conversion = 0;
layout(constant_id = 1) const int premultiplied = 0;
const int srgb_to_linear = 1, pq_to_linear = 2, pq_to_srgb = 3, linear_to_srgb = 4;
const int srgb_to_pq = 5, linear_to_pq = 6, rescale_pq = 7;
layout(push_constant) uniform P {
    layout(offset = 16) float white; // paper white in nits, or new / old for rescale_pq
} pc;

// ST 2084 in Rec. 2020, as in the painter's hdr10_of.
vec3 nits_from_pq(vec3 pq) {
    vec3 p = pow(pq, vec3(1.0 / 78.84375));
    return 10000.0 * pow(max(p - 0.8359375, 0.0) / (18.8515625 - 18.6875 * p), vec3(1.0 / 0.1593017578125));
}
vec3 pq_from_nits(vec3 nits) {
    vec3 y = pow(nits / 10000.0, vec3(0.1593017578125));
    return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), vec3(78.84375));
}

void main() {
    vec4 ink = texture(tex, v_uv);
    if (conversion != 0 && ink.a > 0.0) {
        const mat3 to709 = mat3(1.6605, -0.1246, -0.0182, -0.5876, 1.1329, -0.1006, -0.0728, -0.0083, 1.1187);
        const mat3 to2020 = mat3(0.6274, 0.0691, 0.0164, 0.3293, 0.9195, 0.0880, 0.0433, 0.0114, 0.8956);
        vec3 c = premultiplied == 0 ? ink.rgb : clamp(ink.rgb / ink.a, 0.0, 1.0);
        if (conversion == srgb_to_linear || conversion == srgb_to_pq)
            c = mix(pow((c + 0.055) / 1.055, vec3(2.4)), c / 12.92, lessThanEqual(c, vec3(0.04045)));
        if (conversion == srgb_to_pq || conversion == linear_to_pq)
            c = pq_from_nits(to2020 * c * pc.white);
        if (conversion == rescale_pq)
            c = pq_from_nits(nits_from_pq(c) * pc.white);
        if (conversion == pq_to_linear || conversion == pq_to_srgb)
            c = clamp(to709 * nits_from_pq(c) / pc.white, 0.0, 1.0);
        if (conversion == pq_to_srgb || conversion == linear_to_srgb)
            c = mix(1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, 12.92 * c, lessThanEqual(c, vec3(0.0031308)));
        ink.rgb = premultiplied == 0 ? c : c * ink.a;
    }
    o_col = v_col * ink;
}
