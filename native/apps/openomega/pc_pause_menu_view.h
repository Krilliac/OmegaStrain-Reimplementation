#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace omega::app
{
inline constexpr std::uint32_t kPcPauseMenuWidth = 640U;
inline constexpr std::uint32_t kPcPauseMenuHeight = 448U;

enum class PcPauseMenuMode : std::uint8_t
{
    Main = 0U,
    MissionSelect = 1U,
};

enum class PcPauseMenuOption : std::uint8_t
{
    Resume = 0U,
    MissionSelect,
    SaveLoad,
    ControlsGraphics,
    Movies,
    Multiplayer,
    ReturnToTitle,
    Quit,
    Count,
};

struct PcPauseMissionEntry
{
    std::string code;
    bool completed = false;
    std::uint32_t best_time_ms = 0U;
};

struct PcPauseMenuViewData
{
    PcPauseMenuMode mode = PcPauseMenuMode::Main;
    std::size_t selected_main_index = 0U;
    std::size_t selected_mission_index = 0U;
    std::string active_level_code;
    std::string graphics_preset_label;
    bool movies_available = false;
    bool high_contrast = false;
    std::span<const PcPauseMissionEntry> missions{};
};

namespace pc_pause_menu_detail
{
using Color = std::array<std::uint8_t, 4U>;

inline constexpr std::size_t kVisibleMissionRows = 10U;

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

    void AppendTwoDigits(const std::uint32_t value) noexcept
    {
        const std::uint32_t clamped = std::min(value, 99U);
        AppendChar(static_cast<char>('0' + (clamped / 10U)));
        AppendChar(static_cast<char>('0' + (clamped % 10U)));
    }

    [[nodiscard]] std::string_view View() const noexcept
    {
        return std::string_view(buf.data(), len);
    }
};

inline void FillRect(const std::span<std::uint8_t> pixels, const std::uint32_t canvas_w,
    const std::uint32_t canvas_h, const std::uint32_t x, const std::uint32_t y,
    const std::uint32_t width, const std::uint32_t height, const Color color) noexcept
{
    if (x >= canvas_w || y >= canvas_h || width == 0U || height == 0U)
        return;
    const std::uint32_t end_x = x + std::min(width, canvas_w - x);
    const std::uint32_t end_y = y + std::min(height, canvas_h - y);
    for (std::uint32_t py = y; py < end_y; ++py)
    {
        const std::size_t row_base = static_cast<std::size_t>(py) * canvas_w;
        for (std::uint32_t px = x; px < end_x; ++px)
        {
            const std::size_t offset = (row_base + px) * 4U;
            pixels[offset + 0U] = color[0U];
            pixels[offset + 1U] = color[1U];
            pixels[offset + 2U] = color[2U];
            pixels[offset + 3U] = color[3U];
        }
    }
}

inline void StrokeRect(const std::span<std::uint8_t> pixels, const std::uint32_t canvas_w,
    const std::uint32_t canvas_h, const std::uint32_t x, const std::uint32_t y,
    const std::uint32_t width, const std::uint32_t height, const std::uint32_t thickness,
    const Color color) noexcept
{
    if (width == 0U || height == 0U || thickness == 0U)
        return;
    const std::uint32_t t = std::min(thickness, std::min(width, height));
    FillRect(pixels, canvas_w, canvas_h, x, y, width, t, color);
    FillRect(pixels, canvas_w, canvas_h, x, y + height - t, width, t, color);
    FillRect(pixels, canvas_w, canvas_h, x, y, t, height, color);
    FillRect(pixels, canvas_w, canvas_h, x + width - t, y, t, height, color);
}

template <typename GlyphFn>
inline void DrawText(const std::span<std::uint8_t> pixels, const std::uint32_t canvas_w,
    const std::uint32_t canvas_h, const std::string_view text, const std::uint32_t x,
    const std::uint32_t y, const Color color, const std::uint32_t scale,
    const std::size_t max_chars, GlyphFn&& glyph) noexcept
{
    if (scale == 0U || x >= canvas_w || y >= canvas_h)
        return;
    std::uint32_t cursor = x;
    for (char ch : text.substr(0U, max_chars))
    {
        if (cursor >= canvas_w || 5U * scale > canvas_w - cursor)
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
                    FillRect(pixels, canvas_w, canvas_h, cursor + gx * scale, y + gy * scale,
                        scale, scale, color);
                }
            }
        }
        if (6U * scale > canvas_w - cursor)
            break;
        cursor += 6U * scale;
    }
}

