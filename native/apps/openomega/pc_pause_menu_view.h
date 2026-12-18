#pragma once

#include "ipca_ui_theme.h"

#include <algorithm>
#include <array>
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
inline constexpr std::size_t kVisibleMissionRows = 10U;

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

// Clean-room geographic sector labels keyed by standard level codes.
[[nodiscard]] constexpr std::string_view MissionLocationLabel(
    const std::string_view code) noexcept
{
    if (code == "TORONTO1") return "TORONTO SECTOR 1";
    if (code == "TORONTO2") return "TORONTO SECTOR 2";
    if (code == "MINSK") return "MINSK SAFEHOUSE";
    if (code == "BELARUS1") return "BELARUS BORDER";
    if (code == "BELARUS2") return "BELARUS RAILYARD";
    if (code == "BELARUS3") return "BELARUS BUNKER";
    if (code == "ITALY") return "ITALIAN COMPOUND";
    if (code == "TOKYO") return "TOKYO TOWER";
    if (code == "YEMEN1") return "YEMEN OUTPOST";
    if (code == "YEMEN2") return "YEMEN CITADEL";
    if (code == "CHECHNYA1") return "CAUCASUS RIDGE";
    if (code == "CHECHNYA2") return "CAUCASUS DEPOT";
    if (code == "MYANMAR1") return "JUNGLE APPROACH";
    if (code == "MYANMAR2") return "RIVER FACILITY";
    if (code == "MYANMAR3") return "INNER SANCTUM";
    if (code == "UKRAINE1") return "BLACK SEA DOCKS";
    if (code == "UKRAINE2") return "HARBOR REFINERY";
    if (code == "CARTHAGE") return "COASTAL RUINS";
    return "";
}
} // namespace pc_pause_menu_detail

