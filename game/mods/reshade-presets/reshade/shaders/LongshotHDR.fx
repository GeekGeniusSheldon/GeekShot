texture Scene : COLOR;
sampler SceneSampler { Texture = Scene; };

void Fullscreen(uint id : SV_VertexID, out float4 position : SV_Position, out float2 uv : TEXCOORD0)
{
    uv = float2((id << 1) & 2, id & 2);
    position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 Grade(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 color = tex2D(SceneSampler, uv);
    float luma = dot(color.rgb, float3(0.2126, 0.7152, 0.0722));
    float lowest = min(color.r, min(color.g, color.b));
    float amount = min(0.12, max(0.0, lowest) / max(luma - lowest, 0.00001));
    color.rgb += (color.rgb - luma.xxx) * amount;
    return color;
}

technique LongshotHDRVibrance
{
    pass { VertexShader = Fullscreen; PixelShader = Grade; }
}