[[nodiscard]] constexpr std::string_view MainOptionLabel(const PcPauseMenuOption option) noexcept
{
    switch (option)
    {
    case PcPauseMenuOption::Resume:
        return "RESUME MISSION";
    case PcPauseMenuOption::MissionSelect:
        return "MISSION SELECT";
    case PcPauseMenuOption::SaveLoad:
        return "SAVE / LOAD & AGENT (F8)";
    case PcPauseMenuOption::ControlsGraphics:
        return "CONTROLS & GRAPHICS (F2)";
    case PcPauseMenuOption::Movies:
        return "ISO MOVIES";
    case PcPauseMenuOption::Multiplayer:
        return "MULTIPLAYER LAN (SHIFT+F2)";
    case PcPauseMenuOption::ReturnToTitle:
        return "RETURN TO TITLE";
    case PcPauseMenuOption::Quit:
        return "QUIT GAME";
    case PcPauseMenuOption::Count:
    default:
        return "";
    }
}
} // namespace pc_pause_menu_detail

// [game/main/render thread; pure, allocation-free] Rasterizes the 640x448 PC pause
// menu (Main mode + scrollable 18-level Mission Select mode) into a caller-provided
// flat RGBA8 buffer. Undersized buffers or zero dimensions are left untouched;
// trailing bytes beyond width * height * 4 are never modified.
template <typename GlyphFn>
inline void RasterizePcPauseMenuRgba8(std::span<std::uint8_t> rgba8_out,
    const std::uint32_t width, const std::uint32_t height,
    const PcPauseMenuViewData& data, GlyphFn&& glyph_fn) noexcept
{
    if (width == 0U || height == 0U)
        return;
    const std::uint64_t required_bytes =
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ULL;
    if (rgba8_out.size() < required_bytes)
        return;

    using namespace pc_pause_menu_detail;
    const bool hc = data.high_contrast;
    const Color bg = hc ? Color{0U, 0U, 0U, 255U} : Color{9U, 15U, 24U, 255U};
    const Color header_bg = hc ? Color{0U, 0U, 0U, 255U} : Color{14U, 25U, 39U, 255U};
    const Color frame = hc ? Color{255U, 255U, 0U, 255U} : Color{68U, 128U, 162U, 255U};
    const Color row_bg = hc ? Color{14U, 14U, 14U, 255U} : Color{16U, 26U, 39U, 255U};
    const Color row_sel_bg = hc ? Color{255U, 255U, 0U, 255U} : Color{30U, 64U, 94U, 255U};
    const Color row_sel_bar = hc ? Color{255U, 255U, 255U, 255U} : Color{126U, 219U, 235U, 255U};
    const Color row_sel_ink = hc ? Color{0U, 0U, 0U, 255U} : Color{255U, 255U, 255U, 255U};
    const Color ink = hc ? Color{255U, 255U, 255U, 255U} : Color{229U, 240U, 246U, 255U};
    const Color muted = hc ? Color{220U, 220U, 220U, 255U} : Color{136U, 162U, 182U, 255U};
    const Color dimmed = hc ? Color{150U, 150U, 150U, 255U} : Color{82U, 102U, 118U, 255U};
    const Color accent = hc ? Color{255U, 255U, 0U, 255U} : Color{126U, 219U, 235U, 255U};
    const Color done_col = hc ? Color{0U, 255U, 128U, 255U} : Color{108U, 214U, 150U, 255U};
    const Color active_col = hc ? Color{255U, 255U, 0U, 255U} : Color{255U, 204U, 123U, 255U};

    const std::uint32_t panel_w = width > 24U ? width - 24U : width;
    const std::uint32_t panel_h = height > 24U ? height - 24U : height;
    const std::uint32_t content_w = width > 48U ? width - 48U : width;

    FillRect(rgba8_out, width, height, 0U, 0U, width, height, bg);
    if (width > 24U && height > 24U)
        StrokeRect(rgba8_out, width, height, 12U, 12U, panel_w, panel_h, 2U, frame);

    // Header band.
    if (width > 28U && height > 66U)
    {
        FillRect(rgba8_out, width, height, 14U, 14U, width - 28U, 50U, header_bg);
        FillRect(rgba8_out, width, height, 14U, 64U, width - 28U, 1U, frame);
        FillRect(rgba8_out, width, height, 24U, 22U, 3U, 34U, accent);
    }

    if (data.mode == PcPauseMenuMode::Main)
    {
        StackLine header;
        header.Append("PAUSED - ");
        header.Append(data.active_level_code.empty()
                          ? std::string_view{"MISSION"}
                          : std::string_view{data.active_level_code});
        if (!data.graphics_preset_label.empty())
        {
            header.Append(" [");
            header.Append(data.graphics_preset_label);
            header.Append("]");
        }
        DrawText(rgba8_out, width, height, header.View(), 36U, 24U, accent, 2U, 46U, glyph_fn);
        DrawText(rgba8_out, width, height, "OPENOMEGA // TACTICAL PAUSE", 36U, 46U, muted, 1U,
            64U, glyph_fn);

        constexpr std::size_t kOptionCount = static_cast<std::size_t>(PcPauseMenuOption::Count);
        const std::size_t selected =
            data.selected_main_index < kOptionCount ? data.selected_main_index : (kOptionCount - 1U);

        for (std::size_t i = 0U; i < kOptionCount; ++i)
        {
            const std::uint32_t row_y = 74U + static_cast<std::uint32_t>(i) * 39U;
            const auto opt = static_cast<PcPauseMenuOption>(i);
            const bool is_selected = (i == selected);
            const bool is_disabled =
                (opt == PcPauseMenuOption::Movies && !data.movies_available);

            FillRect(rgba8_out, width, height, 24U, row_y, content_w, 34U,
                is_selected ? row_sel_bg : row_bg);
            FillRect(rgba8_out, width, height, 24U, row_y, is_selected ? 5U : 3U, 34U,
                is_selected ? row_sel_bar : (is_disabled ? dimmed : frame));
            StrokeRect(rgba8_out, width, height, 24U, row_y, content_w, 34U,
                is_selected ? 2U : 1U, is_selected ? accent : frame);

            StackLine line;
            line.Append(is_selected ? "> " : "  ");
            line.Append(MainOptionLabel(opt));
            if (is_disabled)
                line.Append(" [N/A]");

            const Color text_color =
                is_selected ? row_sel_ink : (is_disabled ? dimmed : ink);
            DrawText(rgba8_out, width, height, line.View(), 36U, row_y + 10U, text_color, 2U,
                46U, glyph_fn);
        }

        // Footer bar.
        if (height >= 428U)
        {
            FillRect(rgba8_out, width, height, 24U, 400U, content_w, 26U, row_bg);
            StrokeRect(rgba8_out, width, height, 24U, 400U, content_w, 26U, 1U, frame);
            DrawText(rgba8_out, width, height,
                "UP/DOWN SELECT  ENTER CONFIRM  P/ESC RESUME", 34U, 409U, accent, 1U, 92U,
                glyph_fn);
        }
        return;
    }

    // MissionSelect mode.
    StackLine ms_header;
    ms_header.Append("MISSION SELECT (");
    ms_header.AppendU32(static_cast<std::uint32_t>(data.missions.size()));
    ms_header.Append(")");
    DrawText(rgba8_out, width, height, ms_header.View(), 36U, 24U, accent, 2U, 44U, glyph_fn);

    StackLine ms_sub;
    ms_sub.Append("ACTIVE: ");
    ms_sub.Append(data.active_level_code.empty()
                      ? std::string_view{"NONE"}
                      : std::string_view{data.active_level_code});
    if (!data.graphics_preset_label.empty())
    {
        ms_sub.Append("  |  ");
        ms_sub.Append(data.graphics_preset_label);
    }
    DrawText(rgba8_out, width, height, ms_sub.View(), 36U, 46U, muted, 1U, 78U, glyph_fn);

    if (data.missions.empty())
    {
        FillRect(rgba8_out, width, height, 24U, 180U, content_w, 48U, row_bg);
        StrokeRect(rgba8_out, width, height, 24U, 180U, content_w, 48U, 1U, frame);
        DrawText(rgba8_out, width, height, "NO MISSIONS AVAILABLE", 48U, 198U, muted, 2U, 36U,
            glyph_fn);
    }
    else
    {
        const std::size_t total = data.missions.size();
        const std::size_t selected = std::min(data.selected_mission_index, total - 1U);
        const bool needs_scroll = total > kVisibleMissionRows;
        std::size_t window_start = 0U;
        if (needs_scroll)
        {
            const std::size_t half = kVisibleMissionRows / 2U;
            const std::size_t max_start = total - kVisibleMissionRows;
            window_start = selected > half ? std::min(selected - half, max_start) : 0U;
        }
        const std::size_t visible = std::min(kVisibleMissionRows, total - window_start);
        const std::uint32_t row_w =
            needs_scroll && content_w > 16U ? (content_w - 14U) : content_w;

        for (std::size_t row = 0U; row < visible; ++row)
        {
            const std::size_t idx = window_start + row;
            const PcPauseMissionEntry& entry = data.missions[idx];
            const bool is_selected = (idx == selected);
            const bool is_active =
                !data.active_level_code.empty() && entry.code == data.active_level_code;
            const std::uint32_t row_y = 74U + static_cast<std::uint32_t>(row) * 31U;

            FillRect(rgba8_out, width, height, 24U, row_y, row_w, 28U,
                is_selected ? row_sel_bg : row_bg);
            const Color left_bar =
                is_selected ? row_sel_bar : (is_active ? active_col : (entry.completed ? done_col : frame));
            FillRect(rgba8_out, width, height, 24U, row_y, is_selected ? 5U : 3U, 28U, left_bar);
            StrokeRect(rgba8_out, width, height, 24U, row_y, row_w, 28U,
                is_selected ? 2U : 1U, is_selected ? accent : frame);

            StackLine line;
            line.Append(is_selected ? "> " : "  ");
            line.AppendTwoDigits(static_cast<std::uint32_t>(idx + 1U));
            line.Append(". ");
            line.Append(entry.code.empty() ? std::string_view{"LEVEL"}
                                           : std::string_view{entry.code});
            if (is_active)
            {
                line.Append(" [ACTIVE]");
            }
            if (entry.completed)
            {
                if (entry.best_time_ms > 0U)
                {
                    const std::uint32_t total_sec = entry.best_time_ms / 1000U;
                    line.Append(" [DONE ");
                    line.AppendTwoDigits(total_sec / 60U);
                    line.AppendChar(':');
                    line.AppendTwoDigits(total_sec % 60U);
                    line.AppendChar(']');
                }
                else
                {
                    line.Append(" [DONE]");
                }
            }
            else if (!is_active)
            {
                line.Append(" [OPEN]");
            }

            const Color text_color =
                is_selected ? row_sel_ink : (is_active ? active_col : (entry.completed ? done_col : ink));
            DrawText(rgba8_out, width, height, line.View(), 34U, row_y + 7U, text_color, 2U, 45U,
                glyph_fn);
        }

        // Scrollbar track and proportional thumb when mission list exceeds viewport.
        if (needs_scroll && width > 40U)
        {
            const std::uint32_t track_x = 24U + row_w + 6U;
            constexpr std::uint32_t kTrackY = 74U;
            constexpr std::uint32_t kTrackH = 307U;
            FillRect(rgba8_out, width, height, track_x, kTrackY, 6U, kTrackH, row_bg);
            StrokeRect(rgba8_out, width, height, track_x, kTrackY, 6U, kTrackH, 1U, frame);
            const std::uint32_t thumb_h = std::max<std::uint32_t>(
                24U, static_cast<std::uint32_t>(
                         (static_cast<std::uint64_t>(kTrackH) * kVisibleMissionRows) / total));
            const std::size_t max_start = total - kVisibleMissionRows;
            const std::uint32_t thumb_travel = kTrackH > thumb_h ? (kTrackH - thumb_h) : 0U;
            const std::uint32_t thumb_y = kTrackY +
                static_cast<std::uint32_t>(
                    (static_cast<std::uint64_t>(thumb_travel) * window_start) / max_start);
            FillRect(rgba8_out, width, height, track_x + 1U, thumb_y, 4U, thumb_h, accent);
        }
    }

    if (height >= 428U)
    {
        FillRect(rgba8_out, width, height, 24U, 400U, content_w, 26U, row_bg);
        StrokeRect(rgba8_out, width, height, 24U, 400U, content_w, 26U, 1U, frame);
        DrawText(rgba8_out, width, height,
            "UP/DOWN SELECT  ENTER DEPLOY  ESC BACK", 34U, 409U, accent, 1U, 92U, glyph_fn);
    }
}
} // namespace omega::app
