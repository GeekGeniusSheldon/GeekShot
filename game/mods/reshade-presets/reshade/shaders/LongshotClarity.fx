#include "LongshotColor.fxh"

texture BackBuffer : COLOR;
sampler BackBufferSampler { Texture = BackBuffer; };
uniform float Exposure = 1.0;
uniform float2 Levels = float2(0.0, 255.0);
uniform float3 Lift = float3(1.0, 1.0, 1.0);
uniform float3 Gamma = float3(1.0, 1.0, 1.0);
uniform float3 Gain = float3(1.0, 1.0, 1.0);
uniform float Contrast = 0.0;
uniform float Saturation = 1.0;
uniform float Vibrance = 0.0;
uniform float Film = 0.0;
uniform float Sharpness = 0.0;

void Fullscreen(uint id : SV_VertexID, out float4 position : SV_Position, out float2 uv : TEXCOORD0)
{
    uv = float2((id << 1) & 2, id & 2);
    position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 Grade(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    const float3 weights = float3(0.2126, 0.7152, 0.0722);
    float4 scene = tex2D(BackBufferSampler, uv);
    float3 rgb = GradeInput(scene.rgb);
    if (Sharpness > 0.0) {
        const float2 texel = float2(BUFFER_RCP_WIDTH, BUFFER_RCP_HEIGHT);
        float3 average = GradeInput(tex2D(BackBufferSampler, uv + float2(texel.x, 0.0)).rgb);
        average += GradeInput(tex2D(BackBufferSampler, uv - float2(texel.x, 0.0)).rgb);
        average += GradeInput(tex2D(BackBufferSampler, uv + float2(0.0, texel.y)).rgb);
        average += GradeInput(tex2D(BackBufferSampler, uv - float2(0.0, texel.y)).rgb);
        rgb += clamp(dot(rgb - 0.25 * average, weights) * Sharpness, -0.045, 0.045);
    }

    // Exposure in display space with a shoulder that keeps white at white.
    rgb = saturate(rgb);
    rgb = rgb * Exposure / (1.0 + (Exposure - 1.0) * rgb);
    rgb = saturate((255.0 * rgb - Levels.x) / (Levels.y - Levels.x));
    rgb = saturate((rgb + 0.5 * (Lift - 1.0) * (1.0 - rgb)) * Gain);
    rgb = pow(rgb, 1.0 / Gamma);

    float luma = dot(rgb, weights);
    float centered = luma - 0.5;
    float contrastLuma = 0.5 + centered / (0.5 + abs(centered));
    rgb += (contrastLuma - luma) * Contrast;
    float filmLuma = luma * luma * (3.0 - 2.0 * luma);
    rgb += (filmLuma - luma) * Film;
    luma = dot(rgb, weights);
    float spread = max(rgb.r, max(rgb.g, rgb.b)) - min(rgb.r, min(rgb.g, rgb.b));
    float3 grade = saturate(lerp(luma.xxx, rgb, Saturation * (1.0 + Vibrance * (1.0 - saturate(spread)))));
    scene.rgb = GradeOutput(grade, scene.rgb);
    return scene;
}

technique LongshotClarity
{
    pass { VertexShader = Fullscreen; PixelShader = Grade; }
}
