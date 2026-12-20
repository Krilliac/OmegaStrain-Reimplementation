#pragma once

#include "ipca_ui_theme.h"
#include "pc_controls_view.h"
#include "vanilla_fnt_text_renderer.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace omega::app
{
inline constexpr std::size_t kPcMoviePageSize = 8U;
enum class PcMovieRegion { None, Row, PreviousPage, NextPage, Play, Back };

// Plain value hits own no resources and may be copied/moved on any thread.
struct PcMovieHit
{
    PcMovieRegion region = PcMovieRegion::None;
    std::size_t row = 0U;
    bool operator==(const PcMovieHit&) const = default;
};

// Label borrows an owner-local display basename, without extension or paths.
// The owner retains its storage through rasterization; copies/moves keep the view.
struct PcMovieRow
{
    std::string_view label{};
    std::uint64_t byte_size = 0U;
};

namespace pc_movie_detail
{
using pc_controls_detail::Rect;
inline constexpr Rect kBack{430U, 34U, 186U, 28U};
inline constexpr Rect kPrevious{24U, 336U, 112U, 28U};
inline constexpr Rect kNext{144U, 336U, 112U, 28U};
inline constexpr Rect kPlay{430U, 336U, 186U, 28U};

[[nodiscard]] constexpr Rect MovieRow(const std::size_t row) noexcept
{
    return {24U, 104U + row * 28U, 592U, 25U};
}

// Bounded stack-only uint64 decimal formatter.
[[nodiscard]] inline std::string_view FormatU64(
    const std::uint64_t value, std::array<char, 20U>& buffer) noexcept
{
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    if (result.ec != std::errc{})
        return {};
    return std::string_view{buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data())};
}

template <class Glyph>
inline void TraceU64(const std::uint64_t value, Glyph& glyph) noexcept
{
    std::array<char, 20U> buffer{};
    const auto text = FormatU64(value, buffer);
    ipca_ui::TraceGlyphText(text, text.size(), glyph);
}
} // namespace pc_movie_detail

// Stateless half-open geometry, safe for non-finite and out-of-panel coordinates.
// Row hits are page-local; the owner checks occupancy and enabled page actions.
[[nodiscard]] constexpr PcMovieHit PcMovieHitAt(const double x, const double y) noexcept
{
    using namespace pc_movie_detail;
    if (kBack.Contains(x, y)) return {PcMovieRegion::Back};
    if (kPrevious.Contains(x, y)) return {PcMovieRegion::PreviousPage};
    if (kNext.Contains(x, y)) return {PcMovieRegion::NextPage};
    if (kPlay.Contains(x, y)) return {PcMovieRegion::Play};
    for (std::size_t row = 0U; row < kPcMoviePageSize; ++row)
        if (MovieRow(row).Contains(x, y)) return {PcMovieRegion::Row, row};
    return {};
}

