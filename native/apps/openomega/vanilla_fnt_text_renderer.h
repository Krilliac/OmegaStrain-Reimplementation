#pragma once

#include "ipca_ui_theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace omega::app
{
struct VanillaGlyphUvRect
{
    float u_left = 0.0F;
    float u_right = 0.0F;
    float v_top = 0.0F;
    float v_bottom = 0.0F;

    [[nodiscard]] constexpr bool operator==(const VanillaGlyphUvRect&) const = default;
};

struct VanillaBitmapFontView
{
    std::span<const VanillaGlyphUvRect> glyphs{};
    float space_advance_px = 0.0F;
    std::span<const std::uint8_t> atlas_rgba8{};
    std::uint32_t atlas_width = 0U;
    std::uint32_t atlas_height = 0U;

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return !glyphs.empty() && atlas_width > 0U && atlas_height > 0U &&
            atlas_rgba8.size() >=
                static_cast<std::size_t>(atlas_width) *
                static_cast<std::size_t>(atlas_height) * 4U;
    }
};

namespace vanilla_fnt_detail
{
inline constexpr std::uint32_t kMaxAtlasDimension = 4096U;

[[nodiscard]] inline bool IsDrawableGlyph(const VanillaGlyphUvRect& g) noexcept
{
    return std::isfinite(g.u_left) && std::isfinite(g.u_right) &&
        std::isfinite(g.v_top) && std::isfinite(g.v_bottom) &&
        g.u_left >= 0.0F && g.u_right <= 1.0F &&
        g.v_top >= 0.0F && g.v_bottom <= 1.0F &&
        g.u_right > g.u_left && g.v_bottom > g.v_top;
}

[[nodiscard]] inline const VanillaGlyphUvRect* LookupGlyphForCodepoint(
    const VanillaBitmapFontView& view, const std::uint32_t cp) noexcept
{
    if (cp < 0x21U)
        return nullptr;
    const std::size_t idx = static_cast<std::size_t>(cp - 0x21U);
    if (idx < view.glyphs.size() && IsDrawableGlyph(view.glyphs[idx]))
        return &view.glyphs[idx];
    // Fold ASCII lowercase to uppercase only if the font atlas lacks a lowercase glyph.
    if (cp >= static_cast<std::uint32_t>('a') && cp <= static_cast<std::uint32_t>('z'))
    {
        const std::uint32_t upper = cp - static_cast<std::uint32_t>('a' - 'A');
        const std::size_t uidx = static_cast<std::size_t>(upper - 0x21U);
        if (uidx < view.glyphs.size() && IsDrawableGlyph(view.glyphs[uidx]))
            return &view.glyphs[uidx];
    }
    return nullptr;
}

[[nodiscard]] inline float ReferenceCellHeightTexels(
    const VanillaBitmapFontView& view) noexcept
{
    const float ah = static_cast<float>(view.atlas_height);
    for (const VanillaGlyphUvRect& g : view.glyphs)
    {
        if (IsDrawableGlyph(g))
        {
            const float h = (g.v_bottom - g.v_top) * ah;
            if (h > 1.0e-3F)
                return h;
        }
    }
    return 0.0F;
}

[[nodiscard]] inline float ComputeSpaceAdvancePx(
    const VanillaBitmapFontView& view, const float pixel_height,
    const float ref_cell_h) noexcept
{
    if (std::isfinite(view.space_advance_px) && view.space_advance_px > 0.0F)
    {
        if (ref_cell_h > 1.0e-3F)
        {
            return std::clamp(view.space_advance_px * (pixel_height / ref_cell_h),
                pixel_height * 0.22F, pixel_height * 1.25F);
        }
        return std::clamp(view.space_advance_px, pixel_height * 0.22F, pixel_height * 1.25F);
    }
    return pixel_height * 0.35F;
}

[[nodiscard]] inline float GlyphAdvancePx(const VanillaBitmapFontView& view,
    const char ch, const float pixel_height, const float ref_cell_h) noexcept
{
    const auto cp = static_cast<std::uint32_t>(static_cast<unsigned char>(ch));
    if (cp == 0x20U)
        return ComputeSpaceAdvancePx(view, pixel_height, ref_cell_h);
    if (const VanillaGlyphUvRect* g = LookupGlyphForCodepoint(view, cp))
    {
        const float gw_tex = (g->u_right - g->u_left) * static_cast<float>(view.atlas_width);
        const float gh_tex = (g->v_bottom - g->v_top) * static_cast<float>(view.atlas_height);
        if (gh_tex > 1.0e-4F)
            return pixel_height * (gw_tex / gh_tex);
        return pixel_height * 0.6F;
    }
    const std::string_view single(&ch, 1U);
    return ipca_ui::MeasureIpcaTextWidth(single, pixel_height, 0.0F);
}

struct SampledTexelF final
{
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
    float a = 0.0F;
};

[[nodiscard]] inline SampledTexelF SampleAtlasClampedBilinear(
    const VanillaBitmapFontView& view, const float u, const float v,
    const int min_tx, const int max_tx, const int min_ty, const int max_ty) noexcept
{
    const float fx = u * static_cast<float>(view.atlas_width) - 0.5F;
    const float fy = v * static_cast<float>(view.atlas_height) - 0.5F;
    const int x0_raw = static_cast<int>(std::floor(fx));
    const int y0_raw = static_cast<int>(std::floor(fy));
    const float tx = std::clamp(fx - static_cast<float>(x0_raw), 0.0F, 1.0F);
    const float ty = std::clamp(fy - static_cast<float>(y0_raw), 0.0F, 1.0F);

    const int x0 = std::clamp(x0_raw, min_tx, max_tx);
    const int x1 = std::clamp(x0_raw + 1, min_tx, max_tx);
    const int y0 = std::clamp(y0_raw, min_ty, max_ty);
    const int y1 = std::clamp(y0_raw + 1, min_ty, max_ty);

    const auto fetch = [&](const int ix, const int iy) noexcept -> SampledTexelF {
        const std::size_t off =
            (static_cast<std::size_t>(iy) * static_cast<std::size_t>(view.atlas_width) +
             static_cast<std::size_t>(ix)) * 4U;
        constexpr float kInv255 = 1.0F / 255.0F;
        return SampledTexelF{
            .r = static_cast<float>(view.atlas_rgba8[off + 0U]) * kInv255,
            .g = static_cast<float>(view.atlas_rgba8[off + 1U]) * kInv255,
            .b = static_cast<float>(view.atlas_rgba8[off + 2U]) * kInv255,
            .a = static_cast<float>(view.atlas_rgba8[off + 3U]) * kInv255,
        };
    };

    const SampledTexelF c00 = fetch(x0, y0);
    const SampledTexelF c10 = fetch(x1, y0);
    const SampledTexelF c01 = fetch(x0, y1);
    const SampledTexelF c11 = fetch(x1, y1);
    const float w00 = (1.0F - tx) * (1.0F - ty);
    const float w10 = tx * (1.0F - ty);
    const float w01 = (1.0F - tx) * ty;
    const float w11 = tx * ty;
    const float wa00 = w00 * c00.a;
    const float wa10 = w10 * c10.a;
    const float wa01 = w01 * c01.a;
    const float wa11 = w11 * c11.a;
    const float a = wa00 + wa10 + wa01 + wa11;
    if (a <= 1.0e-5F)
        return {};
    const float inv_a = 1.0F / a;
    return SampledTexelF{
        .r = (c00.r * wa00 + c10.r * wa10 + c01.r * wa01 + c11.r * wa11) * inv_a,
        .g = (c00.g * wa00 + c10.g * wa10 + c01.g * wa01 + c11.g * wa11) * inv_a,
        .b = (c00.b * wa00 + c10.b * wa10 + c01.b * wa01 + c11.b * wa11) * inv_a,
        .a = a,
    };
}

inline void RasterizeOneVanillaGlyph(const ipca_ui::Rgba8Surface s,
    const VanillaBitmapFontView& view, const VanillaGlyphUvRect& g,
    const float gx, const float gy, const float draw_w, const float draw_h,
    const ipca_ui::Rgba8 color, const bool drop_shadow,
    const ipca_ui::Rgba8 glow_color) noexcept
{
    using namespace ipca_ui;
    if (draw_w <= 1.0e-3F || draw_h <= 1.0e-3F)
        return;

    const int aw = static_cast<int>(view.atlas_width);
    const int ah = static_cast<int>(view.atlas_height);
    const int min_tx = std::clamp(
        static_cast<int>(std::floor(g.u_left * static_cast<float>(aw))), 0, aw - 1);
    const int max_tx = std::clamp(
        std::max(min_tx, static_cast<int>(std::ceil(g.u_right * static_cast<float>(aw))) - 1),
        0, aw - 1);
    const int min_ty = std::clamp(
        static_cast<int>(std::floor(g.v_top * static_cast<float>(ah))), 0, ah - 1);
    const int max_ty = std::clamp(
        std::max(min_ty, static_cast<int>(std::ceil(g.v_bottom * static_cast<float>(ah))) - 1),
        0, ah - 1);

    const float u_span = g.u_right - g.u_left;
    const float v_span = g.v_bottom - g.v_top;
    const float inv_w = 1.0F / draw_w;
    const float inv_h = 1.0F / draw_h;
    const float src_w = static_cast<float>(max_tx - min_tx + 1);
    const float src_h = static_cast<float>(max_ty - min_ty + 1);
    const bool downsample_x = src_w > 1.25F * draw_w;
    const bool downsample_y = src_h > 1.25F * draw_h;
    const bool has_glow = glow_color[3U] > 0U;
    const float pad = has_glow ? 2.0F : (drop_shadow ? 1.5F : 0.5F);

    const int min_x = std::max(0, static_cast<int>(std::floor(gx - pad)));
    const int min_y = std::max(0, static_cast<int>(std::floor(gy - pad)));
    const int max_x = std::min(static_cast<int>(s.width) - 1,
        static_cast<int>(std::ceil(gx + draw_w + pad)));
    const int max_y = std::min(static_cast<int>(s.height) - 1,
        static_cast<int>(std::ceil(gy + draw_h + pad)));

    const Rgba8 shadow_col{2U, 6U, 14U, static_cast<std::uint8_t>((color[3U] * 185U) / 255U)};

    const auto sample_single = [&](const float sx, const float sy) noexcept -> SampledTexelF {
        const float nx = (sx - gx) * inv_w;
        const float ny = (sy - gy) * inv_h;
        if (nx < 0.0F || nx > 1.0F || ny < 0.0F || ny > 1.0F)
            return {};
        return SampleAtlasClampedBilinear(
            view, g.u_left + nx * u_span, g.v_top + ny * v_span,
            min_tx, max_tx, min_ty, max_ty);
    };

    const auto sample_at_screen = [&](const float sx, const float sy) noexcept -> SampledTexelF {
        if (!downsample_x && !downsample_y)
            return sample_single(sx, sy);

        // Multi-tap subpixel box supersampling prevents thin 1-2 texel stems (e.g. 'I', '1')
        // from disappearing at small 6.5px-9px UI heights while weighting RGB by alpha.
        constexpr std::array<float, 3U> kOffsets3{-0.33F, 0.0F, 0.33F};
        constexpr std::array<float, 2U> kOffsets2{-0.25F, 0.25F};
        const std::span<const float> ox = downsample_x
            ? std::span<const float>{kOffsets3}
            : std::span<const float>{kOffsets2};
        const std::span<const float> oy = downsample_y
            ? std::span<const float>{kOffsets3}
            : std::span<const float>{kOffsets2};

        float sum_a = 0.0F;
        float sum_ra = 0.0F;
        float sum_ga = 0.0F;
        float sum_ba = 0.0F;
        float peak_a = 0.0F;
        for (const float dy : oy)
        {
            for (const float dx : ox)
            {
                const SampledTexelF tap = sample_single(sx + dx, sy + dy);
                if (tap.a > 1.0e-5F)
                {
                    sum_a += tap.a;
                    sum_ra += tap.r * tap.a;
                    sum_ga += tap.g * tap.a;
                    sum_ba += tap.b * tap.a;
                    if (tap.a > peak_a)
                        peak_a = tap.a;
                }
            }
        }
        if (sum_a <= 1.0e-5F)
            return {};
        const float inv_a = 1.0F / sum_a;
        const float avg_a = sum_a / static_cast<float>(ox.size() * oy.size());
        const float out_a = std::min(1.0F, std::max(avg_a * 1.20F, 0.55F * peak_a + 0.45F * avg_a));
        return SampledTexelF{
            .r = sum_ra * inv_a,
            .g = sum_ga * inv_a,
            .b = sum_ba * inv_a,
            .a = out_a,
        };
    };

    for (int py = min_y; py <= max_y; ++py)
    {
        const float fy = static_cast<float>(py) + 0.5F;
        for (int px = min_x; px <= max_x; ++px)
        {
            const float fx = static_cast<float>(px) + 0.5F;
            if (drop_shadow)
            {
                const SampledTexelF sh = sample_at_screen(fx - 1.0F, fy - 1.0F);
                if (sh.a > 1.0e-3F)
                    BlendPixelRgba8(s, px, py, shadow_col, sh.a);
            }
            if (has_glow)
            {
                const float ga = 0.25F * (
                    sample_at_screen(fx - 1.0F, fy).a +
                    sample_at_screen(fx + 1.0F, fy).a +
                    sample_at_screen(fx, fy - 1.0F).a +
                    sample_at_screen(fx, fy + 1.0F).a);
                if (ga > 1.0e-3F)
                    BlendPixelRgba8(s, px, py, glow_color, ga * 0.75F);
            }
            const SampledTexelF sample = sample_at_screen(fx, fy);
            if (sample.a > 1.0e-3F)
            {
                const Rgba8 modulated{
                    ClampByte(sample.r * static_cast<float>(color[0U])),
                    ClampByte(sample.g * static_cast<float>(color[1U])),
                    ClampByte(sample.b * static_cast<float>(color[2U])),
                    color[3U],
                };
                BlendPixelRgba8(s, px, py, modulated, sample.a);
            }
        }
    }
}

// Authentic 2004 PS2 IPCA PDA backdrop, metallic horizontal/vertical rules, and glowing
// ice-blue square selection brackets shared across Vanilla Disc views (Command Center,
// Pause Menu, and Debrief) without touching ipca_ui_theme.h.
inline void DrawPs2PdaBackdropRgba8(const ipca_ui::Rgba8Surface s,
    const int x, const int y, const int width, const int height,
    const std::uint8_t base_alpha = 232U, const bool draw_globe_rings = false) noexcept
{
    using namespace ipca_ui;
    if (!s.valid() || width <= 0 || height <= 0 || base_alpha == 0U)
        return;

    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(static_cast<int>(s.width), x + width);
    const int y1 = std::min(static_cast<int>(s.height), y + height);
    if (x0 >= x1 || y0 >= y1)
        return;

    const float fw = static_cast<float>(width);
    const float fh = static_cast<float>(height);
    const float inv_w = 1.0F / std::max(1.0F, fw);
    const float inv_h = 1.0F / std::max(1.0F, fh);

    // Soft sonar curve centers off the left margin (subtle holographic depth like 2004 PDA screens).
    const float sonar_cx = static_cast<float>(x) - fw * 0.10F;
    const float sonar_cy = static_cast<float>(y) + fh * 0.54F;
    const float sonar_r1 = fw * 0.34F;
    const float sonar_r2 = fw * 0.56F;
    const float sonar_r3 = fw * 0.78F;

    // Optional Command Center wireframe globe centered softly behind the menu list.
    const float globe_cx = static_cast<float>(x) + fw * 0.50F;
    const float globe_cy = static_cast<float>(y) + fh * 0.50F;
    const float globe_r = std::min(fw, fh) * 0.43F;
    const float inv_globe_r = globe_r > 1.0F ? (1.0F / globe_r) : 0.0F;

    for (int py = y0; py < y1; ++py)
    {
        const float fy = static_cast<float>(py) + 0.5F;
        const float v = (fy - static_cast<float>(y)) * inv_h;
        const float v_mid = 1.0F - std::fabs(v - 0.48F) * 1.45F;
        const float v_env = std::clamp(v_mid, 0.25F, 1.0F);
        const float dy_s = fy - sonar_cy;
        const float dy_g = fy - globe_cy;

        for (int px = x0; px < x1; ++px)
        {
            const float fx = static_cast<float>(px) + 0.5F;
            const float u = (fx - static_cast<float>(x)) * inv_w;

            // Midnight black-teal base anchored near Rgba8{3, 10, 18, base_alpha}.
            const float left_glow = std::max(0.0F, 1.0F - u * 2.25F);
            float r = 2.4F + left_glow * 2.4F;
            float g = 8.4F + left_glow * 7.2F * v_env;
            float b = 15.6F + left_glow * 12.8F * v_env;

            // Subtle vertical blue-cyan light streaks along the left margin.
            if (u < 0.30F)
            {
                const auto streak = [&](const float center, const float inv_sigma,
                                        const float amp, const float phase) noexcept {
                    const float d = (u - center) * inv_sigma;
                    const float falloff = std::exp(-d * d);
                    const float vert = 0.60F + 0.40F * std::sin(v * kPi * 1.25F + phase);
                    return falloff * vert * amp;
                };
                const float s_val =
                    streak(0.032F, 44.0F, 0.90F, 0.3F) +
                    streak(0.082F, 34.0F, 0.62F, 1.1F) +
                    streak(0.142F, 28.0F, 0.42F, 0.7F) +
                    streak(0.205F, 26.0F, 0.24F, 1.9F);
                r += s_val * 8.0F;
                g += s_val * 26.0F;
                b += s_val * 42.0F;
            }

            // Faint curved sonar arcs sweeping across the dark backdrop.
            const float dx_s = fx - sonar_cx;
            const float dist_s = std::hypot(dx_s, dy_s);
            const float d1 = std::fabs(dist_s - sonar_r1);
            const float d2 = std::fabs(dist_s - sonar_r2);
            const float d3 = std::fabs(dist_s - sonar_r3);
            const float sonar_hit =
                std::clamp(1.25F - d1, 0.0F, 1.0F) * 0.42F +
                std::clamp(1.25F - d2, 0.0F, 1.0F) * 0.34F +
                std::clamp(1.25F - d3, 0.0F, 1.0F) * 0.24F;
            if (sonar_hit > 0.0F)
            {
                r += sonar_hit * 10.0F;
                g += sonar_hit * 28.0F;
                b += sonar_hit * 44.0F;
            }

            // Optional Command Center wireframe globe rings (manual_n27.jpg).
            if (draw_globe_rings && inv_globe_r > 0.0F)
            {
                const float dx_g = fx - globe_cx;
                const float nx = dx_g * inv_globe_r;
                const float ny = dy_g * inv_globe_r;
                const float nr = std::hypot(nx, ny);
                float globe_hit = 0.0F;
                // Outer horizon circle + soft concentric ring.
                globe_hit = std::max(globe_hit, std::clamp(1.15F - std::fabs(nr - 1.0F) * globe_r, 0.0F, 1.0F) * 0.52F);
                globe_hit = std::max(globe_hit, std::clamp(1.10F - std::fabs(nr - 1.24F) * globe_r, 0.0F, 1.0F) * 0.24F);
                if (nr <= 1.015F)
                {
                    // Latitude lines (equator + +/-35 deg + +/-65 deg).
                    globe_hit = std::max(globe_hit, std::clamp(1.0F - std::fabs(dy_g), 0.0F, 1.0F) * 0.34F);
                    globe_hit = std::max(globe_hit, std::clamp(1.0F - std::fabs(std::fabs(ny) - 0.42F) * globe_r, 0.0F, 1.0F) * 0.26F);
                    globe_hit = std::max(globe_hit, std::clamp(1.0F - std::fabs(std::fabs(ny) - 0.76F) * globe_r, 0.0F, 1.0F) * 0.22F);
                    // Longitude meridian curves (central axis + 2 elliptical meridians).
                    globe_hit = std::max(globe_hit, std::clamp(1.0F - std::fabs(dx_g), 0.0F, 1.0F) * 0.30F);
                    const float span_x = std::sqrt(std::max(0.0F, 1.0F - ny * ny));
                    if (span_x > 0.05F)
                    {
                        const float d_m1 = std::fabs(std::fabs(nx) - 0.40F * span_x) * globe_r;
                        const float d_m2 = std::fabs(std::fabs(nx) - 0.76F * span_x) * globe_r;
                        globe_hit = std::max(globe_hit, std::clamp(1.0F - d_m1, 0.0F, 1.0F) * 0.28F);
                        globe_hit = std::max(globe_hit, std::clamp(1.0F - d_m2, 0.0F, 1.0F) * 0.24F);
                    }
                }
                if (globe_hit > 0.0F)
                {
                    r += globe_hit * 14.0F;
                    g += globe_hit * 46.0F;
                    b += globe_hit * 74.0F;
                }
            }

            BlendPixelRgba8(s, px, py,
                Rgba8{ClampByte(r), ClampByte(g), ClampByte(b), base_alpha}, 1.0F);
        }
    }
}

inline void DrawPs2MetallicRule(const ipca_ui::Rgba8Surface s,
    const float x0, const float x1, const float y) noexcept
{
    using namespace ipca_ui;
    if (!s.valid() || x1 <= x0)
        return;
    DrawLineAa(s, x0, y + 1.2F, x1, y + 1.2F, 1.0F, Rgba8{2U, 6U, 12U, 175U});
    DrawLineAa(s, x0, y, x1, y, 1.15F,
        Rgba8{152U, 184U, 212U, 238U}, Rgba8{62U, 138U, 206U, 115U}, 1.8F);
    const float inset = std::min(16.0F, (x1 - x0) * 0.08F);
    if (x1 - x0 > inset * 2.0F + 4.0F)
    {
        DrawLineAa(s, x0 + inset, y - 0.45F, x1 - inset, y - 0.45F, 0.85F,
            Rgba8{210U, 232U, 248U, 145U});
    }
}

inline void DrawPs2MetallicVerticalRule(const ipca_ui::Rgba8Surface s,
    const float x, const float y0, const float y1) noexcept
{
    using namespace ipca_ui;
    if (!s.valid() || y1 <= y0)
        return;
    DrawLineAa(s, x + 1.1F, y0, x + 1.1F, y1, 1.0F, Rgba8{2U, 6U, 12U, 165U});
    DrawLineAa(s, x, y0, x, y1, 1.1F,
        Rgba8{138U, 172U, 202U, 224U}, Rgba8{54U, 128U, 198U, 95U}, 1.6F);
}

inline void DrawPs2SelectionBrackets(const ipca_ui::Rgba8Surface s,
    const float text_x, const float text_y, const float text_w, const float text_h) noexcept
{
    using namespace ipca_ui;
    if (!s.valid() || text_w <= 0.0F || text_h <= 0.0F)
        return;

    const float pad_x = 8.0F;
    const float pad_y = 4.0F;
    const float bx0 = text_x - pad_x;
    const float bx1 = text_x + text_w + pad_x;
    const float by0 = text_y - pad_y;
    const float by1 = text_y + text_h + pad_y;
    const float leg = std::clamp(text_h * 0.45F, 4.0F, 7.5F);

    // Soft translucent ice-blue wash behind the bracketed selection.
    FillRoundedRectAa(s, bx0 + 1.0F, by0 + 1.0F, std::max(1.0F, (bx1 - bx0) - 2.0F),
        std::max(1.0F, (by1 - by0) - 2.0F), 1.0F, Rgba8{32U, 114U, 184U, 52U});

    const Rgba8 core{138U, 220U, 255U, 255U};
    const Rgba8 glow{46U, 148U, 238U, 165U};
    constexpr float kStroke = 1.6F;
    constexpr float kGlow = 2.6F;

    // Left square bracket '['
    DrawLineAa(s, bx0, by0, bx0, by1, kStroke, core, glow, kGlow);
    DrawLineAa(s, bx0, by0, bx0 + leg, by0, kStroke, core, glow, kGlow);
    DrawLineAa(s, bx0, by1, bx0 + leg, by1, kStroke, core, glow, kGlow);

    // Right square bracket ']'
    DrawLineAa(s, bx1, by0, bx1, by1, kStroke, core, glow, kGlow);
    DrawLineAa(s, bx1 - leg, by0, bx1, by0, kStroke, core, glow, kGlow);
    DrawLineAa(s, bx1 - leg, by1, bx1, by1, kStroke, core, glow, kGlow);
}

// Composites an optional disc-composed RGBA8 screen frame as the modal backdrop under a
// subtle midnight-teal readability veil, or falls back cleanly to DrawPs2PdaBackdropRgba8.
inline void DrawPs2DiscModalBackdropRgba8(const ipca_ui::Rgba8Surface s,
    const std::uint8_t* const disc_backdrop_rgba8,
    const std::uint32_t disc_backdrop_width,
    const std::uint32_t disc_backdrop_height,
    const std::uint8_t base_alpha = 255U,
    const bool draw_globe_rings = false) noexcept
{
    using namespace ipca_ui;
    if (!s.valid() || base_alpha == 0U)
        return;

    const bool has_disc =
        disc_backdrop_rgba8 != nullptr &&
        disc_backdrop_width > 0U && disc_backdrop_height > 0U &&
        disc_backdrop_width <= kMaxAtlasDimension &&
        disc_backdrop_height <= kMaxAtlasDimension;
    if (!has_disc)
    {
        ClearSurface(s, Rgba8{0U, 0U, 0U, 0U});
        DrawPs2PdaBackdropRgba8(s, 0, 0, static_cast<int>(s.width), static_cast<int>(s.height),
            base_alpha, draw_globe_rings);
        return;
    }

    // Midnight-teal anchor under the disc frame + subtle 56% readability veil so .FNT rows pop.
    constexpr float kVeilA = 0.56F;
    constexpr float kInvVeilA = 1.0F - kVeilA;
    constexpr float kBaseR = 3.0F;
    constexpr float kBaseG = 10.0F;
    constexpr float kBaseB = 18.0F;

    for (std::uint32_t py = 0U; py < s.height; ++py)
    {
        const std::uint32_t sy = static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(py) * disc_backdrop_height) / s.height);
        for (std::uint32_t px = 0U; px < s.width; ++px)
        {
            const std::uint32_t sx = static_cast<std::uint32_t>(
                (static_cast<std::uint64_t>(px) * disc_backdrop_width) / s.width);
            const std::size_t src_off =
                (static_cast<std::size_t>(sy) * disc_backdrop_width + sx) * 4U;
            const float sr = static_cast<float>(disc_backdrop_rgba8[src_off + 0U]);
            const float sg = static_cast<float>(disc_backdrop_rgba8[src_off + 1U]);
            const float sb = static_cast<float>(disc_backdrop_rgba8[src_off + 2U]);
            const float sa = static_cast<float>(disc_backdrop_rgba8[src_off + 3U]) / 255.0F;

            const float cr = sr * sa + kBaseR * (1.0F - sa);
            const float cg = sg * sa + kBaseG * (1.0F - sa);
            const float cb = sb * sa + kBaseB * (1.0F - sa);

            const std::size_t dst_off =
                (static_cast<std::size_t>(py) * s.width + px) * 4U;
            s.data[dst_off + 0U] = ClampByte(cr * kInvVeilA + kBaseR * kVeilA);
            s.data[dst_off + 1U] = ClampByte(cg * kInvVeilA + kBaseG * kVeilA);
            s.data[dst_off + 2U] = ClampByte(cb * kInvVeilA + kBaseB * kVeilA);
            s.data[dst_off + 3U] = base_alpha;
        }
    }
}
} // namespace vanilla_fnt_detail

