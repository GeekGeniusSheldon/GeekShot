#version 450
// Picture adjustment's one pass (game/mods/colour-adjust, docs/modding/gfx.md#output-effects): brightness, contrast,
// gamma and saturation over the finished picture, for a screen that shows the game too dark, too flat or too dull. Run
// after the CRT filter and before Colour vision's correction. The grade is taken in light, with the picture's white at 1:
//  - On the SDR picture (hdr 0) its colours are as the display shows them, sRGB-encoded: they are decoded to light,
//    graded and encoded again.
//  - While the game presents HDR (hdr 1, the effect asks for nits) the picture is linear light in nits: it is divided by
//    the paper white, graded and multiplied back, so the sliders move the same way. The most it may reach is the HDR
//    peak (peakNits over paperWhite); SDR's is white.
// brightness is in stops (0 as it is), contrast and saturation are factors (1 as it is) and gamma the exponent the
// display's gamma is moved by (1 as it is, above 1 lifts the middle tones with black and white kept). The mod makes no
// effect while all four are as they are. In order:
//  1. brightness, as a factor on the light;
//  2. contrast, in log light around mid grey (black stays black: no cut-off near it);
//  3. gamma, on the luminance with one scale for the three channels, so a colour keeps its hue and, in HDR, the
//     highlights above white are left as they are;
//  4. when brightness or contrast can push light past the most the screen shows: a roll-off of the brightest channel
//     above 80% of that most, in log light, that puts the brightest light the grade can make exactly on it, so white
//     stays white, no channel clips on its own and bright tones stay apart instead of clipping together (light above
//     that most, an HDR input past the peak, goes on rising, slowly and in order);
//  5. saturation, last, moved away from grey as far as the gamut that is left allows, so it never brightens or darkens
//     a colour: the luminance the roll-off left is the one that stays.
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(location = 0) out vec4 colour;
layout(push_constant) uniform Params {
    vec4 OutputSize;    // the output: width, height, 1/width, 1/height
    float hdr;          // 1: nits
    float paperWhite;   // SDR white's nits in HDR
    float peakNits;     // the HDR peak in nits (80 in SDR)
    float brightness;   // stops: 0 as it is, 1 twice as bright
    float contrast;     // 1 as it is, around mid grey
    float saturation;   // 1 as it is, 0 grey
    float gamma;        // 1 as it is, above 1 lifts the middle tones
} pc;

// (the SDR picture's sRGB curve, exact: linear near black, a 2.4 power above)
vec3 srgb_decode(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));
}
vec3 srgb_encode(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, greaterThan(c, vec3(0.0031308)));
}

void main() {
    const bool hdr = pc.hdr > 0.5;
    // (luma: Rec.2020's weights for the HDR picture's primaries, Rec.709's (sRGB's) for SDR)
    const vec3 weights = hdr ? vec3(0.2627, 0.6780, 0.0593) : vec3(0.2126, 0.7152, 0.0722);
    const vec4 pixel = hdr ? vec4(texelFetch(picture, ivec2(gl_FragCoord.xy), 0).rgb, 1.0)
                           : textureLod(picture, gl_FragCoord.xy * pc.OutputSize.zw, 0.0);
    // (the most light the screen shows, in the picture's white: 1 in SDR, the peak over the paper white in HDR)
    const float limit = hdr ? max(pc.peakNits / pc.paperWhite, 1.0) : 1.0;
    vec3 c = hdr ? max(pixel.rgb, vec3(0.0)) / pc.paperWhite : srgb_decode(pixel.rgb);

    // 1, 2: brightness and contrast (a power of the light, zero to zero)
    c *= exp2(pc.brightness);
    const float grey = 0.18;
    c = grey * pow(c / grey, vec3(pc.contrast));

    // 3: gamma on the luminance, below white; one scale for the channels keeps the colour. In SDR the scale stops
    // where a channel would pass white, so a lifted colour is not clipped into another hue.
    float y = dot(c, weights);
    if (y > 1e-12 && y < 1.0) {
        float s = pow(y, 1.0 / pc.gamma) / y;
        if (!hdr && s > 1.0) {
            s = max(1.0, min(s, 1.0 / max(max(c.r, c.g), max(c.b, 1e-9))));
        }
        c *= s;
    }

    // 4: the roll-off of the highest lights, only where brightness or contrast can raise the light past the limit. It goes
    // by the brightest channel, so a saturated colour rolls off too instead of one channel clipping on its own, and
    // the three are scaled together (the colour keeps its hue). `top` is the most the grade can make of the brightest
    // light there is (the limit itself): from 80% of the limit up, a power of the level takes [knee, top] to
    // [knee, limit]. So the brightest light lands on the limit exactly (a white stays white, however little
    // Brightness there is), the tones between stay apart in log light, and as Brightness or Contrast go back to their
    // defaults top falls to the limit and the curve to the identity. Light above the top (an HDR input past the peak)
    // goes on rising, slowly and in order: nothing is cut off at the limit.
    if (pc.brightness > 0.0 || pc.contrast > 1.0) {
        const float top = grey * pow(exp2(pc.brightness) * limit / grey, pc.contrast);
        const float knee = 0.8 * limit;
        const float level = max(c.r, max(c.g, c.b));
        if (top > limit && level > knee) {
            const float lift = log(limit / knee) / log(top / knee);
            c *= knee * pow(level / knee, lift) / level;
        }
    }
    // 5: saturation, last, so the roll-off above has already put the brightest light where it goes: away from grey only as
    // far as the gamut that is left allows (no negative channel; none past white in SDR, none past the peak in HDR),
    // so the luminance stays. A colour already past that (an HDR input past the peak) is not moved
    y = dot(c, weights);
    const vec3 chroma = c - y;
    float k = pc.saturation;
    if (k > 1.0) {
        k = min(k, y / max(-min(chroma.r, min(chroma.g, chroma.b)), 1e-9));
        k = min(k, (limit - y) / max(max(chroma.r, max(chroma.g, chroma.b)), 1e-9));
        k = max(k, 1.0);
    }
    c = max(y + k * chroma, vec3(0.0));

    colour = hdr ? vec4(c * pc.paperWhite, 1.0) : vec4(srgb_encode(c), pixel.a);
}
