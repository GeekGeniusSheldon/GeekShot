#include "LongshotColor.fxh"

texture Scene : COLOR;
texture SceneDepth : DEPTH;
sampler SceneSampler { Texture = Scene; };
sampler DepthSampler { Texture = SceneDepth; MinFilter = POINT; MagFilter = POINT; };

void Fullscreen(uint id : SV_VertexID, out float4 position : SV_Position, out float2 uv : TEXCOORD0)
{
    uv = float2((id << 1) & 2, id & 2);
    position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 DepthView(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float d = tex2D(DepthSampler, uv).r;
    float shade = pow(saturate(d), 20.0);
    return float4(shade, shade, shade, 1.0);
}

float4 DepthHaze(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float d = tex2D(DepthSampler, uv).r;
    float4 scene = tex2D(SceneSampler, uv);
    float3 grade = lerp(GradeInput(scene.rgb), float3(0.57, 0.68, 0.77), 0.19 * smoothstep(0.985, 1.0, d));
    scene.rgb = GradeOutput(grade, scene.rgb);
    return scene;
}

technique LongshotDepthView { pass { VertexShader = Fullscreen; PixelShader = DepthView; } }
technique LongshotDepthHaze { pass { VertexShader = Fullscreen; PixelShader = DepthHaze; } }
