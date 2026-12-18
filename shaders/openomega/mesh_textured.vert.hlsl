// Project-authored textured 3D mesh vertex shader.
//
// SDL GPU HLSL binding convention (D3D12/DXIL): a vertex uniform buffer lives in
// register space1; vertex inputs are addressed as TEXCOORDn by attribute
// location (location 0 -> TEXCOORD0, location 1 -> TEXCOORD1, location 2 ->
// TEXCOORD2, location 3 -> TEXCOORD3, location 4 -> TEXCOORD4), matching the
// textured mesh pipeline's vertex buffers (slot 0 = float3 position, slot 1 =
// float3 per-instance color, slot 2 = float2 per-vertex UV, slot 3 = float3
// per-vertex RGB tint color, slot 4 = float3 optional smooth shading normal).
// Compiled to DXIL via tools/compile_shaders.ps1 into
// native/apps/openomega/sdl_shaders/*.dxil.h so ordinary builds need no shader
// compiler.
//
// WorldOriginAndYaw (xyz = world origin offset, w = XY yaw rotation radians
// matching MakeIsoActorYawScaleTransform) lifts local actor positions and
// smooth normals into world space for world-space point lights, view-dependent
// Enhanced PC rim/specular, and smooth curved shading while staying an exact
// identity when zero-initialized.

cbuffer UBO : register(b0, space1)
{
    float4x4 ModelViewProj;
    float4 CutoutFade;        // xyz object-space focus, w radius. Zero disables it.
    float4 MeshLighting;      // x = 1 for prelit vertex colors, y = reserved, z = 1 for spherical reflection UV, w = reserved.
    float4 WorldOriginAndYaw; // xyz = world origin offset, w = XY yaw radians.
};

struct VSInput
{
    float3 Position : TEXCOORD0;
    float3 Color : TEXCOORD1;
    float2 Uv : TEXCOORD2;
    float3 VertexColor : TEXCOORD3;
    float3 Normal : TEXCOORD4;
};

struct VSOutput
{
    float3 ObjectPos : TEXCOORD0;
    float3 Color : TEXCOORD1;
    float2 Uv : TEXCOORD2;
    float3 VertexColor : TEXCOORD3;
    float4 FadeOffset : TEXCOORD4;
    nointerpolation float VertexOnly : TEXCOORD5;
    float3 SmoothNormal : TEXCOORD6;
    nointerpolation float ReflectionFlag : TEXCOORD7;
    float4 Position : SV_Position;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    float yaw_c = cos(WorldOriginAndYaw.w);
    float yaw_s = sin(WorldOriginAndYaw.w);
    output.ObjectPos = float3(
        yaw_c * input.Position.x + yaw_s * input.Position.y + WorldOriginAndYaw.x,
        -yaw_s * input.Position.x + yaw_c * input.Position.y + WorldOriginAndYaw.y,
        input.Position.z + WorldOriginAndYaw.z);
    output.Color = input.Color;
    output.Uv = input.Uv;
    output.VertexColor = input.VertexColor;
    output.VertexOnly = MeshLighting.x;
    output.SmoothNormal = float3(
        yaw_c * input.Normal.x + yaw_s * input.Normal.y,
        -yaw_s * input.Normal.x + yaw_c * input.Normal.y,
        input.Normal.z);
    output.ReflectionFlag = MeshLighting.z;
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
