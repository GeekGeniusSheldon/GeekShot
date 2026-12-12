#version 450
// Lottes samples the same SDR raster texels for many beam and bloom taps. Decode each stored code once.
layout(set = 0, binding = 0) uniform sampler2D src;
layout(location = 0) out vec4 color;

void main() {
    vec3 c = texelFetch(src, ivec2(gl_FragCoord.xy), 0).rgb;
    color = vec4(mix(pow((c + 0.055) / 1.055, vec3(2.4)), c / 12.92, lessThanEqual(c, vec3(0.04045))), 1.0);
}