// [game/main/render thread; pure, allocation-free] Rasterizes the 640x448 IPCA Agency
// pause menu (Main + scrollable 18-level Mission Select) with translucent deep-navy
// glass so the live 3D scene shows through when composited with alpha_blend=true.
template <typename GlyphFn>
inline void RasterizePcPauseMenuRgba8(std::span<std::uint8_t> rgba8_out,
    const std::uint32_t width, const std::uint32_t height,
    const PcPauseMenuViewData& data, GlyphFn&& glyph_fn) noexcept
{
    (void)glyph_fn;
    using namespace ipca_ui;
    const Rgba8Surface s = MakeSurface(rgba8_out, width, height);
    if (!s.valid())
        return;

    const IpcaPalette p = IpcaPalette::Make(data.high_contrast);
    ClearSurface(s, p.backdrop_glass);

    const float fw = static_cast<float>(width);
    const float fh = static_cast<float>(height);
    const float content_w = fw > 48.0F ? (fw - 48.0F) : fw;

    if (fw > 24.0F && fh > 24.0F)
    {
        FillRoundedRectAa(s, 12.0F, 12.0F, fw - 24.0F, fh - 24.0F, 5.0F,
            p.panel_glass, p.electric_blue, 1.5F);
    }

    if (data.mode == PcPauseMenuMode::Main)
    {
        StackText title;
        title.Append("PAUSED - ");
        title.Append(data.active_level_code.empty()
                         ? std::string_view{"MISSION"}
                         : std::string_view{data.active_level_code});
        StackText subtitle;
        subtitle.Append("IPCA AGENCY TERMINAL");
        if (!data.graphics_preset_label.empty())
        {
            subtitle.Append("  //  ");
            subtitle.Append(data.graphics_preset_label);
        }
        if (fw > 28.0F && fh > 66.0F)
        {
            DrawIpcaHeaderBanner(
                s, 14.0F, 14.0F, fw - 28.0F, 50.0F, title.View(), subtitle.View(), data.high_contrast);
        }

        constexpr std::size_t kOptionCount = static_cast<std::size_t>(PcPauseMenuOption::Count);
        const std::size_t selected =
            data.selected_main_index < kOptionCount ? data.selected_main_index : (kOptionCount - 1U);

        for (std::size_t i = 0U; i < kOptionCount; ++i)
        {
            const float row_y = 74.0F + static_cast<float>(i) * 39.0F;
            const auto opt = static_cast<PcPauseMenuOption>(i);
            const bool is_selected = (i == selected);
            const bool is_disabled =
                (opt == PcPauseMenuOption::Movies && !data.movies_available);

            if (is_selected)
            {
                DrawIpcaSelectionBrackets(s, 24.0F, row_y, content_w, 34.0F, data.high_contrast);
            }
            else
            {
                FillRoundedRectAa(s, 24.0F, row_y, content_w, 34.0F, 3.0F, p.row_bg,
                    WithAlpha(is_disabled ? p.dimmed : p.border, 160U), 1.0F);
            }

            StackText line;
            line.Append(pc_pause_menu_detail::MainOptionLabel(opt));
            if (is_disabled)
                line.Append(" [N/A]");

            const Rgba8 text_col = is_selected ? p.gold : (is_disabled ? p.dimmed : p.ink);
            const Rgba8 glow_col = is_selected ? WithAlpha(p.electric_blue, 110U) : Rgba8{0U, 0U, 0U, 0U};
            DrawIpcaTextRgba8(s, line.View(), 42.0F, row_y + 10.0F, 13.0F, text_col, 0.16F, true,
                glow_col, content_w - 36.0F);
        }

        if (height >= 428U)
        {
            FillRoundedRectAa(s, 24.0F, 398.0F, content_w, 28.0F, 3.0F, p.row_bg,
                WithAlpha(p.electric_blue, 175U), 1.0F);
            float kx = 34.0F;
            kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "UP/DN", "SELECT", data.high_contrast);
            kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "ENTER", "CONFIRM", data.high_contrast);
            (void)DrawIpcaKeyLegendPill(s, kx, 404.5F, "P/ESC", "RESUME", data.high_contrast);
        }
        return;
    }

    // MissionSelect mode.
    StackText ms_title;
    ms_title.Append("MISSION SELECT (");
    ms_title.AppendU32(static_cast<std::uint32_t>(data.missions.size()));
    ms_title.Append(")");
    StackText ms_sub;
    ms_sub.Append("ACTIVE: ");
    ms_sub.Append(data.active_level_code.empty()
                      ? std::string_view{"NONE"}
                      : std::string_view{data.active_level_code});
    if (!data.graphics_preset_label.empty())
    {
        ms_sub.Append("  //  ");
        ms_sub.Append(data.graphics_preset_label);
    }
    if (fw > 28.0F && fh > 66.0F)
    {
        DrawIpcaHeaderBanner(
            s, 14.0F, 14.0F, fw - 28.0F, 50.0F, ms_title.View(), ms_sub.View(), data.high_contrast);
    }

    if (data.missions.empty())
    {
        FillRoundedRectAa(s, 24.0F, 180.0F, content_w, 48.0F, 4.0F, p.row_bg, p.border, 1.2F);
        DrawIpcaTextRgba8(s, "NO MISSIONS AVAILABLE", 48.0F, 197.0F, 13.0F, p.muted, 0.16F, true);
    }
    else
    {
        const std::size_t total = data.missions.size();
        const std::size_t selected = std::min(data.selected_mission_index, total - 1U);
        const bool needs_scroll = total > pc_pause_menu_detail::kVisibleMissionRows;
        std::size_t window_start = 0U;
        if (needs_scroll)
        {
            const std::size_t half = pc_pause_menu_detail::kVisibleMissionRows / 2U;
            const std::size_t max_start = total - pc_pause_menu_detail::kVisibleMissionRows;
            window_start = selected > half ? std::min(selected - half, max_start) : 0U;
        }
        const std::size_t visible =
            std::min(pc_pause_menu_detail::kVisibleMissionRows, total - window_start);
        const float row_w = needs_scroll && content_w > 18.0F ? (content_w - 14.0F) : content_w;

        for (std::size_t row = 0U; row < visible; ++row)
        {
            const std::size_t idx = window_start + row;
            const PcPauseMissionEntry& entry = data.missions[idx];
            const bool is_selected = (idx == selected);
            const bool is_active =
                !data.active_level_code.empty() && entry.code == data.active_level_code;
            const float row_y = 74.0F + static_cast<float>(row) * 31.0F;

            if (is_selected)
            {
                DrawIpcaSelectionBrackets(s, 24.0F, row_y, row_w, 28.0F, data.high_contrast);
            }
            else
            {
                FillRoundedRectAa(s, 24.0F, row_y, row_w, 28.0F, 3.0F, p.row_bg,
                    WithAlpha(is_active ? p.gold : (entry.completed ? p.green_ok : p.border), 170U),
                    1.0F);
            }

            StackText line;
            line.AppendTwoDigits(static_cast<std::uint32_t>(idx + 1U));
            line.Append(". ");
            const std::string_view code_sv =
                entry.code.empty() ? std::string_view{"LEVEL"} : std::string_view{entry.code};
            const std::string_view loc_sv = pc_pause_menu_detail::MissionLocationLabel(code_sv);
            line.Append(loc_sv.empty() ? code_sv : loc_sv);

            StackText tag;
            if (is_active)
                tag.Append("[ACTIVE] ");
            if (entry.completed)
            {
                if (entry.best_time_ms > 0U)
                {
                    const std::uint32_t total_sec = entry.best_time_ms / 1000U;
                    tag.Append("[DONE ");
                    tag.AppendTwoDigits(total_sec / 60U);
                    tag.AppendChar(':');
                    tag.AppendTwoDigits(total_sec % 60U);
                    tag.AppendChar(']');
                }
                else
                {
                    tag.Append("[DONE]");
                }
            }
            else if (!is_active)
            {
                tag.Append("[OPEN]");
            }

            const Rgba8 main_col = is_selected
                ? p.gold
                : (is_active ? p.cyan_bright : (entry.completed ? p.green_ok : p.ink));
            DrawIpcaTextRgba8(s, line.View(), 38.0F, row_y + 8.5F, 11.0F, main_col, 0.14F, true,
                is_selected ? WithAlpha(p.electric_blue, 95U) : Rgba8{0U, 0U, 0U, 0U},
                std::max(40.0F, row_w - 170.0F));

            const float tag_w = MeasureIpcaTextWidth(tag.View(), 9.5F, 0.12F);
            const Rgba8 tag_col = is_selected
                ? p.gold
                : (is_active ? p.amber_warn : (entry.completed ? p.green_ok : p.muted));
            DrawIpcaTextRgba8(s, tag.View(), std::max(38.0F, 24.0F + row_w - 14.0F - tag_w),
                row_y + 9.2F, 9.5F, tag_col, 0.12F, false);
        }

        if (needs_scroll && width > 40U)
        {
            const float track_x = 24.0F + row_w + 6.0F;
            constexpr float kTrackY = 74.0F;
            constexpr float kTrackH = 307.0F;
            FillRoundedRectAa(s, track_x, kTrackY, 6.0F, kTrackH, 2.0F, p.row_bg, p.border, 1.0F);
            const float thumb_h = std::max(24.0F,
                kTrackH * static_cast<float>(pc_pause_menu_detail::kVisibleMissionRows) /
                    static_cast<float>(total));
            const std::size_t max_start = total - pc_pause_menu_detail::kVisibleMissionRows;
            const float thumb_travel = std::max(0.0F, kTrackH - thumb_h);
            const float thumb_y = kTrackY +
                thumb_travel * (static_cast<float>(window_start) / static_cast<float>(max_start));
            FillRoundedRectAa(s, track_x + 1.0F, thumb_y, 4.0F, thumb_h, 1.5F, p.cyan_bright);
        }
    }

    if (height >= 428U)
    {
        FillRoundedRectAa(s, 24.0F, 398.0F, content_w, 28.0F, 3.0F, p.row_bg,
            WithAlpha(p.electric_blue, 175U), 1.0F);
        float kx = 34.0F;
        kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "UP/DN", "SELECT", data.high_contrast);
        kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "ENTER", "DEPLOY", data.high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx, 404.5F, "ESC", "BACK", data.high_contrast);
    }
}
} // namespace omega::app