struct VanillaDiscPanelStyle
{
    bool vanilla_disc_style = false;
    VanillaBitmapFontView vanilla_font{};
    const std::uint8_t* disc_backdrop_rgba8 = nullptr;
    std::uint32_t disc_backdrop_width = 0U;
    std::uint32_t disc_backdrop_height = 0U;
};

// [any thread; pure, bounded] Expands an indexed PS2 font atlas (1 byte per pixel + 4-byte
// raw GS RGBA palette entries) into straight RGBA8 pixels. Fails closed on dimension overflow,
// malformed palette stride, or out-of-range palette indices without mutating out_rgba8.
[[nodiscard]] inline bool ExpandIndexedFontAtlasToRgba8(
    const std::uint32_t width, const std::uint32_t height,
    const std::span<const std::uint8_t> indices,
    const std::span<const std::uint8_t> palette_gs_rgba_bytes,
    const bool uses_palette_alpha,
    std::vector<std::uint8_t>& out_rgba8) noexcept
{
    if (width == 0U || height == 0U ||
        width > vanilla_fnt_detail::kMaxAtlasDimension ||
        height > vanilla_fnt_detail::kMaxAtlasDimension)
    {
        return false;
    }
    const std::size_t pixel_count =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (indices.size() < pixel_count)
        return false;
    if (palette_gs_rgba_bytes.size() < 4U || (palette_gs_rgba_bytes.size() % 4U) != 0U)
        return false;

    const std::size_t palette_entries = palette_gs_rgba_bytes.size() / 4U;
    for (std::size_t i = 0U; i < pixel_count; ++i)
    {
        if (static_cast<std::size_t>(indices[i]) >= palette_entries)
            return false;
    }

    try
    {
        std::vector<std::uint8_t> expanded(pixel_count * 4U, 0U);
        for (std::size_t i = 0U; i < pixel_count; ++i)
        {
            const std::size_t poff = static_cast<std::size_t>(indices[i]) * 4U;
            const std::uint8_t r = palette_gs_rgba_bytes[poff + 0U];
            const std::uint8_t g = palette_gs_rgba_bytes[poff + 1U];
            const std::uint8_t b = palette_gs_rgba_bytes[poff + 2U];
            const std::uint8_t raw_a = palette_gs_rgba_bytes[poff + 3U];
            std::uint8_t a = 0U;
            if (uses_palette_alpha)
            {
                const std::uint32_t scaled =
                    (static_cast<std::uint32_t>(raw_a) * 255U + 64U) / 128U;
                a = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, scaled));
            }
            else
            {
                const std::uint32_t luma =
                    (static_cast<std::uint32_t>(r) * 77U +
                     static_cast<std::uint32_t>(g) * 150U +
                     static_cast<std::uint32_t>(b) * 29U + 128U) >> 8U;
                a = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, luma));
            }
            const std::size_t dst = i * 4U;
            expanded[dst + 0U] = r;
            expanded[dst + 1U] = g;
            expanded[dst + 2U] = b;
            expanded[dst + 3U] = a;
        }
        out_rgba8.swap(expanded);
        return true;
    }
    catch (...)
    {
        return false;
    }
}

