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

// Classic 2004 PS2 cobalt matrix-grid backdrop & glowing horizontal rules shared across
// Vanilla Disc views (Pause Menu & Debrief) without touching ipca_ui_theme.h.
inline void DrawPs2CobaltMatrixGrid(const ipca_ui::Rgba8Surface s,
    const int x, const int y, const int width, const int height,
    const int step = 16) noexcept
{
    using namespace ipca_ui;
    if (!s.valid() || width <= 0 || height <= 0 || step <= 2)
        return;
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(static_cast<int>(s.width), x + width);
    const int y1 = std::min(static_cast<int>(s.height), y + height);
    const Rgba8 grid_line{34U, 102U, 224U, 26U};
    const Rgba8 grid_node{96U, 174U, 255U, 52U};

    for (int py = y0; py < y1; ++py)
    {
        const bool on_row = ((py - y0) % step) == 0;
        for (int px = x0; px < x1; ++px)
        {
            const bool on_col = ((px - x0) % step) == 0;
            if (on_row && on_col)
                BlendPixelRgba8(s, px, py, grid_node, 1.0F);
            else if (on_row || on_col)
                BlendPixelRgba8(s, px, py, grid_line, 1.0F);
        }
    }
}

inline void DrawPs2CobaltRule(const ipca_ui::Rgba8Surface s,
    const float x0, const float x1, const float y,
    const float thickness = 1.5F, const float glow_radius = 2.6F) noexcept
{
    using namespace ipca_ui;
    DrawLineAa(s, x0, y, x1, y, thickness,
        Rgba8{62U, 140U, 255U, 255U}, Rgba8{34U, 106U, 236U, 145U}, glow_radius);
}
} // namespace vanilla_fnt_detail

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
} // namespace omega::app
