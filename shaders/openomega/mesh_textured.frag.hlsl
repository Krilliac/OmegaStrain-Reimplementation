// Project-authored textured 3D mesh pixel shader.
//
// SDL GPU HLSL binding convention (D3D12/DXIL): fragment textures and samplers
// live in register space2; fragment uniform buffers live in register space3.
// Samples one bound texture using per-vertex UV (location 2) or view-space
// spherical reflection UVs (when ReflectionFlag > 0.5) and modulates the
// sampled albedo by per-vertex RGB color (location 3, uniform white when omitted)
// using PS2 GS MODULATE + COLCLAMP=1 saturation so vertex values > 1.0 (up to
// 255/128 ~= 1.992x) overbrighten albedo cleanly without channel wraparound.
//
// Optional smooth per-vertex normals (location 4 -> SmoothNormal) override the
// screen-space derivative face normal whenever non-zero, eliminating faceted
// shading on curved skinned actors while keeping zero-normal meshes bit-exact.

Texture2D<float4> t0 : register(t0, space2);
SamplerState s0 : register(s0, space2);

cbuffer FragUBO : register(b0, space3)
{
    float4 FogColorAndCutout;      // xyz = fog_color, w = alpha_cutout_threshold
    float4 FogRangeAndStrength;    // x = fog_near, y = fog_far, z = fog_max_strength, w = fog_enabled_flag (>0.5 enabled)
    float4 KeyLightAndFlags;       // xyz = normalized key_light_direction, w = blend_mode_flag (0=opaque, 1=alpha-blend, 2=additive, 3=subtractive)
    float4 PointLightMeta;         // x = point_light_count [0..4], y = enhanced_lighting_strength [0..1], z = filmic_tonemap_strength [0..1], w = draw_opacity_scale [0..1]
    float4 PointLightPosInner[4];  // xyz = object/world position, w = inner_radius
    float4 PointLightColorOuter[4]; // xyz = rgb, w = outer_radius
    float4 CameraWorldPosAndRim;   // xyz = camera world position, w = unlit_sky_flag (>0.5 skips point lights, EnhancedLighting, and Reinhard tonemap)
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

float4 main(VSOutput input) : SV_Target0
{
    // World/object-space face normal from screen-space derivatives, guarded against
    // degenerate triangles so normalize never emits NaN. Smooth per-vertex normals
    // take precedence when present (length^2 > 1e-4).
    float3 dpx = ddx(input.ObjectPos);
    float3 dpy = ddy(input.ObjectPos);
    float3 raw_normal = cross(dpx, dpy);
    float normal_len_sq = dot(raw_normal, raw_normal);
    float3 flat_normal =
        normal_len_sq > 1e-12f ? raw_normal * rsqrt(normal_len_sq) : float3(0.0f, 0.0f, 1.0f);
    float smooth_len_sq = dot(input.SmoothNormal, input.SmoothNormal);
    float3 face_normal =
        smooth_len_sq > 1e-4f ? input.SmoothNormal * rsqrt(smooth_len_sq) : flat_normal;

    // View-dependent direction and two-sided shading normal (CULLMODE_NONE) so
    // flipped-winding triangles orient toward the camera cleanly.
    float3 view_vec = CameraWorldPosAndRim.xyz - input.ObjectPos;
    float view_len_sq = dot(view_vec, view_vec);
    float3 view_dir =
        view_len_sq > 1e-8f ? view_vec * rsqrt(view_len_sq) : float3(0.0f, 1.0f, 0.0f);
    float3 shading_normal =
        dot(face_normal, view_dir) < 0.0f ? -face_normal : face_normal;

    float2 sample_uv = input.Uv;
    if (input.ReflectionFlag > 0.5f)
    {
        // View-space spherical environment reflection UV mapping derived from
        // reflect(-view_dir, shading_normal) in Z-up world coordinates.
        float3 refl = reflect(-view_dir, shading_normal);
        float refl_len_sq = dot(refl, refl);
        refl = refl_len_sq > 1e-8f ? refl * rsqrt(refl_len_sq) : float3(0.0f, 1.0f, 0.0f);
        float3 up_ref =
            abs(view_dir.z) < 0.99f ? float3(0.0f, 0.0f, 1.0f) : float3(0.0f, 1.0f, 0.0f);
        float3 cam_right_raw = cross(up_ref, view_dir);
        float cam_right_len_sq = dot(cam_right_raw, cam_right_raw);
        float3 cam_right = cam_right_len_sq > 1e-8f
            ? cam_right_raw * rsqrt(cam_right_len_sq)
            : float3(1.0f, 0.0f, 0.0f);
        float3 cam_up = cross(view_dir, cam_right);
        float rx = dot(refl, cam_right);
        float ry = dot(refl, cam_up);
        float rz = dot(refl, view_dir);
        float m = 2.0f * sqrt(max(rx * rx + ry * ry + (rz + 1.0f) * (rz + 1.0f), 1e-6f));
        sample_uv = saturate(float2(rx / m + 0.5f, 0.5f - ry / m));
    }

    float4 albedo = t0.Sample(s0, sample_uv);
    // For opaque cutout draws (blend_mode_flag <= 0.5), discard cutout texels
    // below alpha_cutout_threshold before color and depth writes. Translucent
    // AlphaBlend/Additive/Subtractive pipelines skip opaque alpha-test clipping.
    if (KeyLightAndFlags.w <= 0.5f)
    {
        clip(albedo.a - FogColorAndCutout.w);
    }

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

    float3 key_light = KeyLightAndFlags.xyz;
    float lambert = saturate(dot(face_normal, key_light)) * 0.45f + 0.6f;

    float enhanced_str = saturate(PointLightMeta.y);
    float filmic_str = saturate(PointLightMeta.z);
    float3 lit_rgb;

    // Unlit sky dome path (CameraWorldPosAndRim.w > 0.5): preserve exact
    // vertex-gradient sky color without lambert, point lights, EnhancedLighting
    // hemi/spec/rim, or Reinhard tonemap lift. When <= 0.5, behavior is bit-exact.
    if (CameraWorldPosAndRim.w > 0.5f)
    {
        lit_rgb = saturate(albedo.rgb * input.VertexColor);
    }
    // Keep Additive (2.0) and Subtractive (3.0) effects on the clean linear PS2 GS branch
    // so hemi bounce / specular / filmic lift never inflate REVERSE_SUBTRACT road decals
    // or additive reflection overlays.
    else if (KeyLightAndFlags.w > 1.5f || (enhanced_str <= 0.001f && filmic_str <= 0.001f))
    {
        // PS2 Classic exact path: GS MODULATE (TEX0.TFX=0) + COLCLAMP=1 saturation.
        lit_rgb = saturate(albedo.rgb * input.VertexColor);
        if (input.VertexOnly == 0.0f && input.ReflectionFlag <= 0.5f)
            lit_rgb = saturate(lit_rgb * lambert);

        // Dynamic nearest-4 point light accumulation (squared linear falloff, COLCLAMP=1).
        if (PointLightMeta.x > 0.5f && input.ReflectionFlag <= 0.5f)
        {
            int light_count = min(int(PointLightMeta.x + 0.5f), 4);
            float3 point_accum = float3(0.0f, 0.0f, 0.0f);
            [unroll]
            for (int i = 0; i < 4; ++i)
            {
                if (i < light_count)
                {
                    float3 to_light = PointLightPosInner[i].xyz - input.ObjectPos;
                    float dist = length(to_light);
                    float3 l_dir = dist > 1e-4f ? (to_light / dist) : float3(0.0f, 0.0f, 1.0f);
                    float outer = max(PointLightColorOuter[i].w, 1e-3f);
                    float inner = min(PointLightPosInner[i].w, outer);
                    float t = saturate((outer - dist) / max(outer - inner, 1e-3f));
                    float atten = t * t;
                    float pt_ndotl = input.VertexOnly > 0.5f
                        ? 1.0f
                        : (saturate(dot(shading_normal, l_dir)) * 0.72f + 0.28f);
                    point_accum += PointLightColorOuter[i].xyz * (atten * pt_ndotl);
                }
            }
            if (input.VertexOnly <= 0.5f)
                point_accum = point_accum / (1.0f + 0.85f * point_accum);
            float point_scale = input.VertexOnly > 0.5f ? 0.35f : 0.28f;
            lit_rgb = saturate(lit_rgb + albedo.rgb * point_accum * point_scale);
        }
    }
    else
    {
        // Enhanced PC HDR path: unclamped accumulation, hemisphere bounce, view-dependent
        // Blinn-Phong specular + soft Fresnel rim, and pre-fog Extended Reinhard tonemapping.
        float3 hdr_rgb = albedo.rgb * input.VertexColor;
        if (input.VertexOnly == 0.0f)
            hdr_rgb *= lambert;

        if (PointLightMeta.x > 0.5f)
        {
            int light_count = min(int(PointLightMeta.x + 0.5f), 4);
            float3 point_accum = float3(0.0f, 0.0f, 0.0f);
            [unroll]
            for (int i = 0; i < 4; ++i)
            {
                if (i < light_count)
                {
                    float3 to_light = PointLightPosInner[i].xyz - input.ObjectPos;
                    float dist = length(to_light);
                    float3 l_dir = dist > 1e-4f ? (to_light / dist) : float3(0.0f, 0.0f, 1.0f);
                    float outer = max(PointLightColorOuter[i].w, 1e-3f);
                    float inner = min(PointLightPosInner[i].w, outer);
                    float t = saturate((outer - dist) / max(outer - inner, 1e-3f));
                    float atten = t * t;
                    float pt_ndotl = input.VertexOnly > 0.5f
                        ? 1.0f
                        : (saturate(dot(shading_normal, l_dir)) * 0.72f + 0.28f);
                    point_accum += PointLightColorOuter[i].xyz * (atten * pt_ndotl);
                }
            }
            if (input.VertexOnly <= 0.5f)
                point_accum = point_accum / (1.0f + 0.85f * point_accum);
            float point_scale = input.VertexOnly > 0.5f
                ? lerp(0.35f, 0.55f, enhanced_str)
                : lerp(0.28f, 0.38f, enhanced_str);
            hdr_rgb += albedo.rgb * point_accum * point_scale;
        }

        if (enhanced_str > 0.001f)
        {
            // Tamed hemisphere sky/ground bounce ambient so dark alleys lift cleanly
            // while bright interiors retain rich contrast.
            float hemi_t = saturate(shading_normal.z * 0.5f + 0.5f);
            float3 hemi_bounce =
                lerp(float3(0.09f, 0.085f, 0.08f), float3(0.13f, 0.15f, 0.18f), hemi_t) * albedo.rgb;

            // Dark-albedo gate prevents pure-black contact shadow quads from receiving
            // additive specular or Fresnel rim glow.
            float albedo_gate = smoothstep(0.02f, 0.14f, max(albedo.r, max(albedo.g, albedo.b)));
            float3 half_raw = key_light + view_dir;
            float half_len_sq = dot(half_raw, half_raw);
            float3 half_vec =
                half_len_sq > 1e-8f ? half_raw * rsqrt(half_len_sq) : key_light;
            float spec = pow(saturate(dot(shading_normal, half_vec)), 24.0f) * 0.20f * albedo_gate;
            float ndotv = abs(dot(shading_normal, view_dir));
            float fresnel = pow(saturate(1.0f - ndotv), 3.0f) * 0.14f * albedo_gate;
            float3 rim_tint = float3(0.80f, 0.88f, 1.0f) * fresnel;

            hdr_rgb += (hemi_bounce + float3(spec, spec, spec) + rim_tint) * enhanced_str;
        }

        if (filmic_str > 0.001f)
        {
            // Toe-safe Extended Reinhard Filmic curve + subtle 1.08x vibrance (pre-fog so
            // fog color stays true, zero dark crush, pure black remains 0.0).
            float3 x = max(hdr_rgb, float3(0.0f, 0.0f, 0.0f));
            float3 y = x * 1.28f;
            float3 filmic = saturate(y * (1.0f + y / (1.55f * 1.55f)) / (1.0f + y));
            float luma = dot(filmic, float3(0.2126f, 0.7152f, 0.0722f));
            filmic = saturate(lerp(float3(luma, luma, luma), filmic, 1.08f));
            lit_rgb = lerp(saturate(hdr_rgb), filmic, filmic_str);
        }
        else
        {
            lit_rgb = saturate(hdr_rgb);
        }
    }

    // Distance fog using the hardware-measured PS2 VU1 reverse-Z hyperbolic ramp
    // F(Q) = (1/fog_near - 1/z) / (1/fog_near - 1/fog_far)
    //      = ((z - fog_near) / (fog_far - fog_near)) * (fog_far / z).
    // In D3D12 HLSL pixel shaders, SV_Position.w carries clip-space w directly, so
    // ortho/clip-space draws (clip_w == 1) evaluate to view_z == 1. Additive and
    // Subtractive draws fade toward black so distant effects extinguish instead of
    // shifting toward fog_color. FogRangeAndStrength.w gates fog per draw (PS2 GS PRIM.FGE).
    float fog_near = max(FogRangeAndStrength.x, 1e-3f);
    float fog_far = max(FogRangeAndStrength.y, fog_near + max(1e-3f, fog_near * 1e-4f));
    float fog_z = max(input.Position.w, 1e-3f);
    float fog_t = saturate(((fog_z - fog_near) / (fog_far - fog_near)) * (fog_far / fog_z));
    float fog_gate = FogRangeAndStrength.w > 0.5f ? 1.0f : 0.0f;
    float fog_factor = fog_t * FogRangeAndStrength.z * fog_gate;
    float3 fog_target =
        KeyLightAndFlags.w > 1.5f ? float3(0.0f, 0.0f, 0.0f) : FogColorAndCutout.xyz;
    float3 final_rgb = lerp(lit_rgb, fog_target, fog_factor);

    // Per-draw opacity scaling (PS2 GS 0x64 / 0x68 FIX/128 via draw.color.alpha / 255).
    // All blended pipelines (AlphaBlend, Additive, Subtractive) multiply source color by
    // SRC_ALPHA in hardware, so scaling output_alpha applies the exact linear factor once.
    float opacity_scale = saturate(PointLightMeta.w);
    float output_alpha = 1.0f;
    if (KeyLightAndFlags.w > 0.5f)
    {
        output_alpha =
            input.ReflectionFlag > 0.5f ? opacity_scale : saturate(albedo.a * opacity_scale);
    }
    return float4(final_rgb, output_alpha);
}