[[nodiscard]] inline float MeasureVanillaBitmapTextWidth(
    const VanillaBitmapFontView& view, const std::string_view text,
    const float pixel_height, const float extra_tracking_px = 1.0F) noexcept
{
    if (text.empty() || !std::isfinite(pixel_height) || pixel_height <= 0.0F)
        return 0.0F;
    if (!view.valid())
        return ipca_ui::MeasureIpcaTextWidth(text, pixel_height, 0.14F);

    const float ref_cell_h = vanilla_fnt_detail::ReferenceCellHeightTexels(view);
    const float track = std::isfinite(extra_tracking_px) ? std::max(0.0F, extra_tracking_px) : 0.0F;
    float total = 0.0F;
    for (std::size_t i = 0U; i < text.size(); ++i)
    {
        total += vanilla_fnt_detail::GlyphAdvancePx(view, text[i], pixel_height, ref_cell_h);
        if (i + 1U < text.size())
            total += track;
    }
    return total;
}

inline void DrawVanillaBitmapTextRgba8(const ipca_ui::Rgba8Surface s,
    const VanillaBitmapFontView& view, const std::string_view text,
    const float x, const float y, const float pixel_height,
    const ipca_ui::Rgba8 color, const bool drop_shadow = true,
    const ipca_ui::Rgba8 glow_color = {0U, 0U, 0U, 0U},
    const float max_width_px = 0.0F) noexcept
{
    if (!s.valid() || text.empty() || !std::isfinite(pixel_height) || pixel_height <= 0.0F)
        return;

    constexpr float kDefaultTrackingPx = 1.0F;
    const bool has_max_w = std::isfinite(max_width_px) && max_width_px > 0.0F;

    if (!view.valid())
    {
        float eff_h = pixel_height;
        float eff_y = y;
        if (has_max_w)
        {
            const float measured = ipca_ui::MeasureIpcaTextWidth(text, pixel_height, 0.14F);
            if (measured > max_width_px && measured > 1.0e-3F)
            {
                eff_h = std::max(5.5F, pixel_height * (max_width_px / measured));
                eff_y = y + (pixel_height - eff_h) * 0.5F;
            }
        }
        ipca_ui::DrawIpcaTextRgba8(s, text, x, eff_y, eff_h, color, 0.14F, drop_shadow,
            glow_color, has_max_w ? max_width_px : 1.0e6F);
        return;
    }

    float eff_h = pixel_height;
    float eff_y = y;
    float eff_track = kDefaultTrackingPx;
    if (has_max_w)
    {
        const float measured = MeasureVanillaBitmapTextWidth(view, text, pixel_height, eff_track);
        if (measured > max_width_px && measured > 1.0e-3F)
        {
            const float ratio = max_width_px / measured;
            eff_h = std::max(5.5F, pixel_height * ratio);
            eff_track = kDefaultTrackingPx * (eff_h / pixel_height);
            eff_y = y + (pixel_height - eff_h) * 0.5F;
        }
    }

    const float ref_cell_h = vanilla_fnt_detail::ReferenceCellHeightTexels(view);
    float cursor = x;
    for (std::size_t i = 0U; i < text.size(); ++i)
    {
        const char ch = text[i];
        const auto cp = static_cast<std::uint32_t>(static_cast<unsigned char>(ch));
        const float adv = vanilla_fnt_detail::GlyphAdvancePx(view, ch, eff_h, ref_cell_h);
        if (has_max_w && (cursor - x + adv) > max_width_px + 0.5F)
            break;

        if (cp != 0x20U)
        {
            if (const VanillaGlyphUvRect* g = vanilla_fnt_detail::LookupGlyphForCodepoint(view, cp))
            {
                vanilla_fnt_detail::RasterizeOneVanillaGlyph(
                    s, view, *g, cursor, eff_y, adv, eff_h, color, drop_shadow, glow_color);
            }
            else
            {
                const std::string_view single(&ch, 1U);
                ipca_ui::DrawIpcaTextRgba8(
                    s, single, cursor, eff_y, eff_h, color, 0.0F, drop_shadow, glow_color, adv + 1.0F);
            }
        }
        cursor += adv + eff_track;
    }
}

