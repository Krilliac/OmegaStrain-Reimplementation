// Project-authored textured 3D mesh vertex shader.
//
// SDL GPU HLSL binding convention (D3D12/DXIL): a vertex uniform buffer lives in
// register space1; vertex inputs are addressed as TEXCOORDn by attribute
// location (location 0 -> TEXCOORD0, location 1 -> TEXCOORD1, location 2 ->
// TEXCOORD2, location 3 -> TEXCOORD3), matching the textured mesh pipeline's
// vertex buffers (slot 0 = float3 position, slot 1 = float3 per-instance color,
// slot 2 = float2 per-vertex UV, slot 3 = float3 per-vertex RGB tint color).
// Compiled to DXIL via tools/compile_shaders.ps1 into
// native/apps/openomega/sdl_shaders/*.dxil.h so ordinary builds need no shader
// compiler.
//
// Per-vertex UVs and optional per-vertex tint colors (defaulting to white
// (1, 1, 1) on upload when omitted) are passed straight through to the pixel
// stage alongside the object-space position, which feeds a project-authored
// derivative-based key light for 3D diagnostic readability. This assigns no
// retail lighting, material, or combiner semantics.

cbuffer UBO : register(b0, space1)
{
    float4x4 ModelViewProj;
    float4 CutoutFade; // xyz object-space focus, w radius. Zero disables it.
    float4 MeshLighting; // x = 1 for prelit vertex colors, zero for the diagnostic light.
};

struct VSInput
{
    float3 Position : TEXCOORD0;
    float3 Color : TEXCOORD1;
    float2 Uv : TEXCOORD2;
    float3 VertexColor : TEXCOORD3;
};

struct VSOutput
{
    float3 ObjectPos : TEXCOORD0;
    float3 Color : TEXCOORD1;
    float2 Uv : TEXCOORD2;
    float3 VertexColor : TEXCOORD3;
    float4 FadeOffset : TEXCOORD4;
    nointerpolation float VertexOnly : TEXCOORD5;
    float4 Position : SV_Position;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.ObjectPos = input.Position;
    output.Color = input.Color;
    output.Uv = input.Uv;
    output.VertexColor = input.VertexColor;
    output.VertexOnly = MeshLighting.x;
    output.Position = mul(ModelViewProj, float4(input.Position, 1.0f));
    output.FadeOffset = float4(0.0f, 0.0f, 0.0f, -1.0f);
    if (CutoutFade.w > 0.0f)
    {
        float focusDepth = mul(ModelViewProj, float4(CutoutFade.xyz, 1.0f)).w;
        output.FadeOffset = float4((input.Position - CutoutFade.xyz) / CutoutFade.w,
            focusDepth - output.Position.w);
    }
    return output;
}