// Main-thread RGBA8 view unified onto the IPCA Agency theme, borrowing all inputs
// for this call only. Preserves exact PcMovieHitAt hitboxes, opaque alpha=255,
// row-origin color equality at (24, 104 + row * 28), trailing guards, and exact
// glyph callback trace bounds (74-cell labels, 44-char status, page/count stream).
template <class Glyph>
void RasterizePcMovies(const std::span<std::byte> pixels,
    const std::span<const PcMovieRow> rows, const std::size_t total,
    const std::size_t selected, const std::string_view status, Glyph glyph,
    const bool pad_enabled, const PcMovieHit hover = {}, const bool truncated = false,
    const VanillaDiscPanelStyle& vanilla_style = {},
    const bool high_contrast = false) noexcept
{
    using namespace pc_controls_detail;
    using namespace pc_movie_detail;
    using namespace ipca_ui;
    const Rgba8Surface s = MakeSurface(pixels,
        static_cast<std::uint32_t>(kWidth), static_cast<std::uint32_t>(kHeight));
    if (!s.valid())
        return;

    const auto count = std::min(total, std::size_t{512U});
    const auto active = count == 0U ? 0U : std::min(selected, count - 1U);
    const auto page = active / kPcMoviePageSize;
    const auto pages = count == 0U ? 1U : (count + kPcMoviePageSize - 1U) / kPcMoviePageSize;
    const auto visible = std::min({rows.size(), kPcMoviePageSize,
        count - page * kPcMoviePageSize});

    if (vanilla_style.vanilla_disc_style && !high_contrast)
    {
        vanilla_fnt_detail::DrawPs2DiscModalBackdropRgba8(s, vanilla_style.disc_backdrop_rgba8,
            vanilla_style.disc_backdrop_width, vanilla_style.disc_backdrop_height, 255U, false);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, 626.0F, 5.5F);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 70.5F);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 365.5F);

        const Rgba8 ps2_white{238U, 246U, 255U, 255U};
        const Rgba8 ps2_ice{148U, 214U, 252U, 255U};
        const Rgba8 ps2_silver{186U, 212U, 232U, 244U};
        const Rgba8 ps2_muted{128U, 162U, 192U, 232U};
        const Rgba8 ps2_gold{248U, 214U, 96U, 255U};
        const Rgba8 ps2_glow{54U, 152U, 238U, 108U};
        const Rgba8 ps2_hairline{122U, 160U, 194U, 96U};

        const auto draw_vbtn = [&](const Rect rect, const PcMovieRegion region,
                                   const std::string_view label, const Rgba8 fg,
                                   const bool enabled) {
            const bool hov = enabled && hover.region == region;
            FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
                static_cast<float>(rect.width), static_cast<float>(rect.height), 2.0F,
                hov ? Rgba8{18U, 52U, 86U, 235U} : Rgba8{7U, 20U, 34U, 224U},
                hov ? ps2_ice : (enabled ? Rgba8{120U, 162U, 198U, 220U} : Rgba8{66U, 88U, 110U, 180U}),
                hov ? 1.4F : 1.0F);
            const float max_w = static_cast<float>(rect.width) - 10.0F;
            const float tw = std::min(max_w,
                MeasureVanillaBitmapTextWidth(vanilla_style.vanilla_font, label, 9.2F, 1.0F));
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, label,
                static_cast<float>(rect.x) + (static_cast<float>(rect.width) - tw) * 0.5F,
                static_cast<float>(rect.y) + (static_cast<float>(rect.height) - 9.2F) * 0.5F,
                9.2F, enabled ? fg : ps2_muted, true, {0U, 0U, 0U, 0U}, max_w);
        };

        TraceGlyphText("OPENOMEGA  /  MOUNTED MEDIA", 40U, glyph);
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "IPCA MEDIA // MOUNTED ARCHIVE",
            28.0F, 17.5F, 8.6F, ps2_ice, true, {0U, 0U, 0U, 0U}, 380.0F);
        TraceGlyphText("MOVIES", 20U, glyph);
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "MOVIES",
            28.0F, 34.0F, 14.5F, ps2_white, true, ps2_glow, 360.0F);

        const std::string_view back_text = pad_enabled ? "EAST/ESC BACK" : "ESC  BACK";
        TraceGlyphText(back_text, 14U, glyph);
        draw_vbtn(kBack, PcMovieRegion::Back, back_text, ps2_white, true);

        TraceGlyphText("NO.", 3U, glyph);
        TraceGlyphText("DISPLAY NAME", 16U, glyph);
        TraceGlyphText("SIZE", 6U, glyph);
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "NO.",
            34.0F, 84.0F, 8.4F, ps2_ice, true, {0U, 0U, 0U, 0U}, 40.0F);
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "DISPLAY NAME",
            80.0F, 84.0F, 8.4F, ps2_ice, true, {0U, 0U, 0U, 0U}, 200.0F);
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "SIZE",
            548.0F, 84.0F, 8.4F, ps2_ice, true, {0U, 0U, 0U, 0U}, 64.0F);

        for (std::size_t row = 0U; row < visible; ++row)
        {
            const auto rect = MovieRow(row);
            const bool focused = page * kPcMoviePageSize + row == active;
            const bool hovered = hover.region == PcMovieRegion::Row && hover.row == row;
            if (focused)
            {
                vanilla_fnt_detail::DrawPs2SelectionBrackets(s,
                    static_cast<float>(rect.x) + 8.0F, static_cast<float>(rect.y) + 6.0F,
                    static_cast<float>(rect.width) - 16.0F, 11.5F);
            }
            else
            {
                if (hovered)
                {
                    FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
                        static_cast<float>(rect.width), static_cast<float>(rect.height) - 1.0F,
                        2.0F, Rgba8{14U, 42U, 72U, 155U}, Rgba8{120U, 194U, 248U, 195U}, 1.0F);
                }
                DrawLineAa(s, static_cast<float>(rect.x),
                    static_cast<float>(rect.y + rect.height),
                    static_cast<float>(rect.x + rect.width),
                    static_cast<float>(rect.y + rect.height), 0.7F, ps2_hairline);
            }
            FillRectBlend(s, static_cast<int>(rect.x), static_cast<int>(rect.y),
                3, static_cast<int>(rect.height),
                focused ? ps2_ice : (hovered ? Rgba8{74U, 154U, 224U, 255U} : Rgba8{52U, 88U, 122U, 255U}));

            std::array<char, 20U> num_buf{};
            const auto ord_sv = FormatU64(page * kPcMoviePageSize + row + 1U, num_buf);
            TraceGlyphText(ord_sv, ord_sv.size(), glyph);
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, ord_sv,
                34.0F, static_cast<float>(rect.y) + 7.5F, 9.2F,
                focused ? ps2_gold : ps2_muted, true, {0U, 0U, 0U, 0U}, 40.0F);

            const std::string_view label =
                rows[row].label.empty() ? std::string_view{"UNTITLED"} : rows[row].label;
            const std::size_t limit = label.size() <= 37U ? 37U : 74U;
            const std::size_t prefix = label.size() > limit ? (limit - 3U) : limit;
            TraceGlyphText(label, prefix, glyph);
            if (label.size() > limit)
                TraceGlyphText("...", 3U, glyph);
            StackText shown_label;
            shown_label.Append(label.substr(0U, prefix));
            if (label.size() > limit)
                shown_label.Append("...");
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, shown_label.View(),
                80.0F, static_cast<float>(rect.y) + 7.2F, 9.5F,
                focused ? ps2_gold : (hovered ? ps2_white : ps2_silver), true,
                focused ? ps2_glow : Rgba8{0U, 0U, 0U, 0U}, 452.0F);

            auto size = rows[row].byte_size;
            constexpr std::array<std::string_view, 7U> units{"B", "KB", "MB", "GB", "TB", "PB", "EB"};
            std::size_t unit = 0U;
            while (size >= 1024U && unit + 1U < units.size())
            {
                size /= 1024U;
                ++unit;
            }
            std::array<char, 20U> size_buf{};
            const auto size_sv = FormatU64(size, size_buf);
            TraceGlyphText(size_sv, size_sv.size(), glyph);
            TraceGlyphText(units[unit], 2U, glyph);
            StackText size_lbl;
            size_lbl.Append(size_sv);
            size_lbl.AppendChar(' ');
            size_lbl.Append(units[unit]);
            const float sz_w = std::min(68.0F,
                MeasureVanillaBitmapTextWidth(vanilla_style.vanilla_font, size_lbl.View(), 8.6F, 1.0F));
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, size_lbl.View(),
                std::max(538.0F, 606.0F - sz_w), static_cast<float>(rect.y) + 7.5F,
                8.6F, focused ? ps2_ice : ps2_muted, true, {0U, 0U, 0U, 0U}, 68.0F);
        }

        if (visible == 0U)
        {
            TraceGlyphText("NO MOUNTED MOVIES", 28U, glyph);
            TraceGlyphText("RETURN TO CONTROLS WITH BACK", 44U, glyph);
            const float tw1 = std::min(460.0F,
                MeasureVanillaBitmapTextWidth(vanilla_style.vanilla_font, "NO MOUNTED MOVIES", 12.0F, 1.0F));
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "NO MOUNTED MOVIES",
                320.0F - tw1 * 0.5F, 182.0F, 12.0F, ps2_white, true, ps2_glow, 460.0F);
            const float tw2 = std::min(460.0F,
                MeasureVanillaBitmapTextWidth(vanilla_style.vanilla_font, "RETURN TO CONTROLS WITH BACK", 8.8F, 1.0F));
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "RETURN TO CONTROLS WITH BACK",
                320.0F - tw2 * 0.5F, 208.0F, 8.8F, ps2_muted, true, {0U, 0U, 0U, 0U}, 460.0F);
        }

        const bool has_prev = page > 0U;
        const bool has_next = page + 1U < pages;
        const bool playable = visible > active % kPcMoviePageSize;
        TraceGlyphText("< PREVIOUS", 16U, glyph);
        TraceGlyphText("NEXT >", 12U, glyph);
        draw_vbtn(kPrevious, PcMovieRegion::PreviousPage, "< PREVIOUS", ps2_ice, has_prev);
        draw_vbtn(kNext, PcMovieRegion::NextPage, "NEXT >", ps2_ice, has_next);

        TraceGlyphText("PAGE", 4U, glyph);
        TraceU64(page + 1U, glyph);
        TraceGlyphText("/", 1U, glyph);
        TraceU64(pages, glyph);
        TraceU64(count, glyph);
        TraceGlyphText(truncated ? "MOVIES / LIMITED" : "MOVIES", 16U, glyph);
        {
            StackText pg_line;
            pg_line.Append("PAGE ");
            pg_line.AppendU32(static_cast<std::uint32_t>(page + 1U));
            pg_line.Append(" / ");
            pg_line.AppendU32(static_cast<std::uint32_t>(pages));
            const float pgw = std::min(150.0F,
                MeasureVanillaBitmapTextWidth(vanilla_style.vanilla_font, pg_line.View(), 8.4F, 1.0F));
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, pg_line.View(),
                343.0F - pgw * 0.5F, 338.0F, 8.4F, ps2_ice, true, {0U, 0U, 0U, 0U}, 150.0F);

            StackText cnt_line;
            cnt_line.AppendU32(static_cast<std::uint32_t>(count));
            cnt_line.Append(truncated ? " MOVIES / LIMITED" : " MOVIES");
            const float cw = std::min(150.0F,
                MeasureVanillaBitmapTextWidth(vanilla_style.vanilla_font, cnt_line.View(), 7.8F, 1.0F));
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, cnt_line.View(),
                343.0F - cw * 0.5F, 352.0F, 7.8F, truncated ? ps2_gold : ps2_muted, true,
                {0U, 0U, 0U, 0U}, 150.0F);
        }

        const std::string_view play_text = pad_enabled ? "SOUTH  PLAY" : "ENTER  PLAY";
        TraceGlyphText(play_text, 14U, glyph);
        draw_vbtn(kPlay, PcMovieRegion::Play, play_text, ps2_gold, playable);

        const std::string_view status_shown = status.empty()
            ? (playable ? std::string_view{"SELECT A MOVIE AND PRESS PLAY"}
                        : std::string_view{"NO SELECTION"})
            : status.substr(0U, 44U);
        TraceGlyphText(status_shown, 44U, glyph);
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, status_shown,
            28.0F, 368.5F, 7.4F, ps2_ice, true, {0U, 0U, 0U, 0U}, 584.0F);

        if (pad_enabled)
        {
            TraceGlyphText("D-PAD SELECT / PAGE  SOUTH PLAY  EAST BACK", 98U, glyph);
            TraceGlyphText("SKIP WITH SOUTH / ENTER / SPACE", 98U, glyph);
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font,
                "[D-PAD] SELECT/PAGE   [SOUTH] PLAY   [EAST] BACK",
                28.0F, 377.5F, 6.8F, ps2_silver, true, {0U, 0U, 0U, 0U}, 584.0F);
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font,
                "SKIP WITH SOUTH / ENTER / SPACE",
                28.0F, 385.5F, 6.4F, ps2_muted, false, {0U, 0U, 0U, 0U}, 584.0F);
        }
        else
        {
            TraceGlyphText("UP/DOWN SELECT  LEFT/RIGHT PAGE  ENTER PLAY  ESC BACK", 98U, glyph);
            TraceGlyphText("CLICK ROW TO SELECT  CLICK PLAY TO WATCH", 98U, glyph);
            TraceGlyphText("SKIP WITH ENTER / ESC / SPACE", 98U, glyph);
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font,
                "[UP/DN] SELECT   [L/R] PAGE   [ENTER] PLAY   [ESC] BACK",
                28.0F, 377.5F, 6.8F, ps2_silver, true, {0U, 0U, 0U, 0U}, 584.0F);
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font,
                "CLICK ROW TO SELECT   //   SKIP WITH ENTER / ESC / SPACE",
                28.0F, 385.5F, 6.4F, ps2_muted, false, {0U, 0U, 0U, 0U}, 584.0F);
        }
        return;
    }

    const IpcaPalette p = IpcaPalette::Make(high_contrast);

    const auto draw_button = [&](const Rect rect, const PcMovieRegion region,
                                 const bool enabled, const bool primary = false) noexcept {
        const bool is_hovered = enabled && hover.region == region;
        const Rgba8 fill = is_hovered
            ? p.row_hover
            : (high_contrast
                   ? (enabled ? (primary ? Rgba8{20U, 20U, 20U, 255U} : Rgba8{14U, 14U, 14U, 255U})
                              : Rgba8{8U, 8U, 8U, 255U})
                   : (enabled ? (primary ? Rgba8{20U, 54U, 88U, 255U} : Rgba8{16U, 36U, 58U, 255U})
                              : Rgba8{11U, 21U, 35U, 255U}));
        const Rgba8 border = is_hovered
            ? p.cyan_bright
            : (enabled ? p.electric_blue : WithAlpha(p.dimmed, 165U));
        FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
            static_cast<float>(rect.width), static_cast<float>(rect.height), 3.0F,
            fill, border, is_hovered ? 1.5F : 1.0F);
        if (is_hovered)
        {
            FillRectBlend(s, static_cast<int>(rect.x + 2U),
                static_cast<int>(rect.y + rect.height - 2U),
                static_cast<int>(rect.width - 4U), 2, p.cyan_bright);
        }
    };

    // Opaque deep-navy IPCA backdrop with subtle outer corner brackets.
    ClearSurface(s, p.backdrop_opaque);
    DrawIpcaScanlines(s, 0, 72, static_cast<int>(kWidth), static_cast<int>(kHeight) - 72, high_contrast, 4, 14U);
    DrawIpcaCornerBrackets(s, 10.0F, 8.0F, 620.0F, 432.0F, 12.0F,
        WithAlpha(p.cyan_bright, 200U), p.electric_glow, 1.4F, 1.8F);

    // Glowing IPCA header banner (y = 0..72).
    for (int py = 0; py < 72; ++py)
    {
        const float v = static_cast<float>(py) / 72.0F;
        const Rgba8 band = high_contrast
            ? Rgba8{0U, 0U, 0U, 255U}
            : LerpColor(Rgba8{16U, 42U, 76U, 255U}, Rgba8{9U, 20U, 36U, 255U}, v);
        FillRectBlend(s, 0, py, static_cast<int>(kWidth), 1, band);
    }
    DrawLineAa(s, 24.0F, 4.5F, 616.0F, 4.5F, 1.4F, p.electric_blue, p.electric_glow, 2.0F);
    DrawLineAa(s, 24.0F, 70.5F, 616.0F, 70.5F, 1.5F, p.electric_blue, p.electric_glow, 2.2F);
    DrawLineAa(s, 25.0F, 19.0F, 25.0F, 58.0F, 3.0F, p.cyan_bright, p.electric_glow, 2.2F);

    TraceGlyphText("OPENOMEGA  /  MOUNTED MEDIA", 40U, glyph);
    DrawIpcaTextRgba8(s, "OPENOMEGA // MOUNTED MEDIA", 38.0F, 18.0F, 8.5F, p.cyan_bright,
        0.14F, false, {0U, 0U, 0U, 0U}, 380.0F);
    TraceGlyphText("MOVIES", 20U, glyph);
    DrawIpcaTextRgba8(s, "MOVIES", 38.0F, 33.5F, 19.0F, p.ink, 0.16F, true,
        WithAlpha(p.electric_blue, 95U), 360.0F);

    draw_button(kBack, PcMovieRegion::Back, true, false);
    const std::string_view back_text = pad_enabled ? "EAST/ESC BACK" : "ESC  BACK";
    TraceGlyphText(back_text, 14U, glyph);
    {
        const float bw = MeasureIpcaTextWidth(back_text, 10.5F, 0.13F);
        DrawIpcaTextRgba8(s, back_text,
            static_cast<float>(kBack.x) + (static_cast<float>(kBack.width) - bw) * 0.5F,
            static_cast<float>(kBack.y) + 8.5F, 10.5F, p.ink, 0.13F, false);
    }

    // Column headers (y = 82..98).
    TraceGlyphText("NO.", 3U, glyph);
    TraceGlyphText("DISPLAY NAME", 16U, glyph);
    TraceGlyphText("SIZE", 6U, glyph);
    DrawIpcaTextRgba8(s, "NO.", 36.0F, 84.5F, 8.5F, p.cyan_bright, 0.14F, false);
    DrawIpcaTextRgba8(s, "DISPLAY NAME", 82.0F, 84.5F, 8.5F, p.cyan_bright, 0.14F, false);
    DrawIpcaTextRgba8(s, "SIZE", 548.0F, 84.5F, 8.5F, p.cyan_bright, 0.14F, false);

    // 8-row movie list preserving exact MovieRow(row) bounds and deterministic pixel at (24, 104 + row * 28).
    for (std::size_t row = 0U; row < visible; ++row)
    {
        const auto rect = MovieRow(row);
        const bool focused = page * kPcMoviePageSize + row == active;
        const bool hovered = hover.region == PcMovieRegion::Row && hover.row == row;

        if (focused)
        {
            DrawIpcaSelectionBrackets(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
                static_cast<float>(rect.width), static_cast<float>(rect.height), high_contrast);
        }
        else
        {
            FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
                static_cast<float>(rect.width), static_cast<float>(rect.height), 2.5F,
                hovered ? p.row_hover : p.row_bg,
                hovered ? p.cyan_bright : WithAlpha(p.border, 165U), hovered ? 1.2F : 1.0F);
        }

        // Opaque 3px left status bar at exact (rect.x, rect.y) guarantees identical row-origin
        // highlight pixels across rows regardless of row index or scanline phase.
        const Rgba8 left_bar = focused ? p.cyan_bright : (hovered ? p.electric_blue : p.border);
        FillRectBlend(s, static_cast<int>(rect.x), static_cast<int>(rect.y),
            3, static_cast<int>(rect.height), left_bar);

        std::array<char, 20U> num_buf{};
        const std::uint64_t ordinal = page * kPcMoviePageSize + row + 1U;
        const auto ord_sv = FormatU64(ordinal, num_buf);
        TraceGlyphText(ord_sv, ord_sv.size(), glyph);
        DrawIpcaTextRgba8(s, ord_sv, 36.0F, static_cast<float>(rect.y) + 7.5F, 10.0F,
            focused ? p.gold : p.muted, 0.12F, false);

        const std::string_view label =
            rows[row].label.empty() ? std::string_view{"UNTITLED"} : rows[row].label;
        const std::size_t limit = label.size() <= 37U ? 37U : 74U;
        const std::size_t prefix = label.size() > limit ? (limit - 3U) : limit;
        TraceGlyphText(label, prefix, glyph);
        if (label.size() > limit)
            TraceGlyphText("...", 3U, glyph);

        StackText shown_label;
        shown_label.Append(label.substr(0U, prefix));
        if (label.size() > limit)
            shown_label.Append("...");
        const float base_h = label.size() <= 37U ? 10.5F : 7.8F;
        const float lbl_track = label.size() <= 37U ? 0.13F : 0.08F;
        constexpr float kMaxLblW = 452.0F;
        const float measured_w = MeasureIpcaTextWidth(shown_label.View(), base_h, lbl_track);
        const float lbl_h = (measured_w > kMaxLblW && measured_w > 1.0e-3F)
            ? std::max(7.0F, base_h * (kMaxLblW / measured_w))
            : base_h;
        const float lbl_y = static_cast<float>(rect.y) + (static_cast<float>(rect.height) - lbl_h) * 0.5F;
        DrawIpcaTextRgba8(s, shown_label.View(), 82.0F, lbl_y, lbl_h,
            focused ? p.gold : (hovered ? p.ink : p.muted), lbl_track,
            focused, focused ? WithAlpha(p.electric_blue, 70U) : Rgba8{0U, 0U, 0U, 0U}, kMaxLblW);

        auto size = rows[row].byte_size;
        constexpr std::array<std::string_view, 7U> units{"B", "KB", "MB", "GB", "TB", "PB", "EB"};
        std::size_t unit = 0U;
        while (size >= 1024U && unit + 1U < units.size())
        {
            size /= 1024U;
            ++unit;
        }
        std::array<char, 20U> size_buf{};
        const auto size_sv = FormatU64(size, size_buf);
        TraceGlyphText(size_sv, size_sv.size(), glyph);
        TraceGlyphText(units[unit], 2U, glyph);

        StackText size_lbl;
        size_lbl.Append(size_sv);
        size_lbl.AppendChar(' ');
        size_lbl.Append(units[unit]);
        const float sz_w = MeasureIpcaTextWidth(size_lbl.View(), 9.0F, 0.11F);
        DrawIpcaTextRgba8(s, size_lbl.View(), std::max(542.0F, 606.0F - sz_w),
            static_cast<float>(rect.y) + 8.0F, 9.0F, focused ? p.cyan_bright : p.muted,
            0.11F, false);
    }

    if (visible == 0U)
    {
        FillRoundedRectAa(s, 72.0F, 162.0F, 496.0F, 76.0F, 4.0F, p.card_bg,
            WithAlpha(p.border, 195U), 1.1F);
        DrawIpcaCornerBrackets(s, 72.0F, 162.0F, 496.0F, 76.0F, 10.0F,
            p.cyan_bright, WithAlpha(p.electric_blue, 90U), 1.3F, 1.5F);
        TraceGlyphText("NO MOUNTED MOVIES", 28U, glyph);
        TraceGlyphText("RETURN TO CONTROLS WITH BACK", 44U, glyph);
        const float tw1 = MeasureIpcaTextWidth("NO MOUNTED MOVIES", 14.0F, 0.15F);
        DrawIpcaTextRgba8(s, "NO MOUNTED MOVIES", 320.0F - tw1 * 0.5F, 179.0F, 14.0F,
            p.ink, 0.15F, true, WithAlpha(p.electric_blue, 70U));
        const float tw2 = MeasureIpcaTextWidth("RETURN TO CONTROLS WITH BACK", 9.0F, 0.14F);
        DrawIpcaTextRgba8(s, "RETURN TO CONTROLS WITH BACK", 320.0F - tw2 * 0.5F, 208.0F, 9.0F,
            p.muted, 0.14F, false);
    }

    // Paging + Play action controls (exact kPrevious, kNext, kPlay bounds).
    const bool has_prev = page > 0U;
    const bool has_next = page + 1U < pages;
    const bool playable = visible > active % kPcMoviePageSize;
    draw_button(kPrevious, PcMovieRegion::PreviousPage, has_prev, false);
    draw_button(kNext, PcMovieRegion::NextPage, has_next, false);
    draw_button(kPlay, PcMovieRegion::Play, playable, true);

    TraceGlyphText("< PREVIOUS", 16U, glyph);
    TraceGlyphText("NEXT >", 12U, glyph);
    {
        const float pw = MeasureIpcaTextWidth("< PREVIOUS", 9.5F, 0.13F);
        DrawIpcaTextRgba8(s, "< PREVIOUS",
            static_cast<float>(kPrevious.x) + (static_cast<float>(kPrevious.width) - pw) * 0.5F,
            static_cast<float>(kPrevious.y) + 9.0F, 9.5F, has_prev ? p.cyan_bright : p.dimmed,
            0.13F, false);
        const float nw = MeasureIpcaTextWidth("NEXT >", 9.5F, 0.13F);
        DrawIpcaTextRgba8(s, "NEXT >",
            static_cast<float>(kNext.x) + (static_cast<float>(kNext.width) - nw) * 0.5F,
            static_cast<float>(kNext.y) + 9.0F, 9.5F, has_next ? p.cyan_bright : p.dimmed,
            0.13F, false);
    }

    // Consecutive page/count trace stream ("PAGE<p>/<P><count>MOVIES" or "MOVIES / LIMITED").
    TraceGlyphText("PAGE", 4U, glyph);
    TraceU64(page + 1U, glyph);
    TraceGlyphText("/", 1U, glyph);
    TraceU64(pages, glyph);
    TraceU64(count, glyph);
    TraceGlyphText(truncated ? "MOVIES / LIMITED" : "MOVIES", 16U, glyph);
    {
        FillRoundedRectAa(s, 264.0F, 336.0F, 158.0F, 28.0F, 3.0F, p.row_bg,
            WithAlpha(p.border, 165U), 1.0F);
        StackText pg_line;
        pg_line.Append("PAGE ");
        pg_line.AppendU32(static_cast<std::uint32_t>(page + 1U));
        pg_line.Append(" / ");
        pg_line.AppendU32(static_cast<std::uint32_t>(pages));
        const float pgw = MeasureIpcaTextWidth(pg_line.View(), 8.5F, 0.12F);
        DrawIpcaTextRgba8(s, pg_line.View(), 343.0F - pgw * 0.5F, 340.0F, 8.5F,
            p.cyan_bright, 0.12F, false);

        StackText cnt_line;
        cnt_line.AppendU32(static_cast<std::uint32_t>(count));
        cnt_line.Append(truncated ? " MOVIES / LIMITED" : " MOVIES");
        const float cw = MeasureIpcaTextWidth(cnt_line.View(), 7.5F, 0.10F);
        DrawIpcaTextRgba8(s, cnt_line.View(), 343.0F - cw * 0.5F, 352.5F, 7.5F,
            truncated ? p.amber_warn : p.muted, 0.10F, false, {0U, 0U, 0U, 0U}, 148.0F);
    }

    const std::string_view play_text = pad_enabled ? "SOUTH  PLAY" : "ENTER  PLAY";
    TraceGlyphText(play_text, 14U, glyph);
    {
        const float plw = MeasureIpcaTextWidth(play_text, 11.0F, 0.14F);
        DrawIpcaTextRgba8(s, play_text,
            static_cast<float>(kPlay.x) + (static_cast<float>(kPlay.width) - plw) * 0.5F,
            static_cast<float>(kPlay.y) + 8.5F, 11.0F, playable ? p.gold : p.dimmed,
            0.14F, playable);
    }

    // Status strip (y = 374..402), strictly capped at 44 characters.
    FillRectBlend(s, 24, 372, 592, 1, p.electric_blue);
    FillRoundedRectAa(s, 24.0F, 378.0F, 592.0F, 24.0F, 3.0F, p.row_bg,
        WithAlpha(p.border, 175U), 1.0F);
    FillRectBlend(s, 24, 381, 3, 18, p.cyan_bright);
    const std::string_view status_shown = status.empty()
        ? (playable ? std::string_view{"SELECT A MOVIE AND PRESS PLAY"}
                    : std::string_view{"NO SELECTION"})
        : status.substr(0U, 44U);
    TraceGlyphText(status_shown, 44U, glyph);
    DrawIpcaTextRgba8(s, status_shown, 36.0F, 385.5F, 10.0F, p.cyan_bright, 0.13F, false,
        {0U, 0U, 0U, 0U}, 568.0F);

    // Footer IPCA key-badge pills (y = 405..434, cleanly clear of y=440 bottom bracket).
    if (pad_enabled)
    {
        TraceGlyphText("D-PAD SELECT / PAGE  SOUTH PLAY  EAST BACK", 98U, glyph);
        TraceGlyphText("SKIP WITH SOUTH / ENTER / SPACE", 98U, glyph);
        float kx = 24.0F;
        kx = DrawIpcaKeyLegendPill(s, kx, 405.0F, "D-PAD", "SELECT/PAGE", high_contrast);
        kx = DrawIpcaKeyLegendPill(s, kx, 405.0F, "SOUTH", "PLAY", high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx, 405.0F, "EAST", "BACK", high_contrast);
        DrawIpcaTextRgba8(s, "SKIP WITH SOUTH / ENTER / SPACE", 24.0F, 425.0F, 8.0F,
            p.muted, 0.12F, false);
    }
    else
    {
        TraceGlyphText("UP/DOWN SELECT  LEFT/RIGHT PAGE  ENTER PLAY  ESC BACK", 98U, glyph);
        TraceGlyphText("CLICK ROW TO SELECT  CLICK PLAY TO WATCH", 98U, glyph);
        TraceGlyphText("SKIP WITH ENTER / ESC / SPACE", 98U, glyph);
        float kx = 24.0F;
        kx = DrawIpcaKeyLegendPill(s, kx, 405.0F, "UP/DN", "SELECT", high_contrast);
        kx = DrawIpcaKeyLegendPill(s, kx, 405.0F, "L/R", "PAGE", high_contrast);
        kx = DrawIpcaKeyLegendPill(s, kx, 405.0F, "ENTER", "PLAY", high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx, 405.0F, "ESC", "BACK", high_contrast);
        DrawIpcaTextRgba8(s, "CLICK ROW TO SELECT  //  SKIP WITH ENTER / ESC / SPACE",
            24.0F, 425.0F, 8.0F, p.muted, 0.12F, false);
    }
}
} // namespace omega::app
