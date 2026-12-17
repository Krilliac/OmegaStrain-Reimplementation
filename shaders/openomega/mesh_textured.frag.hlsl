// Project-authored textured 3D mesh pixel shader.
//
// SDL GPU HLSL binding convention (D3D12/DXIL): fragment textures and samplers
// live in register space2. This samples one bound texture using the mesh's
// interpolated per-vertex UV coordinate delivered on vertex attribute location 2
// and modulates the sampled albedo by the interpolated per-vertex RGB color on
// attribute location 3 (uniform white (1, 1, 1) when omitted on upload).
//
// The surface normal is derived from screen-space derivatives of the object-space
// position and feeds only a gentle readability key light with a high ambient
// floor. Degenerate derivatives fall back cleanly to +Z without producing NaN.
// This is project-authored diagnostic shading, not a claim of retail lighting,
// combiner, or material semantics.

Texture2D<float4> t0 : register(t0, space2);
SamplerState s0 : register(s0, space2);

struct VSOutput
{
    float3 ObjectPos : TEXCOORD0;
    float3 Color : TEXCOORD1;
    float2 Uv : TEXCOORD2;
    float3 VertexColor : TEXCOORD3;
    float4 Position : SV_Position;
};

float4 main(VSOutput input) : SV_Target0
{
    // Object-space face normal from screen-space derivatives, guarded against
    // degenerate triangles so normalize never emits NaN.
    float3 dpx = ddx(input.ObjectPos);
    float3 dpy = ddy(input.ObjectPos);
    float3 raw_normal = cross(dpx, dpy);
    float normal_len_sq = dot(raw_normal, raw_normal);
    float3 face_normal =
        normal_len_sq > 1e-12f ? raw_normal * rsqrt(normal_len_sq) : float3(0.0f, 0.0f, 1.0f);

    float4 albedo = t0.Sample(s0, input.Uv);
    // Discard cutout texels (alpha < 0.25) before color and depth writes so
    // transparent regions reveal geometry behind them instead of writing opaque
    // black or occluding farther surfaces.
    clip(albedo.a - 0.25f);

    const float3 key_light = normalize(float3(0.4f, 0.9f, 0.3f));
    float lambert = saturate(dot(face_normal, key_light)) * 0.45f + 0.6f;

    return float4(albedo.rgb * input.VertexColor * lambert, 1.0f);
}
