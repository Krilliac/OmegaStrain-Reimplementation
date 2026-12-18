#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace omega::app
{
inline constexpr std::uint32_t kEnhancedHudWidth = 640U;
inline constexpr std::uint32_t kEnhancedHudHeight = 448U;
inline constexpr std::size_t kEnhancedHudSubRectCount = 5U;

struct EnhancedHudSubRect
{
    std::uint32_t x = 0U;
    std::uint32_t y = 0U;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
};

// 5 compact 640x448 sub-rects (total blits = 5 <= kMaximumRenderTextureBlitsPerFrame = 8):
// [0] Top Objective Compass Bar:     x=96,  y=8,   w=448, h=24
// [1] Bottom-Left Health/Stealth:    x=14,  y=386, w=204, h=50
// [2] Bottom-Right Weapon/Ammo Card: x=422, y=386, w=204, h=50
// [3] Center Horizontal Reticle Bar: x=310, y=223, w=20,  h=2
// [4] Center Vertical Reticle Bar:   x=319, y=214, w=2,   h=20
inline constexpr std::array<EnhancedHudSubRect, kEnhancedHudSubRectCount> kEnhancedHudSubRects{{
    {96U, 8U, 448U, 24U},
    {14U, 386U, 204U, 50U},
    {422U, 386U, 204U, 50U},
    {310U, 223U, 20U, 2U},
    {319U, 214U, 2U, 20U},
}};

struct EnhancedTacticalHudData
{
    std::string_view level_code;
    std::uint32_t health_percent = 100U;
    std::uint32_t ammo_in_mag = 0U;
    std::uint32_t ammo_reserve = 0U;
    std::uint32_t weapon_slot = 0U;
    std::string_view weapon_label = "PRIMARY";
    std::uint32_t objectives_completed = 0U;
    std::uint32_t objectives_total = 0U;
    std::uint32_t objective_distance_meters = 0U;
    char objective_bearing_arrow = '^';
    bool has_objective_target = false;
    std::uint8_t awareness_level = 0U; // 0=HIDDEN, 1=SEARCH, 2=ALERT
    bool in_cover = false;
    bool flashlight_on = false;
    bool aiming = false;
    bool hit_marker_active = false;
    bool high_contrast = false;
    bool enhanced_preset = true;
};

namespace enhanced_tactical_hud_detail
{
using Color = std::array<std::uint8_t, 4U>;

struct StackLine final
{
    std::array<char, 96U> buf{};
    std::size_t len = 0U;

    void Append(const std::string_view sv) noexcept
    {
        const std::size_t avail = buf.size() - len;
        const std::size_t count = std::min(avail, sv.size());
        for (std::size_t i = 0U; i < count; ++i)
            buf[len + i] = sv[i];
        len += count;
    }

    void AppendChar(const char ch) noexcept
    {
        if (len < buf.size())
            buf[len++] = ch;
    }

    void AppendU32(const std::uint32_t value) noexcept
    {
        std::array<char, 16U> tmp{};
        const auto [ptr, ec] = std::to_chars(tmp.data(), tmp.data() + tmp.size(), value);
        if (ec == std::errc{})
            Append(std::string_view(tmp.data(), static_cast<std::size_t>(ptr - tmp.data())));
    }

    [[nodiscard]] std::string_view View() const noexcept
    {
        return std::string_view(buf.data(), len);
    }
};

inline void FillClippedRect(const std::span<std::uint8_t> pixels, const std::uint32_t canvas_w,
    const std::uint32_t canvas_h, const EnhancedHudSubRect clip, const std::uint32_t x,
    const std::uint32_t y, const std::uint32_t width, const std::uint32_t height,
    const Color color) noexcept
{
    if (width == 0U || height == 0U || clip.width == 0U || clip.height == 0U)
        return;
    const std::uint32_t clip_right = std::min(canvas_w, clip.x + clip.width);
    const std::uint32_t clip_bottom = std::min(canvas_h, clip.y + clip.height);
    if (clip.x >= clip_right || clip.y >= clip_bottom)
        return;
    const std::uint32_t start_x = std::max(x, clip.x);
    const std::uint32_t start_y = std::max(y, clip.y);
    if (start_x >= clip_right || start_y >= clip_bottom)
        return;
    const std::uint32_t end_x = std::min(clip_right, x + std::min(width, clip_right - x));
    const std::uint32_t end_y = std::min(clip_bottom, y + std::min(height, clip_bottom - y));
    for (std::uint32_t py = start_y; py < end_y; ++py)
    {
        const std::size_t row_base = static_cast<std::size_t>(py) * canvas_w;
        for (std::uint32_t px = start_x; px < end_x; ++px)
        {
            const std::size_t offset = (row_base + px) * 4U;
            pixels[offset + 0U] = color[0U];
            pixels[offset + 1U] = color[1U];
            pixels[offset + 2U] = color[2U];
            pixels[offset + 3U] = color[3U];
        }
    }
}

inline void StrokeClippedRect(const std::span<std::uint8_t> pixels, const std::uint32_t canvas_w,
    const std::uint32_t canvas_h, const EnhancedHudSubRect clip, const std::uint32_t x,
    const std::uint32_t y, const std::uint32_t width, const std::uint32_t height,
    const std::uint32_t thickness, const Color color) noexcept
{
    if (width == 0U || height == 0U || thickness == 0U)
        return;
    const std::uint32_t t = std::min(thickness, std::min(width, height));
    FillClippedRect(pixels, canvas_w, canvas_h, clip, x, y, width, t, color);
    FillClippedRect(pixels, canvas_w, canvas_h, clip, x, y + height - t, width, t, color);
    FillClippedRect(pixels, canvas_w, canvas_h, clip, x, y, t, height, color);
    FillClippedRect(pixels, canvas_w, canvas_h, clip, x + width - t, y, t, height, color);
}

template <typename GlyphFn>
inline void DrawClippedText(const std::span<std::uint8_t> pixels, const std::uint32_t canvas_w,
    const std::uint32_t canvas_h, const EnhancedHudSubRect clip, const std::string_view text,
    const std::uint32_t x, const std::uint32_t y, const Color color, const std::uint32_t scale,
    const std::size_t max_chars, GlyphFn&& glyph) noexcept
{
    if (scale == 0U)
        return;
    const std::uint32_t clip_right = std::min(canvas_w, clip.x + clip.width);
    if (x >= clip_right)
        return;
    std::uint32_t cursor = x;
    for (char ch : text.substr(0U, max_chars))
    {
        if (cursor >= clip_right || 5U * scale > clip_right - cursor)
            break;
        if (ch >= 'a' && ch <= 'z')
            ch = static_cast<char>(ch - ('a' - 'A'));
        const auto rows = glyph(ch);
        for (std::uint32_t gy = 0U; gy < 7U; ++gy)
        {
            for (std::uint32_t gx = 0U; gx < 5U; ++gx)
            {
                if ((rows[gy] & (1U << (4U - gx))) != 0U)
                {
                    FillClippedRect(pixels, canvas_w, canvas_h, clip, cursor + gx * scale,
                        y + gy * scale, scale, scale, color);
                }
            }
        }
        if (6U * scale > clip_right - cursor)
            break;
        cursor += 6U * scale;
    }
}

[[nodiscard]] constexpr char SanitizeBearingArrow(const char ch) noexcept
{
    if (ch == '^' || ch == 'v' || ch == 'V' || ch == '<' || ch == '>')
        return ch;
    return '^';
}
} // namespace enhanced_tactical_hud_detail

// [game/main/render thread; pure, allocation-free] Rasterizes the 5-sub-rect
// Enhanced Tactical HUD directly into `kEnhancedHudSubRects` inside a caller-provided
// RGBA8 buffer (typically 640x448). Pixels outside the 5 sub-rects are never modified.
template <typename GlyphFn>
inline void RasterizeEnhancedHudPanelRgba8(std::span<std::uint8_t> rgba8_out,
    const std::uint32_t width, const std::uint32_t height,
    const EnhancedTacticalHudData& data, GlyphFn&& glyph_fn) noexcept
{
    if (width == 0U || height == 0U)
        return;
    const std::uint64_t required_bytes =
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ULL;
    if (rgba8_out.size() < required_bytes)
        return;

    using namespace enhanced_tactical_hud_detail;
    const bool hc = data.high_contrast;
    const Color card_bg = hc ? Color{0U, 0U, 0U, 255U} : Color{10U, 18U, 28U, 255U};
    const Color border = hc ? Color{255U, 255U, 0U, 255U} : Color{66U, 128U, 160U, 255U};
    const Color accent = hc ? Color{255U, 255U, 0U, 255U}
                            : (data.enhanced_preset ? Color{126U, 219U, 235U, 255U}
                                                    : Color{170U, 200U, 216U, 255U});
    const Color ink = hc ? Color{255U, 255U, 255U, 255U} : Color{230U, 242U, 248U, 255U};
    const Color muted = hc ? Color{210U, 210U, 210U, 255U} : Color{130U, 156U, 174U, 255U};
    const Color track_bg = hc ? Color{28U, 28U, 28U, 255U} : Color{24U, 36U, 50U, 255U};
    const Color dark_ink = Color{8U, 14U, 20U, 255U};
    const Color green = hc ? Color{0U, 255U, 128U, 255U} : Color{76U, 214U, 132U, 255U};
    const Color amber = hc ? Color{255U, 255U, 0U, 255U} : Color{255U, 198U, 76U, 255U};
    const Color crimson = hc ? Color{255U, 64U, 64U, 255U} : Color{238U, 72U, 72U, 255U};

    // [0] Top Objective Compass Bar (x=96, y=8, w=448, h=24).
    {
        const EnhancedHudSubRect r = kEnhancedHudSubRects[0U];
        FillClippedRect(rgba8_out, width, height, r, r.x, r.y, r.width, r.height, card_bg);
        StrokeClippedRect(rgba8_out, width, height, r, r.x, r.y, r.width, r.height, 1U, border);
        FillClippedRect(rgba8_out, width, height, r, r.x, r.y, r.width, 2U, accent);

        StackLine top;
        top.Append(data.level_code.empty() ? std::string_view{"OP"} : data.level_code);
        top.Append(" | OBJ ");
        top.AppendU32(data.objectives_completed);
        top.AppendChar('/');
        top.AppendU32(data.objectives_total);
        top.Append(" | ");
        if (data.has_objective_target)
        {
            top.AppendU32(data.objective_distance_meters);
            top.Append("M ");
            top.AppendChar(SanitizeBearingArrow(data.objective_bearing_arrow));
        }
        else
        {
            top.Append("CLEAR");
        }
        top.Append(" | P:MENU F2:GFX");
        DrawClippedText(rgba8_out, width, height, r, top.View(), r.x + 8U, r.y + 9U, ink, 1U,
            72U, glyph_fn);
    }

    // [1] Bottom-Left Health / Stealth Card (x=14, y=386, w=204, h=50).
    {
        const EnhancedHudSubRect r = kEnhancedHudSubRects[1U];
        const Color awareness_col =
            data.awareness_level >= 2U ? crimson : (data.awareness_level == 1U ? amber : green);
        const std::string_view awareness_label = data.awareness_level >= 2U
            ? std::string_view{"STL:ALERT"}
            : (data.awareness_level == 1U ? std::string_view{"STL:SEARCH"}
                                          : std::string_view{"STL:HIDDEN"});

        const std::uint32_t hp = std::min(data.health_percent, 100U);
        const Color hp_col = hp >= 60U ? green : (hp >= 25U ? amber : crimson);

        FillClippedRect(rgba8_out, width, height, r, r.x, r.y, r.width, r.height, card_bg);
        StrokeClippedRect(rgba8_out, width, height, r, r.x, r.y, r.width, r.height, 1U, border);
        FillClippedRect(rgba8_out, width, height, r, r.x, r.y, 3U, r.height, awareness_col);

        StackLine hp_line;
        hp_line.Append("HP ");
        hp_line.AppendU32(hp);
        hp_line.AppendChar('%');
        DrawClippedText(rgba8_out, width, height, r, hp_line.View(), r.x + 9U, r.y + 6U, hp_col,
            1U, 12U, glyph_fn);

        // Cover (CVR) and Flashlight (FL) indicator pills.
        const std::uint32_t cvr_x = r.x + 132U;
        const std::uint32_t fl_x = r.x + 166U;
        FillClippedRect(rgba8_out, width, height, r, cvr_x, r.y + 4U, 28U, 11U,
            data.in_cover ? accent : track_bg);
        StrokeClippedRect(rgba8_out, width, height, r, cvr_x, r.y + 4U, 28U, 11U, 1U,
            data.in_cover ? accent : border);
        DrawClippedText(rgba8_out, width, height, r, "CVR", cvr_x + 5U, r.y + 6U,
            data.in_cover ? dark_ink : muted, 1U, 3U, glyph_fn);

        FillClippedRect(rgba8_out, width, height, r, fl_x, r.y + 4U, 26U, 11U,
            data.flashlight_on ? amber : track_bg);
        StrokeClippedRect(rgba8_out, width, height, r, fl_x, r.y + 4U, 26U, 11U, 1U,
            data.flashlight_on ? amber : border);
        DrawClippedText(rgba8_out, width, height, r, "FL", fl_x + 7U, r.y + 6U,
            data.flashlight_on ? dark_ink : muted, 1U, 2U, glyph_fn);

        // 10-segment color-coded health bar.
        const std::uint32_t bar_x = r.x + 9U;
        const std::uint32_t bar_y = r.y + 19U;
        FillClippedRect(rgba8_out, width, height, r, bar_x, bar_y, 186U, 10U, track_bg);
        for (std::uint32_t seg = 0U; seg < 10U; ++seg)
        {
            const std::uint32_t seg_x = bar_x + 4U + seg * 18U;
            const std::uint32_t seg_min = seg * 10U;
            if (hp > seg_min)
            {
                const std::uint32_t seg_hp = std::min(hp - seg_min, 10U);
                const std::uint32_t fill_w = (16U * seg_hp + 9U) / 10U;
                FillClippedRect(
                    rgba8_out, width, height, r, seg_x, bar_y + 2U, fill_w, 6U, hp_col);
            }
        }

        DrawClippedText(rgba8_out, width, height, r, awareness_label, r.x + 9U, r.y + 35U,
            awareness_col, 1U, 24U, glyph_fn);
    }

    // [2] Bottom-Right Weapon / Ammo Card (x=422, y=386, w=204, h=50).
    {
        const EnhancedHudSubRect r = kEnhancedHudSubRects[2U];
        FillClippedRect(rgba8_out, width, height, r, r.x, r.y, r.width, r.height, card_bg);
        StrokeClippedRect(rgba8_out, width, height, r, r.x, r.y, r.width, r.height, 1U, border);
        FillClippedRect(
            rgba8_out, width, height, r, r.x + r.width - 3U, r.y, 3U, r.height, accent);

        const std::string_view label =
            data.weapon_label.empty() ? std::string_view{"PRIMARY"} : data.weapon_label;
        DrawClippedText(
            rgba8_out, width, height, r, label, r.x + 8U, r.y + 7U, ink, 1U, 18U, glyph_fn);

        const std::uint32_t active_slot = data.weapon_slot < 3U ? data.weapon_slot : 0U;
        for (std::uint32_t s = 0U; s < 3U; ++s)
        {
            const std::uint32_t pill_x = r.x + 124U + s * 24U;
            const bool is_active = (s == active_slot);
            FillClippedRect(rgba8_out, width, height, r, pill_x, r.y + 4U, 20U, 13U,
                is_active ? accent : track_bg);
            StrokeClippedRect(rgba8_out, width, height, r, pill_x, r.y + 4U, 20U, 13U, 1U,
                is_active ? accent : border);
            StackLine slot_str;
            slot_str.AppendChar(static_cast<char>('1' + s));
            DrawClippedText(rgba8_out, width, height, r, slot_str.View(), pill_x + 7U, r.y + 7U,
                is_active ? dark_ink : muted, 1U, 1U, glyph_fn);
        }

        FillClippedRect(rgba8_out, width, height, r, r.x + 8U, r.y + 22U, r.width - 16U, 1U,
            border);

        StackLine ammo;
        ammo.Append("AMMO ");
        ammo.AppendU32(data.ammo_in_mag);
        ammo.AppendChar('/');
        ammo.AppendU32(data.ammo_reserve);
        const Color ammo_col =
            data.ammo_in_mag == 0U ? crimson : (data.ammo_in_mag <= 3U ? amber : ink);
        DrawClippedText(
            rgba8_out, width, height, r, ammo.View(), r.x + 8U, r.y + 29U, ammo_col, 2U, 15U,
            glyph_fn);
    }

    // [3] Horizontal Reticle Bar (310, 223, 20, 2) & [4] Vertical Reticle Bar (319, 214, 2, 20).
    // Floating crosshair with zero dark background box around the center of the 3D viewport.
    {
        const EnhancedHudSubRect hbar = kEnhancedHudSubRects[3U];
        const EnhancedHudSubRect vbar = kEnhancedHudSubRects[4U];
        const Color gap_col = hc ? Color{0U, 0U, 0U, 255U} : Color{20U, 28U, 36U, 255U};
        const Color center_pip = Color{255U, 255U, 255U, 255U};
        const Color tick_col = data.hit_marker_active
            ? (hc ? Color{255U, 0U, 0U, 255U} : Color{255U, 48U, 56U, 255U})
            : (data.aiming
                  ? (hc ? Color{0U, 255U, 255U, 255U} : Color{255U, 214U, 92U, 255U})
                  : (hc ? Color{255U, 255U, 0U, 255U} : Color{224U, 246U, 255U, 255U}));

        // Horizontal bar: normal leaves a 4px inner gap on each side of center pip;
        // aiming tightens to 2px; hit-marker flashes full bar crimson.
        const std::uint32_t inner_gap = data.hit_marker_active ? 0U : (data.aiming ? 2U : 4U);
        const std::uint32_t tick_len = 9U - inner_gap;

        FillClippedRect(
            rgba8_out, width, height, hbar, hbar.x, hbar.y, hbar.width, hbar.height, gap_col);
        FillClippedRect(
            rgba8_out, width, height, hbar, hbar.x, hbar.y, tick_len, hbar.height, tick_col);
        FillClippedRect(rgba8_out, width, height, hbar, hbar.x + hbar.width - tick_len, hbar.y,
            tick_len, hbar.height, tick_col);
        FillClippedRect(rgba8_out, width, height, hbar, hbar.x + 9U, hbar.y, 2U, hbar.height,
            center_pip);

        FillClippedRect(
            rgba8_out, width, height, vbar, vbar.x, vbar.y, vbar.width, vbar.height, gap_col);
        FillClippedRect(
            rgba8_out, width, height, vbar, vbar.x, vbar.y, vbar.width, tick_len, tick_col);
        FillClippedRect(rgba8_out, width, height, vbar, vbar.x, vbar.y + vbar.height - tick_len,
            vbar.width, tick_len, tick_col);
        FillClippedRect(rgba8_out, width, height, vbar, vbar.x, vbar.y + 9U, vbar.width, 2U,
            center_pip);
    }
}
} // namespace omega::app
