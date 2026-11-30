#version 450
// (longshot) The painter's radial gradient (gpu/vk/vk_paint.cpp List::AddGradient: UI's GRADIENT quads): its two colours
// mixed in sRGB encoding by (1 - t^2)^2, t the pixel's distance from the centre in radii (the vertex's uv), made what the
// target wants and dithered by half of its step either way (interleaved gradient noise), so a faint, wide gradient shows
// no bands. Worked out in full precision here: the painter's 8-bit vertex colours are for flat shapes. The CPU reference
// is game/crates/ui/src/reference.rs `gradient`.
layout(push_constant) uniform P {
    layout(offset = 16) vec4 centre;   // (sRGB-encoded, straight alpha)
    vec4 outside;                      // (likewise)
    vec4 target;   // x: 0 an sRGB-encoded image, 1 an sRGB view (linear written), 2 HDR10; y: its paper white, nits; z: its step
} pc;
layout(location = 0) in vec4 v_col;   // (the alpha alone: the list's fades and the quad's fringe)
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_col;

vec3 linear_of(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045))); }
// (as vk_paint.cpp hdr10_of: Rec. 709 to Rec. 2020, 1 the paper white, ST 2084)
vec3 hdr10_of(vec3 c, float white) {
    const mat3 to2020 = mat3(0.6274, 0.0691, 0.0164, 0.3293, 0.9195, 0.0880, 0.0433, 0.0114, 0.8956);
    const vec3 y = pow(clamp(to2020 * linear_of(c) * white / 10000.0, 0.0, 1.0), vec3(0.1593017578125));
    return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), vec3(78.84375));
}

void main() {
    const float u = max(1.0 - dot(v_uv, v_uv), 0.0);
    const vec4 m = mix(vec4(pc.outside.rgb * pc.outside.a, pc.outside.a), vec4(pc.centre.rgb * pc.centre.a, pc.centre.a), u * u);
    vec3 c = m.a > 0.0 ? m.rgb / m.a : vec3(0.0);
    if (pc.target.x > 1.5) c = hdr10_of(c, pc.target.y);
    const float noise = fract(52.982918 * fract(dot(floor(gl_FragCoord.xy), vec2(0.06711056, 0.00583715)))) - 0.5;
    c = clamp(c + noise * pc.target.z, 0.0, 1.0);
    if (pc.target.x > 0.5 && pc.target.x < 1.5) c = linear_of(c);   // (the view encodes it again, the dither with it)
    o_col = vec4(c, m.a * v_col.a);
}