enum class VanillaCommandCenterHover : std::uint8_t
{
    None = 0U,
    Tab0 = 1U,
    Tab1 = 2U,
    Tab2 = 3U,
    Tab3 = 4U,
    Row0 = 5U,
    Row1 = 6U,
    Row2 = 7U,
    Row3 = 8U,
    Row4 = 9U,
    Row5 = 10U,
    ToggleRanks = 11U,
    ToggleTheme = 12U,
};

struct VanillaCommandCenterViewData
{
    std::string_view active_zone_code;
    std::string_view active_zone_label;
    std::uint32_t selected_row = 0U;
    std::uint32_t zones_completed = 0U;
    std::uint32_t zones_total = 0U;
    std::uint32_t agent_body_variant = 1U;
    std::uint32_t agent_head_variant = 1U;
    std::uint32_t agent_variant_count = 12U;
    bool selected_zone_locked = false;
    bool vanilla_style = true;
    VanillaBitmapFontView vanilla_font{};
    std::string_view agency_rank_label{};
    std::string_view campaign_stats_line{};
    std::uint32_t completed_mission_mask = 0U;
    std::string_view agency_medals_line{};
    std::string_view sub_view_tab_hint{};
    std::string_view sub_view_heading{};
    std::string_view sub_view_subheading{};
    std::array<std::string_view, 10U> sub_view_lines{};
    std::size_t sub_view_line_count = 0U;
    VanillaCommandCenterHover hover = VanillaCommandCenterHover::None;
};

