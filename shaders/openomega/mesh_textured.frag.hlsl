// Project-authored textured 3D mesh pixel shader.
//
// SDL GPU HLSL binding convention (D3D12/DXIL): fragment textures and samplers
// live in register space2. This samples one bound texture using the mesh's
// interpolated per-vertex UV coordinate delivered on vertex attribute location 2
// and modulates the sampled albedo by the interpolated per-vertex RGB color on
// attribute location 3 (uniform white (1, 1, 1) when omitted on upload).
//
// Prelit geometry uses its interpolated tint directly. Other surfaces use
// a key light derived from screen-space derivatives of object-space position.
// Both receive deterministic distance fog toward the diagnostic
// dark-navy clear color over linear view depth [95, 360]. Degenerate derivatives
// fall back cleanly to +Z without producing NaN. This is project-authored
// diagnostic shading and depth-readability fog, not a claim of retail lighting,
// combiner, material, or fog semantics.

Texture2D<float4> t0 : register(t0, space2);
SamplerState s0 : register(s0, space2);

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

    // Only selected cutout draws in front of the focus point participate.
    // Ordered coverage keeps the outer edge soft without blending, sorting
    // distant geometry, or leaving depth behind a discarded foreground pixel.
    if (input.FadeOffset.w > 0.0f)
    {
        static const uint bayer[16] = {
            0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5
        };
        uint2 p = uint2(input.Position.xy) & 3u;
        float threshold = (float(bayer[p.y * 4u + p.x]) + 0.5f) / 16.0f;
        float distanceSq = dot(input.FadeOffset.xyz, input.FadeOffset.xyz);
        clip(smoothstep(0.25f, 1.0f, distanceSq) - threshold);
    }

    const float3 key_light = normalize(float3(0.4f, 0.9f, 0.3f));
    float lambert = saturate(dot(face_normal, key_light)) * 0.45f + 0.6f;

    float3 lit_rgb = albedo.rgb * input.VertexColor;
    if (input.VertexOnly == 0.0f)
        lit_rgb *= lambert;

    // Project-authored diagnostic depth-readability fog (not retail fog curves
    // or parameters). In D3D12 HLSL pixel shaders, SV_Position.w carries
    // clip-space w directly (unlike GLSL gl_FragCoord.w which is 1 / w), so
    // ortho/clip-space draws (clip_w == 1) evaluate to view_z == 1 and get
    // fog_factor == 0 while distant perspective geometry [95, 360] blends
    // smoothly toward the dark-navy clear color (12, 16, 24) / 255.
    float view_z = max(input.Position.w, 0.0f);
    float fog_factor = saturate((view_z - 95.0f) / (360.0f - 95.0f)) * 0.65f;
    const float3 kFogColor = float3(0.047f, 0.063f, 0.094f);
    float3 final_rgb = lerp(lit_rgb, kFogColor, fog_factor);

    return float4(final_rgb, 1.0f);
}