inline constexpr std::uint32_t kVanillaCommandCenterWidth = 640U;
inline constexpr std::uint32_t kVanillaCommandCenterHeight = 448U;

// [game/main/render thread; pure, allocation-free] Rasterizes the authentic 2004 PS2
// Command Center hub (dark midnight-teal PDA backdrop, wireframe globe rings, metallic
// header/footer rules, top-left Agent/Rank/Zones block, and centered glowing ice-blue
// bracketed menu) into a caller-provided RGBA8 buffer (640x448). Trailing bytes are
// never modified.
inline void RasterizeVanillaCommandCenterRgba8(
    std::span<std::uint8_t> rgba8_out, const std::uint32_t width,
    const std::uint32_t height, const VanillaCommandCenterViewData& data) noexcept
{
    using namespace ipca_ui;
    const Rgba8Surface s = MakeSurface(rgba8_out, width, height);
    if (!s.valid())
        return;

    ClearSurface(s, Rgba8{0U, 0U, 0U, 0U});
    vanilla_fnt_detail::DrawPs2PdaBackdropRgba8(
        s, 0, 0, static_cast<int>(width), static_cast<int>(height), 255U, true);

    const float fw = static_cast<float>(width);
    const float fh = static_cast<float>(height);
    if ((data.completed_mission_mask & 0x3FFFFU) != 0U && fw >= 420.0F && fh >= 380.0F)
    {
        const float orbit_cx = fw * 0.50F;
        const float orbit_cy = fh * 0.50F;
        const float orbit_r = std::min(fw, fh) * 0.43F;
        constexpr float kTwoPi = 6.2831853071795864769F;
        for (std::uint32_t k = 0U; k < 18U; ++k)
        {
            const float angle = (kTwoPi * static_cast<float>(k)) / 18.0F - 1.57079632679F;
            const float nx = orbit_cx + std::cos(angle) * orbit_r;
            const float ny = orbit_cy + std::sin(angle) * orbit_r;
            const bool cleared = (data.completed_mission_mask & (1U << k)) != 0U;
            if (cleared)
            {
                DrawFilledCircleAa(s, nx, ny, 5.2F, Rgba8{32U, 198U, 134U, 88U});
                DrawFilledCircleAa(s, nx, ny, 2.7F, Rgba8{96U, 246U, 178U, 238U});
            }
            else
            {
                DrawFilledCircleAa(s, nx, ny, 2.0F, Rgba8{88U, 136U, 170U, 118U});
            }
        }
    }
    const Rgba8 ps2_white{236U, 246U, 255U, 255U};
    const Rgba8 ps2_ice{148U, 214U, 252U, 255U};
    const Rgba8 ps2_silver{186U, 210U, 232U, 244U};
    const Rgba8 ps2_muted{128U, 162U, 192U, 235U};
    const Rgba8 ps2_amber{244U, 206U, 96U, 255U};
    const Rgba8 ps2_glow{54U, 152U, 238U, 108U};

    const auto measure_txt = [&](const std::string_view sv, const float h) noexcept {
        return MeasureVanillaBitmapTextWidth(data.vanilla_font, sv, h, 1.0F);
    };

    // 1. Top Command Center header bar + active zone header above metallic rule (y=37).
    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "COMMAND CENTER", 22.0F, 13.0F, 13.5F,
        ps2_white, true, ps2_glow, std::max(80.0F, fw * 0.45F));

    {
        StackText zone_hdr;
        if (!data.active_zone_label.empty())
            zone_hdr.Append(data.active_zone_label);
        else if (!data.active_zone_code.empty())
            zone_hdr.Append(data.active_zone_code);
        else
            zone_hdr.Append("OPERATIONAL BRIEFING");
        if (data.selected_zone_locked)
            zone_hdr.Append(" [LOCKED]");

        const float max_zone_w = std::max(80.0F, fw * 0.48F);
        const float raw_zw = measure_txt(zone_hdr.View(), 10.5F);
        const float eff_zw = std::min(raw_zw, max_zone_w);
        const float zx = std::max(22.0F, fw - 22.0F - eff_zw);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, zone_hdr.View(), zx, 16.0F, 10.5F,
            data.selected_zone_locked ? ps2_amber : ps2_ice, true, {0U, 0U, 0U, 0U}, max_zone_w);
    }

    if (fw > 28.0F && fh > 42.0F)
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, fw - 14.0F, 37.0F);

    // 2. Top-left Agent / Rank / Zones dossier block (manual_n27.jpg).
    {
        const std::uint32_t var_count = std::max<std::uint32_t>(1U, data.agent_variant_count);
        const std::uint32_t body_var =
            std::clamp<std::uint32_t>(data.agent_body_variant, 1U, var_count);
        const std::uint32_t head_var =
            std::clamp<std::uint32_t>(data.agent_head_variant, 1U, var_count);

        StackText agent_val;
        agent_val.Append("BODY ");
        agent_val.AppendU32(body_var);
        agent_val.AppendChar('/');
        agent_val.AppendU32(var_count);
        agent_val.Append("  HEAD ");
        agent_val.AppendU32(head_var);
        agent_val.AppendChar('/');
        agent_val.AppendU32(var_count);

        std::string_view rank_label = !data.agency_rank_label.empty()
            ? data.agency_rank_label
            : std::string_view{"FIELD AGENT"};
        if (data.agency_rank_label.empty())
        {
            if (data.zones_completed >= 14U ||
                (data.zones_total > 0U && data.zones_completed >= data.zones_total))
            {
                rank_label = "FIELD SUPERVISOR";
            }
            else if (data.zones_completed >= 8U)
            {
                rank_label = "INTELLIGENCE OFFICER";
            }
            else if (data.zones_completed >= 3U)
            {
                rank_label = "FIELD OFFICER";
            }
        }

        StackText zones_val;
        zones_val.AppendU32(data.zones_completed);
        if (data.zones_total > 0U)
        {
            zones_val.Append(" / ");
            zones_val.AppendU32(data.zones_total);
        }
        zones_val.Append(" CLEARED");

        constexpr float kLblX = 24.0F;
        constexpr float kValX = 82.0F;
        constexpr float kMetaH = 9.0F;
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "AGENT:", kLblX, 49.0F, kMetaH,
            ps2_muted, true, {0U, 0U, 0U, 0U}, 54.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, agent_val.View(), kValX, 49.0F, kMetaH,
            ps2_white, true, {0U, 0U, 0U, 0U}, 260.0F);

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "RANK:", kLblX, 64.0F, kMetaH,
            ps2_muted, true, {0U, 0U, 0U, 0U}, 54.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, rank_label, kValX, 64.0F, kMetaH,
            ps2_ice, true, {0U, 0U, 0U, 0U}, 260.0F);

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "ZONES:", kLblX, 79.0F, kMetaH,
            ps2_muted, true, {0U, 0U, 0U, 0U}, 54.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, zones_val.View(), kValX, 79.0F, kMetaH,
            ps2_white, true, {0U, 0U, 0U, 0U}, 260.0F);

        if (!data.active_zone_code.empty() && fw >= 420.0F)
        {
            if (data.hover == VanillaCommandCenterHover::ToggleRanks)
            {
                FillRoundedRectAa(s, std::max(22.0F, fw - 220.0F), 56.0F, 200.0F, 26.0F, 2.5F,
                    Rgba8{14U, 42U, 72U, 155U}, Rgba8{120U, 194U, 248U, 195U}, 1.0F);
            }
            StackText sec_txt;
            sec_txt.Append("SECTOR: ");
            sec_txt.Append(data.active_zone_code);
            const float sw = std::min(190.0F, measure_txt(sec_txt.View(), 8.8F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, sec_txt.View(),
                fw - 22.0F - sw, 49.0F, 8.8F, ps2_muted, true, {0U, 0U, 0U, 0U}, 190.0F);

            const std::string_view status_txt =
                data.selected_zone_locked ? "STATUS: LOCKED" : "STATUS: DEPLOY READY";
            const float stw = std::min(190.0F, measure_txt(status_txt, 8.8F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, status_txt,
                fw - 22.0F - stw, 64.0F, 8.8F,
                data.selected_zone_locked ? ps2_amber : ps2_ice, true, {0U, 0U, 0U, 0U}, 190.0F);

            if (!data.campaign_stats_line.empty())
            {
                const float csw = std::min(260.0F, measure_txt(data.campaign_stats_line, 7.6F));
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, data.campaign_stats_line,
                    fw - 22.0F - csw, 79.5F, 7.6F, ps2_silver, true, {0U, 0U, 0U, 0U}, 260.0F);
            }
        }

        if (!data.sub_view_tab_hint.empty())
        {
            if (data.hover >= VanillaCommandCenterHover::Tab0 &&
                data.hover <= VanillaCommandCenterHover::Tab3)
            {
                const std::size_t tidx = static_cast<std::size_t>(data.hover) -
                    static_cast<std::size_t>(VanillaCommandCenterHover::Tab0);
                const float qx = 20.0F + static_cast<float>(tidx) * 70.0F;
                FillRoundedRectAa(s, qx, 89.0F, 68.0F, 18.0F, 2.0F,
                    Rgba8{14U, 42U, 72U, 155U}, Rgba8{120U, 194U, 248U, 195U}, 1.0F);
            }
            const float max_th_w = std::max(80.0F, fw * 0.45F - 24.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, data.sub_view_tab_hint,
                kLblX, 93.5F, 7.6F, ps2_ice, true, {0U, 0U, 0U, 0U}, max_th_w);
        }
        if (!data.agency_medals_line.empty() && fw >= 320.0F)
        {
            const float max_med_w = std::min(300.0F, std::max(100.0F, fw * 0.50F - 20.0F));
            const float mw = std::min(max_med_w, measure_txt(data.agency_medals_line, 7.4F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, data.agency_medals_line,
                fw - 22.0F - mw, 93.0F, 7.4F, ps2_amber, true, {0U, 0U, 0U, 0U}, max_med_w);
        }
    }

    // 3. Centered 6-row bracketed Command Center menu (Hub) or structured sub-view card.
    const bool has_sub_view =
        !data.sub_view_heading.empty() || data.sub_view_line_count > 0U;
    if (has_sub_view)
    {
        const float card_x = 22.0F;
        const float card_y = 112.0F;
        const float card_w = std::max(160.0F, fw - 44.0F);
        const float card_h = std::max(120.0F, std::min(276.0F, fh - 172.0F));
        FillRoundedRectAa(s, card_x, card_y, card_w, card_h, 3.0F,
            Rgba8{6U, 15U, 28U, 232U}, Rgba8{118U, 196U, 246U, 210U}, 1.1F);
        FillRectBlend(s, static_cast<int>(card_x + 2.0F), static_cast<int>(card_y + 8.0F),
            3, static_cast<int>(card_h - 16.0F), ps2_ice);

        const std::string_view heading = data.sub_view_heading.empty()
            ? std::string_view{"COMMAND CENTER INTEL"}
            : data.sub_view_heading;
        const float hdr_max_w = data.sub_view_subheading.empty()
            ? std::max(100.0F, card_w - 28.0F)
            : std::max(100.0F, (card_w - 32.0F) * 0.56F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, heading,
            card_x + 14.0F, card_y + 9.0F, 10.2F, ps2_amber, true, ps2_glow, hdr_max_w);

        if (!data.sub_view_subheading.empty())
        {
            const float sub_max_w = std::max(80.0F, (card_w - 32.0F) * 0.42F);
            const float sub_w = std::min(sub_max_w, measure_txt(data.sub_view_subheading, 8.2F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, data.sub_view_subheading,
                card_x + card_w - 14.0F - sub_w, card_y + 10.5F, 8.2F, ps2_ice, true,
                {0U, 0U, 0U, 0U}, sub_max_w);
        }
        DrawLineAa(s, card_x + 12.0F, card_y + 26.0F, card_x + card_w - 12.0F, card_y + 26.0F,
            0.9F, Rgba8{118U, 174U, 214U, 175U});

        const std::size_t line_n =
            std::min<std::size_t>(data.sub_view_line_count, data.sub_view_lines.size());
        const float body_y0 = card_y + 32.0F;
        const float body_h = std::max(40.0F, card_h - 40.0F);
        const float stride = line_n <= 7U
            ? std::min(28.0F, body_h / static_cast<float>(std::max<std::size_t>(line_n, 1U)))
            : std::min(23.0F, body_h / static_cast<float>(line_n));
        const float text_h = line_n <= 7U ? 9.0F : 8.0F;
        const float row_h = std::max(12.0F, stride - 3.0F);
        const float text_max_w = std::max(100.0F, card_w - 38.0F);

        for (std::size_t i = 0U; i < line_n; ++i)
        {
            const float ry = body_y0 + static_cast<float>(i) * stride;
            const std::string_view line = data.sub_view_lines[i];
            const bool highlight_row =
                (!line.empty() && line.front() == '>') ||
                line.find("[CURRENT]") != std::string_view::npos ||
                line.find("[ACTIVE]") != std::string_view::npos;
            const bool earned_row =
                line.find("[EARNED]") != std::string_view::npos ||
                line.find("CLEARED") != std::string_view::npos;
            const bool locked_row =
                line.find("[LOCKED]") != std::string_view::npos;
            if (highlight_row)
            {
                FillRoundedRectAa(s, card_x + 12.0F, ry, card_w - 24.0F, row_h, 2.0F,
                    Rgba8{18U, 48U, 82U, 216U}, Rgba8{244U, 206U, 96U, 220U}, 0.9F);
            }
            else if ((i % 2U) == 0U)
            {
                FillRoundedRectAa(s, card_x + 12.0F, ry, card_w - 24.0F, row_h, 2.0F,
                    Rgba8{12U, 28U, 48U, 138U});
            }
            const Rgba8 dot_col = highlight_row
                ? ps2_amber
                : (earned_row ? Rgba8{92U, 218U, 148U, 255U}
                              : (locked_row ? ps2_muted : ps2_ice));
            DrawFilledCircleAa(s, card_x + 20.0F, ry + row_h * 0.5F, 2.0F, dot_col);
            const Rgba8 row_col = highlight_row
                ? ps2_amber
                : (earned_row ? Rgba8{118U, 238U, 168U, 255U}
                              : (locked_row ? ps2_muted : ps2_white));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, line,
                card_x + 27.0F, ry + (row_h - text_h) * 0.5F, text_h, row_col, true,
                highlight_row ? ps2_glow : Rgba8{0U, 0U, 0U, 0U}, text_max_w);
        }
    }
    else
    {
        constexpr std::size_t kMenuCount = 6U;
        const std::array<std::string_view, kMenuCount> labels{{
            data.selected_zone_locked ? "DEPLOY MISSION [LOCKED]" : "DEPLOY MISSION",
            "SELECT ZONE",
            "PERSONNEL & SAVES (F8)",
            "OPTIONS & GRAPHICS (F2)",
            "ONLINE / LAN CELL (SHIFT+F2)",
            "RETURN TO TITLE",
        }};
        const std::uint32_t selected =
            std::min<std::uint32_t>(data.selected_row, static_cast<std::uint32_t>(kMenuCount - 1U));
        const float cx = fw * 0.5F;
        const float max_row_w = std::max(120.0F, fw - 96.0F);

        for (std::size_t i = 0U; i < kMenuCount; ++i)
        {
            const bool is_sel = (static_cast<std::uint32_t>(i) == selected);
            const bool is_hov = !is_sel &&
                static_cast<std::uint32_t>(data.hover) ==
                    static_cast<std::uint32_t>(VanillaCommandCenterHover::Row0) +
                        static_cast<std::uint32_t>(i);
            const bool is_locked_row = (i == 0U && data.selected_zone_locked);
            const float row_h = is_sel ? 13.0F : 11.8F;
            const float row_y = 138.0F + static_cast<float>(i) * 38.0F;
            const float raw_w = measure_txt(labels[i], row_h);
            const float eff_w = std::min(raw_w, max_row_w);
            const float tx = cx - eff_w * 0.5F;

            if (is_sel)
            {
                vanilla_fnt_detail::DrawPs2SelectionBrackets(s, tx, row_y, eff_w, row_h);
            }
            else if (is_hov)
            {
                FillRoundedRectAa(s, std::max(24.0F, tx - 14.0F), row_y - 5.0F,
                    std::min(fw - 48.0F, eff_w + 28.0F), row_h + 10.0F, 2.5F,
                    Rgba8{14U, 42U, 72U, 155U}, Rgba8{120U, 194U, 248U, 195U}, 1.0F);
            }

            const Rgba8 text_col = is_sel
                ? (is_locked_row ? ps2_amber : Rgba8{246U, 252U, 255U, 255U})
                : (is_hov ? (is_locked_row ? ps2_amber : ps2_white)
                          : (is_locked_row ? Rgba8{176U, 154U, 102U, 235U} : ps2_silver));
            const Rgba8 glow_col = is_sel ? ps2_glow : Rgba8{0U, 0U, 0U, 0U};

            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, labels[i], tx, row_y, row_h,
                text_col, true, glow_col, max_row_w);
        }
    }

    // 4. Bottom navigation bar below metallic rule (y=396).
    if (fh >= 424.0F)
    {
        if (fw > 28.0F)
            vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, fw - 14.0F, 396.0F);
        if (data.hover == VanillaCommandCenterHover::ToggleTheme && fw >= 160.0F)
        {
            FillRoundedRectAa(s, 40.0F, 405.0F, fw - 80.0F, 24.0F, 2.5F,
                Rgba8{14U, 42U, 72U, 155U}, Rgba8{120U, 194U, 248U, 195U}, 1.0F);
        }
        const std::string_view prompt = data.vanilla_style
            ? "[UP/DN] NAVIGATE    [ENTER] SELECT    [HOME] UI: VANILLA"
            : "[UP/DN] NAVIGATE    [ENTER] SELECT    [HOME] UI: CUSTOM";
        const float max_pw = std::max(120.0F, fw - 40.0F);
        const float pw = std::min(max_pw, measure_txt(prompt, 9.0F));
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, prompt,
            (fw - pw) * 0.5F, 412.0F, 9.0F, ps2_ice, true, {0U, 0U, 0U, 0U}, max_pw);
    }
}
} // namespace omega::app
