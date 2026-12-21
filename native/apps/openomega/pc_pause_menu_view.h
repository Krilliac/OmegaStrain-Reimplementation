#pragma once

#include "ipca_ui_theme.h"
#include "vanilla_fnt_text_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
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
    std::string_view title{};
};

struct PcPauseMissionDossier
{
    bool available = false;
    std::uint8_t stage_index = 0U;
    std::uint8_t stage_total = 0U;
    std::string stage_label;
    std::uint32_t objectives_completed = 0U;
    std::uint32_t objectives_total = 0U;
    std::uint32_t bonus_completed = 0U;
    std::uint32_t bonus_total = 0U;
    std::uint32_t shots_fired = 0U;
    std::uint32_t shots_hit = 0U;
    std::uint32_t npcs_neutralized = 0U;
    std::uint32_t npcs_total = 0U;
    std::uint32_t health_percent = 100U;
    std::uint32_t armor_percent = 100U;
    std::uint64_t elapsed_ms = 0ULL;
    std::string active_slot_label;
    std::string weapon_class_label;
    bool weapon_curve_from_gun = false;
    std::uint32_t ammo_in_magazine = 0U;
    std::uint32_t ammo_reserve = 0U;
    std::uint32_t weapon_rpm = 0U;
    std::uint32_t weapon_damage = 0U;
    std::uint32_t weapon_range_m = 0U;
    std::uint32_t agent_body_variant = 1U;
    std::uint32_t agent_head_variant = 1U;
    std::uint32_t agent_variant_count = 12U;
    std::uint32_t coop_peer_count = 0U;
    bool coop_is_host = false;
    bool show_failed_tab = false;
    std::string_view agency_rank_label{};
    std::string_view campaign_progress_line{};
    std::string_view best_time_label{};
    std::span<const std::string_view> failed_objectives{};
    std::array<std::uint8_t, 3U> coop_peer_health_percents{};
    std::array<bool, 3U> coop_peer_downed{};
    std::uint8_t dossier_tab = 0U; // 0=Objectives, 1=Briefing, 2=Loadout, 3=Agency
    std::uint32_t weapon_reload_ms = 0U;
    std::string_view agency_medals_line{};
    std::span<const std::string_view> agency_medal_names{};
    bool loadout_modify_subview = false;
    bool is_slot_preview = false;
    float weapon_spread_deg = 0.0F;
    std::string weapon_barrel_label{};
};

enum class PcPauseMenuHitKind : std::uint8_t
{
    None = 0U,
    MainOption,
    MissionRow,
    DossierTab,
    LoadoutSlotPrev,
    LoadoutSlotNext,
    LoadoutToggleModify,
    ToggleUiStyle,
};

struct PcPauseMenuHitResult
{
    PcPauseMenuHitKind kind = PcPauseMenuHitKind::None;
    std::size_t index = 0U;

    [[nodiscard]] constexpr bool operator==(const PcPauseMenuHitResult&) const = default;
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
    PcPauseMissionDossier dossier{};
    bool vanilla_style = false;
    VanillaBitmapFontView vanilla_font{};
    std::span<const std::uint8_t> disc_composed_rgba8{};
    PcPauseMenuHitResult hover{};
    std::string_view active_title{};
};

struct PcPauseMenuHitLayout
{
    PcPauseMenuMode mode = PcPauseMenuMode::Main;
    bool dossier_available = false;
    std::uint8_t dossier_tab = 0U; // 0=Objectives, 1=Briefing, 2=Loadout, 3=Agency
    bool vanilla_disc_layout = false;
    bool disc_composed = false;
    std::size_t mission_count = 0U;
    std::size_t mission_scroll_offset = 0U;
};

namespace pc_pause_menu_detail
{
inline constexpr std::size_t kVisibleMissionRows = 10U;

[[nodiscard]] constexpr std::size_t ComputeMissionScrollOffset(
    const std::size_t mission_count, const std::size_t selected_mission_index) noexcept
{
    if (mission_count <= kVisibleMissionRows)
        return 0U;
    const std::size_t selected = std::min(selected_mission_index, mission_count - 1U);
    const std::size_t half = kVisibleMissionRows / 2U;
    const std::size_t max_start = mission_count - kVisibleMissionRows;
    return selected > half ? std::min(selected - half, max_start) : 0U;
}

[[nodiscard]] constexpr bool RectContainsF(const float px, const float py,
    const float rx, const float ry, const float rw, const float rh) noexcept
{
    return px >= rx && px < rx + rw && py >= ry && py < ry + rh;
}

[[nodiscard]] inline float KeyLegendPillAdvance(
    const std::string_view key_text, const std::string_view action_text) noexcept
{
    constexpr float kKeyH = 8.5F;
    constexpr float kTrack = 0.14F;
    const float pill_w = ipca_ui::MeasureIpcaTextWidth(key_text, kKeyH, kTrack) + 10.0F;
    float adv = pill_w + 5.0F;
    if (!action_text.empty())
        adv += ipca_ui::MeasureIpcaTextWidth(action_text, kKeyH, kTrack) + 12.0F;
    return adv;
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

// Mounted names are borrowed for this frame. Keep standalone sector labels as a fallback.
[[nodiscard]] constexpr std::string_view MissionLocationLabel(
    const std::string_view code, const std::string_view mounted_title = {}) noexcept
{
    if (!mounted_title.empty())
        return mounted_title;
    if (code == "TORONTO1") return "TORONTO SECTOR 1";
    if (code == "TORONTO2") return "TORONTO SECTOR 2";
    if (code == "TORONTO3") return "TORONTO SECTOR 3";
    if (code == "MINSK") return "MINSK SAFEHOUSE";
    if (code == "BELARUS1") return "BELARUS BORDER";
    if (code == "BELARUS2") return "BELARUS RAILYARD";
    if (code == "BELARUS3") return "BELARUS BUNKER";
    if (code == "KYRGSTAN") return "KYRGYZSTAN OUTPOST";
    if (code == "ITALY") return "ITALIAN COMPOUND";
    if (code == "TOKYO") return "TOKYO TOWER";
    if (code == "YEMEN1") return "YEMEN OUTPOST";
    if (code == "YEMEN2") return "YEMEN CITADEL";
    if (code == "CHECHNYA") return "CAUCASUS SECTOR";
    if (code == "CHECHNYA1") return "CAUCASUS RIDGE";
    if (code == "CHECHNYA2") return "CAUCASUS DEPOT";
    if (code == "LORELEI") return "NORTHERN VESSEL";
    if (code == "MYANMAR") return "JUNGLE SECTOR";
    if (code == "MYANMAR1") return "JUNGLE APPROACH";
    if (code == "MYANMAR2") return "RIVER FACILITY";
    if (code == "MYANMAR3") return "INNER SANCTUM";
    if (code == "ZURICH") return "ZURICH SECTOR";
    if (code == "MNTNEGR1") return "MONTENEGRO SECTOR";
    if (code == "UKRAINE") return "BLACK SEA SECTOR";
    if (code == "UKRAINE1") return "BLACK SEA DOCKS";
    if (code == "UKRAINE2") return "HARBOR REFINERY";
    if (code == "TRAINING") return "AGENCY TRAINING";
    if (code == "CARTHAGE") return "COASTAL RUINS";
    return "";
}

inline void DrawIpcaTextFitted(const ipca_ui::Rgba8Surface s, const std::string_view text,
    const float x, const float y, const float pixel_height, const ipca_ui::Rgba8 color,
    const float max_width, const float tracking = 0.12F, const bool drop_shadow = false,
    const ipca_ui::Rgba8 glow_color = {0U, 0U, 0U, 0U}, const float min_height = 6.0F) noexcept
{
    if (!s.valid() || text.empty() || max_width <= 0.0F || pixel_height <= 0.0F)
        return;
    const float measured = ipca_ui::MeasureIpcaTextWidth(text, pixel_height, tracking);
    float eff_h = pixel_height;
    float eff_y = y;
    if (measured > max_width && measured > 1.0e-3F)
    {
        eff_h = std::max(min_height, pixel_height * (max_width / measured));
        eff_y = y + (pixel_height - eff_h) * 0.5F;
    }
    ipca_ui::DrawIpcaTextRgba8(
        s, text, x, eff_y, eff_h, color, tracking, drop_shadow, glow_color, max_width);
}

[[nodiscard]] inline float MeasurePauseUiTextWidth(const std::string_view text,
    const float pixel_height, const float tracking, const bool vanilla_mode,
    const VanillaBitmapFontView& vanilla_font) noexcept
{
    if (vanilla_mode && vanilla_font.valid())
        return MeasureVanillaBitmapTextWidth(vanilla_font, text, pixel_height, 1.0F);
    return ipca_ui::MeasureIpcaTextWidth(text, pixel_height, tracking);
}

inline void DrawPauseUiText(const ipca_ui::Rgba8Surface s, const std::string_view text,
    const float x, const float y, const float pixel_height, const ipca_ui::Rgba8 color,
    const float max_width, const float tracking, const bool drop_shadow,
    const ipca_ui::Rgba8 glow_color, const bool vanilla_mode,
    const VanillaBitmapFontView& vanilla_font, const float min_height = 6.0F) noexcept
{
    if (vanilla_mode && vanilla_font.valid())
    {
        DrawVanillaBitmapTextRgba8(s, vanilla_font, text, x, y, pixel_height, color,
            drop_shadow, glow_color, max_width);
        return;
    }
    DrawIpcaTextFitted(
        s, text, x, y, pixel_height, color, max_width, tracking, drop_shadow, glow_color, min_height);
}

[[nodiscard]] constexpr std::string_view VanillaMainOptionLabel(
    const PcPauseMenuOption option) noexcept
{
    switch (option)
    {
    case PcPauseMenuOption::Resume:
        return "RESUME";
    case PcPauseMenuOption::MissionSelect:
        return "MISSIONS";
    case PcPauseMenuOption::SaveLoad:
        return "AGENT / SAVE";
    case PcPauseMenuOption::ControlsGraphics:
        return "OPTIONS";
    case PcPauseMenuOption::Movies:
        return "MOVIES";
    case PcPauseMenuOption::Multiplayer:
        return "LAN CELL";
    case PcPauseMenuOption::ReturnToTitle:
        return "TITLE";
    case PcPauseMenuOption::Quit:
        return "QUIT";
    case PcPauseMenuOption::Count:
    default:
        return "";
    }
}

inline void AppendReloadDurationText(ipca_ui::StackText& out,
    const std::uint32_t reload_ms) noexcept
{
    if (reload_ms == 0U)
    {
        out.Append("--");
        return;
    }
    const std::uint32_t centis = (reload_ms + 5U) / 10U;
    out.AppendU32(centis / 100U);
    out.AppendChar('.');
    out.AppendTwoDigits(centis % 100U);
    out.AppendChar('S');
}

[[nodiscard]] inline std::string_view ResolveLoadoutBarrelLabel(
    const PcPauseMissionDossier& d) noexcept
{
    if (!d.weapon_barrel_label.empty())
        return d.weapon_barrel_label;
    if (d.weapon_class_label.find("MARKSMAN") != std::string::npos)
        return "MATCH LONG";
    if (d.weapon_class_label.find("SMG") != std::string::npos)
        return "COMPACT";
    return "TACTICAL";
}

[[nodiscard]] inline float ResolveLoadoutSpreadDegrees(
    const PcPauseMissionDossier& d) noexcept
{
    if (std::isfinite(d.weapon_spread_deg) && d.weapon_spread_deg > 0.0F)
        return std::clamp(d.weapon_spread_deg, 0.05F, 45.0F);
    if (d.weapon_class_label.find("MARKSMAN") != std::string::npos)
        return 0.35F;
    if (d.weapon_class_label.find("SMG") != std::string::npos)
        return 2.40F;
    return 1.10F;
}

inline void AppendSpreadDegreesText(ipca_ui::StackText& out,
    const float spread_deg) noexcept
{
    if (!std::isfinite(spread_deg) || spread_deg <= 0.0F)
    {
        out.Append("--");
        return;
    }
    const float clamped = std::clamp(spread_deg, 0.01F, 99.99F);
    const auto centis = static_cast<std::uint32_t>(clamped * 100.0F + 0.5F);
    out.AppendU32(centis / 100U);
    out.AppendChar('.');
    out.AppendTwoDigits(centis % 100U);
    out.Append(" DEG");
}

inline void AppendSquadLinkVitalsText(ipca_ui::StackText& out,
    const PcPauseMissionDossier& d, const bool compact_prefix, bool& any_peer_downed) noexcept
{
    any_peer_downed = false;
    const bool coop_active = d.coop_is_host || d.coop_peer_count > 0U;
    if (!coop_active)
    {
        out.Append("SOLO");
        return;
    }
    if (d.coop_is_host)
    {
        out.Append(compact_prefix && d.coop_peer_count > 0U ? "HOST +" : "CO-OP HOST +");
        out.AppendU32(d.coop_peer_count);
    }
    else
    {
        out.Append(compact_prefix && d.coop_peer_count > 0U ? "PEER +" : "CO-OP PEER +");
        out.AppendU32(d.coop_peer_count);
    }
    if (d.coop_peer_count > 0U)
    {
        const std::size_t peer_n = std::min<std::size_t>(
            d.coop_peer_count, d.coop_peer_health_percents.size());
        out.Append(compact_prefix ? " | " : " [");
        for (std::size_t pi = 0U; pi < peer_n; ++pi)
        {
            if (pi > 0U)
                out.AppendChar(' ');
            out.AppendChar('P');
            out.AppendU32(static_cast<std::uint32_t>(pi + 2U));
            out.AppendChar(':');
            if (d.coop_peer_downed[pi])
            {
                out.Append("DOWN");
                any_peer_downed = true;
            }
            else
            {
                out.AppendU32(std::min<std::uint32_t>(d.coop_peer_health_percents[pi], 100U));
                out.AppendChar('%');
            }
        }
        if (!compact_prefix)
            out.AppendChar(']');
    }
}

inline void DrawPs2VanillaPauseTabStrip(const ipca_ui::Rgba8Surface s,
    const float rx, const float rx_end, const VanillaBitmapFontView& vanilla_font,
    const std::uint8_t active_tab, const ipca_ui::Rgba8 ps2_gold,
    const ipca_ui::Rgba8 ps2_muted, const ipca_ui::Rgba8 ps2_hairline,
    const PcPauseMenuHitResult hover = {}) noexcept
{
    using namespace ipca_ui;
    const float rw = std::max(120.0F, rx_end - rx);
    // 4-tab strip at top of right PDA pane (y=46..64), matching PcPauseMenuHitAt 1:1.
    constexpr std::array<std::string_view, 4U> kTabLabels{
        "1:OBJ", "2:BRIEF", "3:LOADOUT", "4:AGENCY"};
    constexpr float kTabGap = 4.0F;
    const float tab_w = (rw - kTabGap * 3.0F) * 0.25F;
    for (std::size_t ti = 0U; ti < kTabLabels.size(); ++ti)
    {
        const float tx = rx + static_cast<float>(ti) * (tab_w + kTabGap);
        const bool is_active = (static_cast<std::uint8_t>(ti) == active_tab);
        const bool is_hovered = !is_active &&
            hover.kind == PcPauseMenuHitKind::DossierTab && hover.index == ti;
        FillRoundedRectAa(s, tx, 46.0F, tab_w, 16.5F, 1.8F,
            is_active ? Rgba8{18U, 48U, 82U, 236U}
                      : (is_hovered ? Rgba8{14U, 38U, 66U, 224U} : Rgba8{6U, 15U, 28U, 192U}),
            is_active ? Rgba8{118U, 204U, 255U, 240U}
                      : (is_hovered ? Rgba8{148U, 214U, 252U, 232U}
                                    : Rgba8{72U, 108U, 146U, 150U}),
            is_hovered ? 1.2F : 1.0F);
        DrawVanillaBitmapTextRgba8(s, vanilla_font, kTabLabels[ti], tx + 5.0F, 50.0F, 8.0F,
            is_active ? ps2_gold : (is_hovered ? Rgba8{238U, 246U, 255U, 255U} : ps2_muted),
            is_active, {0U, 0U, 0U, 0U}, tab_w - 8.0F);
    }
    DrawLineAa(s, rx, 66.5F, rx_end, 66.5F, 0.9F, ps2_hairline);
}

inline void DrawPs2VanillaPauseTabbedDossier(const ipca_ui::Rgba8Surface s,
    const float rx, const float rx_end, const PcPauseMenuViewData& data,
    const std::uint8_t active_tab) noexcept
{
    using namespace ipca_ui;
    const float rw = std::max(120.0F, rx_end - rx);
    const PcPauseMissionDossier& d = data.dossier;

    const Rgba8 ps2_white{244U, 248U, 255U, 255U};
    const Rgba8 ps2_silver{196U, 214U, 232U, 255U};
    const Rgba8 ps2_muted{136U, 168U, 200U, 255U};
    const Rgba8 ps2_ice{164U, 218U, 255U, 255U};
    const Rgba8 ps2_gold{255U, 217U, 51U, 255U};
    const Rgba8 ps2_green{86U, 224U, 142U, 255U};
    const Rgba8 ps2_armor{54U, 148U, 232U, 255U};
    const Rgba8 ps2_life{206U, 26U, 34U, 255U};
    const Rgba8 ps2_hairline{126U, 164U, 202U, 165U};

    DrawPs2VanillaPauseTabStrip(
        s, rx, rx_end, data.vanilla_font, active_tab, ps2_gold, ps2_muted, ps2_hairline, data.hover);

    const float val_x = rx + 106.0F;
    const float val_w = std::max(80.0F, rx_end - val_x);

    if (active_tab == 1U)
    {
        // Tab 1: BRIEFING
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "OPERATION BRIEFING", rx, 73.0F, 9.6F,
            ps2_ice, true, {0U, 0U, 0U, 0U}, rw);
        const std::string_view code = data.active_level_code.empty()
            ? std::string_view{"MISSION"}
            : std::string_view{data.active_level_code};
        const std::string_view loc = MissionLocationLabel(code, data.active_title);
        StackText op_line;
        op_line.Append(code);
        if (!loc.empty())
        {
            op_line.Append(" // ");
            op_line.Append(loc);
        }
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, op_line.View(), rx + 6.0F, 92.0F, 9.2F,
            ps2_gold, true, {0U, 0U, 0U, 0U}, rw - 8.0F);

        const std::uint32_t st_total = d.stage_total > 0U
            ? static_cast<std::uint32_t>(d.stage_total)
            : (d.objectives_total > 0U ? d.objectives_total : 4U);
        const std::uint32_t st_idx = d.stage_index > 0U
            ? std::min<std::uint32_t>(d.stage_index, st_total)
            : (d.objectives_total > 0U
                    ? std::min<std::uint32_t>(d.objectives_completed + 1U, st_total)
                    : 1U);
        StackText stage_line;
        stage_line.Append("STAGE ");
        stage_line.AppendU32(st_idx);
        stage_line.AppendChar('/');
        stage_line.AppendU32(st_total);
        if (!d.stage_label.empty())
        {
            stage_line.Append(": ");
            stage_line.Append(d.stage_label);
        }
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, stage_line.View(), rx + 6.0F, 113.0F, 8.8F,
            ps2_white, true, {0U, 0U, 0U, 0U}, rw - 8.0F);

        StackText prog_line;
        prog_line.Append("PRIMARY ");
        prog_line.AppendU32(d.objectives_completed);
        prog_line.AppendChar('/');
        prog_line.AppendU32(d.objectives_total);
        prog_line.Append("    BONUS ");
        prog_line.AppendU32(d.bonus_completed);
        prog_line.AppendChar('/');
        prog_line.AppendU32(d.bonus_total);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, prog_line.View(), rx + 6.0F, 134.0F, 8.6F,
            ps2_silver, true, {0U, 0U, 0U, 0U}, rw - 8.0F);

        DrawLineAa(s, rx, 155.0F, rx_end, 155.0F, 0.9F, ps2_hairline);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "FAILED OBJECTIVES", rx, 163.0F, 9.2F,
            ps2_ice, true, {0U, 0U, 0U, 0U}, rw);

        if (d.failed_objectives.empty())
        {
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "NONE FAILED", rx + 8.0F, 184.0F, 8.8F,
                ps2_green, true, {0U, 0U, 0U, 0U}, rw - 10.0F);
        }
        else
        {
            const std::size_t fail_n = std::min<std::size_t>(d.failed_objectives.size(), 6U);
            for (std::size_t fi = 0U; fi < fail_n; ++fi)
            {
                StackText fl;
                fl.Append("- ");
                fl.Append(d.failed_objectives[fi]);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, fl.View(), rx + 8.0F,
                    184.0F + static_cast<float>(fi) * 24.0F, 8.4F,
                    Rgba8{255U, 144U, 132U, 255U}, true, {0U, 0U, 0U, 0U}, rw - 12.0F);
            }
        }
    }
    else if (active_tab == 2U)
    {
        // Tab 2: LOADOUT (EQSETUP / EQMODIFY + read-only Q/E slot preview)
        float badge_right = rx_end;
        if (d.weapon_curve_from_gun)
        {
            const float gx = badge_right - 44.0F;
            FillRoundedRectAa(s, gx, 71.0F, 44.0F, 14.0F, 2.0F,
                Rgba8{14U, 46U, 72U, 232U}, ps2_ice, 1.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, ".GUN", gx + 7.0F, 74.0F, 8.0F,
                ps2_gold, true, {0U, 0U, 0U, 0U}, 36.0F);
            badge_right = gx - 4.0F;
        }
        if (d.is_slot_preview)
        {
            constexpr float kPreviewW = 68.0F;
            const float px = badge_right - kPreviewW;
            FillRoundedRectAa(s, px, 71.0F, kPreviewW, 14.0F, 2.0F,
                Rgba8{46U, 34U, 10U, 236U}, ps2_gold, 1.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "[PREVIEW]", px + 4.0F, 74.0F, 7.6F,
                ps2_gold, true, {0U, 0U, 0U, 0U}, kPreviewW - 8.0F);
            badge_right = px - 4.0F;
        }
        const float hdr_max_w = std::max(80.0F, badge_right - rx - 2.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
            d.loadout_modify_subview ? "LOADOUT MODIFY" : "TACTICAL LOADOUT",
            rx, 73.0F, 9.6F, ps2_ice, true, {0U, 0U, 0U, 0U}, hdr_max_w);

        StackText wpn_txt;
        wpn_txt.Append(d.active_slot_label.empty()
                           ? std::string_view{"PRIMARY"}
                           : std::string_view{d.active_slot_label});
        wpn_txt.Append(" / ");
        wpn_txt.Append(d.weapon_class_label.empty()
                           ? std::string_view{"STANDARD"}
                           : std::string_view{d.weapon_class_label});
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "WEAPON:", rx + 8.0F, 96.0F, 8.6F,
            ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, wpn_txt.View(), val_x, 96.0F, 8.8F,
            ps2_white, true, {0U, 0U, 0U, 0U}, val_w);

        if (d.loadout_modify_subview)
        {
            StackText mag_rpm;
            mag_rpm.AppendU32(d.ammo_in_magazine);
            mag_rpm.Append(" / ");
            mag_rpm.AppendU32(d.ammo_reserve);
            mag_rpm.Append("   RPM ");
            if (d.weapon_rpm > 0U) mag_rpm.AppendU32(d.weapon_rpm); else mag_rpm.Append("--");
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "MAG / RPM:", rx + 8.0F, 118.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, mag_rpm.View(), val_x, 118.0F, 8.6F,
                d.ammo_in_magazine == 0U ? ps2_life : ps2_gold, true, {0U, 0U, 0U, 0U}, val_w);

            StackText dmg_rng;
            dmg_rng.Append("DMG ");
            if (d.weapon_damage > 0U) dmg_rng.AppendU32(d.weapon_damage); else dmg_rng.Append("--");
            dmg_rng.Append("   RNG ");
            if (d.weapon_range_m > 0U)
            {
                dmg_rng.AppendU32(d.weapon_range_m);
                dmg_rng.AppendChar('M');
            }
            else
            {
                dmg_rng.Append("--");
            }
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "DMG / RNG:", rx + 8.0F, 140.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, dmg_rng.View(), val_x, 140.0F, 8.6F,
                ps2_white, true, {0U, 0U, 0U, 0U}, val_w);

            StackText rel_txt;
            AppendReloadDurationText(rel_txt, d.weapon_reload_ms);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "RELOAD:", rx + 8.0F, 162.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, rel_txt.View(), val_x, 162.0F, 8.8F,
                ps2_gold, true, {0U, 0U, 0U, 0U}, val_w);

            DrawLineAa(s, rx, 183.0F, rx_end, 183.0F, 0.9F, ps2_hairline);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "BALLISTICS TUNING", rx, 191.0F, 8.8F,
                ps2_gold, true, {0U, 0U, 0U, 0U}, rw);

            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "BARREL:", rx + 8.0F, 212.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, ResolveLoadoutBarrelLabel(d),
                val_x, 212.0F, 8.8F, ps2_ice, true, {0U, 0U, 0U, 0U}, val_w);

            StackText spread_txt;
            AppendSpreadDegreesText(spread_txt, ResolveLoadoutSpreadDegrees(d));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "SPREAD:", rx + 8.0F, 234.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, spread_txt.View(), val_x, 234.0F, 8.8F,
                ps2_white, true, {0U, 0U, 0U, 0U}, val_w);

            const std::string_view curve_lbl =
                d.weapon_curve_from_gun ? "RETAIL .GUN" : "DEFAULT";
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "CURVE:", rx + 8.0F, 256.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, curve_lbl, val_x, 256.0F, 8.8F,
                d.weapon_curve_from_gun ? ps2_gold : ps2_silver, true, {0U, 0U, 0U, 0U}, val_w);

            DrawLineAa(s, rx, 279.0F, rx_end, 279.0F, 0.9F, ps2_hairline);
            const std::uint32_t var_count = std::max<std::uint32_t>(1U, d.agent_variant_count);
            const std::uint32_t body_var =
                std::clamp<std::uint32_t>(d.agent_body_variant, 1U, var_count);
            const std::uint32_t head_var =
                std::clamp<std::uint32_t>(d.agent_head_variant, 1U, var_count);
            StackText op_txt;
            op_txt.Append("BODY ");
            op_txt.AppendU32(body_var);
            op_txt.AppendChar('/');
            op_txt.AppendU32(var_count);
            op_txt.Append(" // HEAD ");
            op_txt.AppendU32(head_var);
            op_txt.AppendChar('/');
            op_txt.AppendU32(var_count);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "OPERATIVE:", rx + 8.0F, 290.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, op_txt.View(), val_x, 290.0F, 8.8F,
                ps2_white, true, {0U, 0U, 0U, 0U}, val_w);

            const std::uint32_t armor_pct = std::min(d.armor_percent, 100U);
            const std::uint32_t health_pct = std::min(d.health_percent, 100U);
            const float half_w = std::max(72.0F, (val_w - 14.0F) * 0.5F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "VITALS:", rx + 8.0F, 316.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            FillRoundedRectAa(s, val_x, 321.0F, half_w, 6.0F, 1.0F,
                Rgba8{6U, 13U, 24U, 224U}, Rgba8{152U, 176U, 198U, 215U}, 0.9F);
            if (armor_pct > 0U)
            {
                FillRoundedRectAa(s, val_x + 1.5F, 322.5F,
                    (half_w - 3.0F) * (static_cast<float>(armor_pct) / 100.0F), 3.0F, 0.5F, ps2_armor);
            }
            const float lx = val_x + half_w + 14.0F;
            FillRoundedRectAa(s, lx, 321.0F, half_w, 6.0F, 1.0F,
                Rgba8{6U, 13U, 24U, 224U}, Rgba8{152U, 176U, 198U, 215U}, 0.9F);
            if (health_pct > 0U)
            {
                FillRoundedRectAa(s, lx + 1.5F, 322.5F,
                    (half_w - 3.0F) * (static_cast<float>(health_pct) / 100.0F), 3.0F, 0.5F, ps2_life);
            }
        }
        else
        {
            StackText ammo_txt;
            ammo_txt.AppendU32(d.ammo_in_magazine);
            ammo_txt.Append(" / ");
            ammo_txt.AppendU32(d.ammo_reserve);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "MAG / RES:", rx + 8.0F, 119.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, ammo_txt.View(), val_x, 119.0F, 8.8F,
                d.ammo_in_magazine == 0U ? ps2_life : ps2_gold, true, {0U, 0U, 0U, 0U}, val_w);

            StackText rpm_txt;
            if (d.weapon_rpm > 0U) rpm_txt.AppendU32(d.weapon_rpm); else rpm_txt.Append("--");
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "FIRE RATE:", rx + 8.0F, 142.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, rpm_txt.View(), val_x, 142.0F, 8.8F,
                ps2_ice, true, {0U, 0U, 0U, 0U}, val_w);

            StackText dmg_txt;
            if (d.weapon_damage > 0U) dmg_txt.AppendU32(d.weapon_damage); else dmg_txt.Append("--");
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "BASE DAMAGE:", rx + 8.0F, 165.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, dmg_txt.View(), val_x, 165.0F, 8.8F,
                ps2_white, true, {0U, 0U, 0U, 0U}, val_w);

            StackText rng_txt;
            if (d.weapon_range_m > 0U)
            {
                rng_txt.AppendU32(d.weapon_range_m);
                rng_txt.AppendChar('M');
            }
            else
            {
                rng_txt.Append("--");
            }
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "EFF RANGE:", rx + 8.0F, 188.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, rng_txt.View(), val_x, 188.0F, 8.8F,
                ps2_silver, true, {0U, 0U, 0U, 0U}, val_w);

            StackText rel_txt;
            rel_txt.Append("RELOAD: ");
            AppendReloadDurationText(rel_txt, d.weapon_reload_ms);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "RELOAD TIME:", rx + 8.0F, 211.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, rel_txt.View(), val_x, 211.0F, 8.8F,
                ps2_gold, true, {0U, 0U, 0U, 0U}, val_w);

            DrawLineAa(s, rx, 236.0F, rx_end, 236.0F, 0.9F, ps2_hairline);
            const std::uint32_t var_count = std::max<std::uint32_t>(1U, d.agent_variant_count);
            const std::uint32_t body_var =
                std::clamp<std::uint32_t>(d.agent_body_variant, 1U, var_count);
            const std::uint32_t head_var =
                std::clamp<std::uint32_t>(d.agent_head_variant, 1U, var_count);
            StackText op_txt;
            op_txt.Append("BODY ");
            op_txt.AppendU32(body_var);
            op_txt.AppendChar('/');
            op_txt.AppendU32(var_count);
            op_txt.Append(" // HEAD ");
            op_txt.AppendU32(head_var);
            op_txt.AppendChar('/');
            op_txt.AppendU32(var_count);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "OPERATIVE:", rx + 8.0F, 248.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, op_txt.View(), val_x, 248.0F, 8.8F,
                ps2_white, true, {0U, 0U, 0U, 0U}, val_w);

            const std::uint32_t armor_pct = std::min(d.armor_percent, 100U);
            const std::uint32_t health_pct = std::min(d.health_percent, 100U);
            const float half_w = std::max(72.0F, (val_w - 14.0F) * 0.5F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "VITALS:", rx + 8.0F, 276.0F, 8.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
            FillRoundedRectAa(s, val_x, 281.0F, half_w, 6.0F, 1.0F,
                Rgba8{6U, 13U, 24U, 224U}, Rgba8{152U, 176U, 198U, 215U}, 0.9F);
            if (armor_pct > 0U)
            {
                FillRoundedRectAa(s, val_x + 1.5F, 282.5F,
                    (half_w - 3.0F) * (static_cast<float>(armor_pct) / 100.0F), 3.0F, 0.5F, ps2_armor);
            }
            const float lx = val_x + half_w + 14.0F;
            FillRoundedRectAa(s, lx, 281.0F, half_w, 6.0F, 1.0F,
                Rgba8{6U, 13U, 24U, 224U}, Rgba8{152U, 176U, 198U, 215U}, 0.9F);
            if (health_pct > 0U)
            {
                FillRoundedRectAa(s, lx + 1.5F, 282.5F,
                    (half_w - 3.0F) * (static_cast<float>(health_pct) / 100.0F), 3.0F, 0.5F, ps2_life);
            }
        }
    }
    else
    {
        // Tab 3: AGENCY
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "AGENCY SERVICE RECORD", rx, 73.0F, 9.6F,
            ps2_ice, true, {0U, 0U, 0U, 0U}, rw);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "RANK:", rx + 8.0F, 95.0F, 8.6F,
            ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
            d.agency_rank_label.empty() ? std::string_view{"FIELD OPERATIVE"} : d.agency_rank_label,
            val_x, 95.0F, 8.8F, ps2_gold, true, {0U, 0U, 0U, 0U}, val_w);

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "CAMPAIGN:", rx + 8.0F, 117.0F, 8.6F,
            ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
        StackText camp_txt;
        camp_txt.Append(d.campaign_progress_line.empty()
                            ? std::string_view{"CAMPAIGN 0/18"}
                            : d.campaign_progress_line);
        const bool has_best_already =
            d.campaign_progress_line.find("BEST ") != std::string_view::npos;
        if (!d.best_time_label.empty() && !has_best_already)
        {
            camp_txt.Append("  //  BEST ");
            camp_txt.Append(d.best_time_label);
        }
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, camp_txt.View(), val_x, 117.0F, 8.2F,
            ps2_ice, true, {0U, 0U, 0U, 0U}, val_w);

        DrawLineAa(s, rx, 140.0F, rx_end, 140.0F, 0.9F, ps2_hairline);
        const std::string_view medals_hdr = d.agency_medals_line.empty()
            ? std::string_view{"MEDALS: 0/6  [NONE EARNED]"}
            : d.agency_medals_line;
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, medals_hdr, rx + 6.0F, 149.0F, 8.4F,
            ps2_gold, true, {0U, 0U, 0U, 0U}, rw - 10.0F);

        const std::size_t medal_n = std::min<std::size_t>(d.agency_medal_names.size(), 6U);
        if (medal_n == 0U)
        {
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "NO COMMENDATIONS ON FILE",
                rx + 10.0F, 174.0F, 8.4F, ps2_muted, true, {0U, 0U, 0U, 0U}, rw - 16.0F);
        }
        else
        {
            const float col_w = (rw - 12.0F) * 0.5F;
            for (std::size_t mi = 0U; mi < medal_n; ++mi)
            {
                const float mx = rx + 4.0F + static_cast<float>(mi % 2U) * (col_w + 4.0F);
                const float my = 172.0F + static_cast<float>(mi / 2U) * 28.0F;
                FillRoundedRectAa(s, mx, my, col_w, 22.0F, 2.0F,
                    Rgba8{10U, 26U, 46U, 212U}, Rgba8{112U, 176U, 224U, 180U}, 0.9F);
                DrawFilledCircleAa(s, mx + 8.0F, my + 11.0F, 2.4F, ps2_gold);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, d.agency_medal_names[mi],
                    mx + 15.0F, my + 6.5F, 8.0F, ps2_white, true, {0U, 0U, 0U, 0U}, col_w - 20.0F);
            }
        }

        DrawLineAa(s, rx, 266.0F, rx_end, 266.0F, 0.9F, ps2_hairline);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "SQUAD LINK:", rx + 8.0F, 278.0F, 8.6F,
            ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
        bool any_peer_downed = false;
        StackText coop_txt;
        AppendSquadLinkVitalsText(coop_txt, d, false, any_peer_downed);
        const bool coop_active = d.coop_is_host || d.coop_peer_count > 0U;
        const Rgba8 coop_col = any_peer_downed
            ? Rgba8{255U, 126U, 112U, 255U}
            : (coop_active ? ps2_ice : ps2_silver);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, coop_txt.View(), val_x, 278.0F, 8.0F,
            coop_col, true, {0U, 0U, 0U, 0U}, val_w);
    }

    // Bottom footer inside right pane with [ / ] TAB affordance (Tab 2 adds Q/E & R hints).
    DrawLineAa(s, rx, 369.0F, rx_end, 369.0F, 0.9F, ps2_hairline);
    if (active_tab == 2U)
    {
        if (data.hover.kind == PcPauseMenuHitKind::LoadoutSlotPrev)
        {
            FillRoundedRectAa(s, 290.0F, 373.0F, 56.0F, 16.0F, 2.0F,
                Rgba8{16U, 46U, 78U, 215U}, ps2_ice, 1.1F);
        }
        else if (data.hover.kind == PcPauseMenuHitKind::LoadoutSlotNext)
        {
            FillRoundedRectAa(s, 346.0F, 373.0F, 58.0F, 16.0F, 2.0F,
                Rgba8{16U, 46U, 78U, 215U}, ps2_ice, 1.1F);
        }
        else if (data.hover.kind == PcPauseMenuHitKind::LoadoutToggleModify)
        {
            FillRoundedRectAa(s, 408.0F, 373.0F, 112.0F, 16.0F, 2.0F,
                Rgba8{16U, 46U, 78U, 215U}, ps2_ice, 1.1F);
        }
        const std::string_view tab2_footer = d.loadout_modify_subview
            ? "[ / ] TAB  Q/E: SLOT  R: SETUP"
            : "[ / ] TAB  Q/E: SLOT  R: MODIFY";
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, tab2_footer,
            rx, 377.0F, 8.2F, ps2_ice, true, {0U, 0U, 0U, 0U}, rw);
    }
    else
    {
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "[ / ] TAB    IPCA TACTICAL DOSSIER",
            rx, 377.0F, 8.4F, ps2_ice, true, {0U, 0U, 0U, 0U}, rw);
    }
}

inline void DrawPs2VanillaPauseMenu(const ipca_ui::Rgba8Surface s,
    const std::uint32_t width, const std::uint32_t height,
    const PcPauseMenuViewData& data) noexcept
{
    using namespace ipca_ui;
    const float fw = static_cast<float>(width);
    const float fh = static_cast<float>(height);

    // Translucent midnight black-teal IPCA PDA backdrop (manual_n17.jpg).
    ClearSurface(s, Rgba8{0U, 0U, 0U, 0U});
    vanilla_fnt_detail::DrawPs2PdaBackdropRgba8(
        s, 0, 0, static_cast<int>(width), static_cast<int>(height), 232U, false);

    const Rgba8 ps2_white{238U, 246U, 255U, 255U};
    const Rgba8 ps2_ice{148U, 214U, 252U, 255U};
    const Rgba8 ps2_silver{184U, 210U, 232U, 242U};
    const Rgba8 ps2_muted{128U, 162U, 192U, 232U};
    const Rgba8 ps2_dim{94U, 118U, 140U, 212U};
    const Rgba8 ps2_gold{248U, 214U, 96U, 255U};
    const Rgba8 ps2_green{92U, 218U, 148U, 255U};
    const Rgba8 ps2_glow{54U, 152U, 238U, 108U};
    const Rgba8 ps2_armor{54U, 154U, 238U, 255U};
    const Rgba8 ps2_life{206U, 26U, 34U, 255U};
    const Rgba8 ps2_hairline{122U, 160U, 194U, 118U};

    const auto measure_txt = [&](const std::string_view sv, const float h) noexcept {
        return MeasureVanillaBitmapTextWidth(data.vanilla_font, sv, h, 1.0F);
    };

    if (data.mode == PcPauseMenuMode::Main)
    {
        // 1. Top PDA bar: active level/sector left, "UP/DN NAVIGATE  ESC PREVIOUS" right, above y=37 rule.
        StackText top_left;
        if (!data.active_level_code.empty())
        {
            const std::string_view loc = MissionLocationLabel(data.active_level_code, data.active_title);
            top_left.Append(loc.empty() ? std::string_view{data.active_level_code} : loc);
        }
        else
        {
            top_left.Append("FIELD OPERATION");
        }
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, top_left.View(), 20.0F, 13.5F, 11.5F,
            ps2_white, true, ps2_glow, std::max(100.0F, fw * 0.50F));

        const std::string_view top_right = "UP/DN NAVIGATE   ESC PREVIOUS";
        const float tr_max_w = std::max(80.0F, fw * 0.44F);
        const float tr_w = std::min(tr_max_w, measure_txt(top_right, 8.6F));
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, top_right,
            std::max(20.0F, fw - 20.0F - tr_w), 16.0F, 8.6F, ps2_ice, true, {0U, 0U, 0U, 0U}, tr_max_w);

        if (fw > 28.0F && fh > 42.0F)
            vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, fw - 14.0F, 37.0F);

        // 2. Narrow unboxed left PDA column (x=16..186) + vertical metallic divider at x=188.
        if (fw > 200.0F && fh > 394.0F)
            vanilla_fnt_detail::DrawPs2MetallicVerticalRule(s, 188.0F, 42.0F, 392.0F);

        constexpr std::size_t kOptionCount = static_cast<std::size_t>(PcPauseMenuOption::Count);
        const std::size_t selected =
            data.selected_main_index < kOptionCount ? data.selected_main_index : (kOptionCount - 1U);

        for (std::size_t i = 0U; i < kOptionCount; ++i)
        {
            const auto opt = static_cast<PcPauseMenuOption>(i);
            const bool is_selected = (i == selected);
            const bool is_disabled = (opt == PcPauseMenuOption::Movies && !data.movies_available);
            const bool is_hovered = !is_selected && !is_disabled &&
                data.hover.kind == PcPauseMenuHitKind::MainOption && data.hover.index == i;

            StackText label;
            label.Append(VanillaMainOptionLabel(opt));
            if (is_disabled)
                label.Append(" [N/A]");

            const float row_h = is_selected ? 10.4F : 9.6F;
            const float row_y = 52.0F + static_cast<float>(i) * 36.5F;
            constexpr float kColCenter = 101.0F;
            constexpr float kMaxColTextW = 144.0F;
            const float raw_w = measure_txt(label.View(), row_h);
            const float eff_w = std::min(raw_w, kMaxColTextW);
            const float tx = std::max(26.0F, kColCenter - eff_w * 0.5F);

            if (is_selected)
            {
                vanilla_fnt_detail::DrawPs2SelectionBrackets(s, tx, row_y, eff_w, row_h);
            }
            else if (is_hovered)
            {
                FillRoundedRectAa(s, 20.0F, row_y - 5.0F, 162.0F, row_h + 10.0F, 2.0F,
                    Rgba8{14U, 42U, 72U, 155U}, Rgba8{120U, 194U, 248U, 195U}, 1.0F);
            }

            const Rgba8 col = is_selected
                ? Rgba8{248U, 252U, 255U, 255U}
                : (is_disabled ? ps2_dim : (is_hovered ? ps2_white : ps2_silver));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, label.View(), tx, row_y, row_h,
                col, true, is_selected ? ps2_glow : Rgba8{0U, 0U, 0U, 0U}, kMaxColTextW);
        }

        // Left column horizontal divider at y=354 with centered "PAUSED" at y=366.
        if (fw > 190.0F && fh > 384.0F)
        {
            vanilla_fnt_detail::DrawPs2MetallicRule(s, 18.0F, 182.0F, 354.0F);
            const float pw = std::min(156.0F, measure_txt("PAUSED", 11.5F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "PAUSED",
                100.0F - pw * 0.5F, 366.0F, 11.5F, ps2_ice, true, ps2_glow, 156.0F);
        }

        // 3. Open borderless right PDA pane (x=204..616, y=46..392).
        if (fw >= 440.0F && fh >= 394.0F)
        {
            constexpr float kRx = 204.0F;
            const float rx_end = std::min(616.0F, fw - 20.0F);
            const float rw = std::max(120.0F, rx_end - kRx);
            const PcPauseMissionDossier& d = data.dossier;
            const std::uint8_t active_tab = d.dossier_tab < 4U ? d.dossier_tab : 0U;

            if (d.available && active_tab != 0U)
            {
                DrawPs2VanillaPauseTabbedDossier(s, kRx, rx_end, data, active_tab);
            }
            else
            {
            if (d.available)
            {
                // Always-visible 4-tab bar on Tab 0 (y=46..62.5), matching PcPauseMenuHitAt 1:1.
                DrawPs2VanillaPauseTabStrip(
                    s, kRx, rx_end, data.vanilla_font, 0U, ps2_gold, ps2_muted, ps2_hairline, data.hover);
            }
            else
            {
                // Section A: CURRENT OBJECTIVES (standby header when dossier unavailable).
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "CURRENT OBJECTIVES", kRx, 48.0F, 10.0F,
                    ps2_ice, true, {0U, 0U, 0U, 0U}, rw);
                DrawLineAa(s, kRx, 62.5F, rx_end, 62.5F, 0.9F, ps2_hairline);
            }

            if (d.available)
            {
                const std::uint32_t st_total = d.stage_total > 0U
                    ? static_cast<std::uint32_t>(d.stage_total)
                    : (d.objectives_total > 0U ? d.objectives_total : 4U);
                const std::uint32_t st_idx = d.stage_index > 0U
                    ? std::min<std::uint32_t>(d.stage_index, st_total)
                    : (d.objectives_total > 0U
                            ? std::min<std::uint32_t>(d.objectives_completed + 1U, st_total)
                            : 1U);
                StackText stage_line;
                stage_line.Append("- STAGE ");
                stage_line.AppendU32(st_idx);
                stage_line.AppendChar('/');
                stage_line.AppendU32(st_total);
                if (!d.stage_label.empty())
                {
                    stage_line.Append(": ");
                    stage_line.Append(d.stage_label);
                }
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, stage_line.View(), kRx + 6.0F, 71.0F,
                    9.8F, ps2_white, true, {0U, 0U, 0U, 0U}, rw - 8.0F);

                // Compact metallic-framed objective progress bar + fraction.
                const bool obj_done =
                    d.objectives_total > 0U && d.objectives_completed >= d.objectives_total;
                const float obj_frac = d.objectives_total > 0U
                    ? std::clamp(static_cast<float>(d.objectives_completed) /
                                     static_cast<float>(d.objectives_total),
                          0.0F, 1.0F)
                    : 0.0F;
                StackText obj_lbl;
                obj_lbl.Append("PRIMARY OBJECTIVES: ");
                obj_lbl.AppendU32(d.objectives_completed);
                obj_lbl.Append(" / ");
                obj_lbl.AppendU32(d.objectives_total);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, obj_lbl.View(), kRx + 14.0F, 91.0F,
                    8.6F, obj_done ? ps2_green : ps2_silver, true, {0U, 0U, 0U, 0U}, rw - 16.0F);

                const float bar_w = std::min(220.0F, rw - 24.0F);
                FillRoundedRectAa(s, kRx + 14.0F, 106.5F, bar_w, 6.5F, 1.0F,
                    Rgba8{6U, 13U, 24U, 224U}, Rgba8{148U, 174U, 198U, 210U}, 0.9F);
                if (obj_frac > 0.005F)
                {
                    FillRoundedRectAa(s, kRx + 15.5F, 108.0F, (bar_w - 3.0F) * obj_frac, 3.5F, 0.5F,
                        obj_done ? ps2_green : ps2_armor);
                }

                StackText bonus_line;
                bonus_line.Append("BONUS OBJECTIVES: ");
                Rgba8 bonus_col = ps2_muted;
                if (d.bonus_total == 0U)
                {
                    bonus_line.Append("NONE");
                }
                else if (d.bonus_completed >= d.bonus_total)
                {
                    bonus_line.Append("COMPLETE (");
                    bonus_line.AppendU32(d.bonus_completed);
                    bonus_line.AppendChar('/');
                    bonus_line.AppendU32(d.bonus_total);
                    bonus_line.AppendChar(')');
                    bonus_col = ps2_gold;
                }
                else
                {
                    bonus_line.AppendU32(d.bonus_completed);
                    bonus_line.Append(" / ");
                    bonus_line.AppendU32(d.bonus_total);
                    bonus_col = ps2_ice;
                }
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, bonus_line.View(), kRx + 14.0F, 122.0F,
                    8.6F, bonus_col, true, {0U, 0U, 0U, 0U}, rw - 16.0F);

                if (!data.graphics_preset_label.empty())
                {
                    StackText prof;
                    prof.Append("DISPLAY PROFILE: ");
                    prof.Append(data.graphics_preset_label);
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, prof.View(), kRx + 14.0F, 141.0F,
                        8.2F, ps2_muted, true, {0U, 0U, 0U, 0U}, rw - 16.0F);
                }
            }
            else
            {
                StackText standby;
                standby.Append("- SECTOR: ");
                standby.Append(top_left.View());
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, standby.View(), kRx + 6.0F, 72.0F,
                    9.4F, ps2_white, true, {0U, 0U, 0U, 0U}, rw - 8.0F);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "- FIELD BRIEFING STANDBY",
                    kRx + 6.0F, 94.0F, 8.8F, ps2_silver, true, {0U, 0U, 0U, 0U}, rw - 8.0F);
                if (!data.graphics_preset_label.empty())
                {
                    StackText prof;
                    prof.Append("- DISPLAY PROFILE: ");
                    prof.Append(data.graphics_preset_label);
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, prof.View(), kRx + 6.0F, 116.0F,
                        8.5F, ps2_muted, true, {0U, 0U, 0U, 0U}, rw - 8.0F);
                }
            }

            // Section B: PARAMETERS
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "PARAMETERS", kRx, 174.0F, 10.0F,
                ps2_ice, true, {0U, 0U, 0U, 0U}, rw);
            DrawLineAa(s, kRx, 188.5F, rx_end, 188.5F, 0.9F, ps2_hairline);

            const float val_x = kRx + 106.0F;
            const float val_w = std::max(80.0F, rx_end - val_x);

            if (d.available)
            {
                // Row 1: Weapon + Ammo
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "WEAPON:", kRx + 8.0F, 198.0F, 8.6F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                StackText ammo_txt;
                ammo_txt.Append("AMMO ");
                ammo_txt.AppendU32(d.ammo_in_magazine);
                ammo_txt.AppendChar('/');
                ammo_txt.AppendU32(d.ammo_reserve);
                const float ammo_w = std::min(110.0F, measure_txt(ammo_txt.View(), 8.6F));
                const float ammo_x = std::max(val_x + 90.0F, rx_end - ammo_w);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, ammo_txt.View(), ammo_x, 198.0F, 8.6F,
                    d.ammo_in_magazine == 0U ? Rgba8{236U, 58U, 58U, 255U} : ps2_gold,
                    true, {0U, 0U, 0U, 0U}, rx_end - ammo_x);

                StackText wpn_txt;
                wpn_txt.Append(d.active_slot_label.empty()
                                   ? std::string_view{"PRIMARY"}
                                   : std::string_view{d.active_slot_label});
                wpn_txt.Append(" // ");
                wpn_txt.Append(d.weapon_class_label.empty()
                                   ? std::string_view{"STANDARD"}
                                   : std::string_view{d.weapon_class_label});
                if (d.weapon_curve_from_gun)
                    wpn_txt.Append(" [GUN]");
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, wpn_txt.View(), val_x, 198.0F, 8.6F,
                    ps2_white, true, {0U, 0U, 0U, 0U}, std::max(60.0F, ammo_x - val_x - 8.0F));

                // Row 2: Ballistics (RPM / DMG / RNG)
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "BALLISTICS:", kRx + 8.0F, 219.0F, 8.6F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                StackText bal_txt;
                bal_txt.Append("RPM ");
                if (d.weapon_rpm > 0U) bal_txt.AppendU32(d.weapon_rpm); else bal_txt.Append("--");
                bal_txt.Append("   DMG ");
                if (d.weapon_damage > 0U) bal_txt.AppendU32(d.weapon_damage); else bal_txt.Append("--");
                bal_txt.Append("   RNG ");
                if (d.weapon_range_m > 0U)
                {
                    bal_txt.AppendU32(d.weapon_range_m);
                    bal_txt.AppendChar('M');
                }
                else
                {
                    bal_txt.Append("--");
                }
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, bal_txt.View(), val_x, 219.0F, 8.6F,
                    ps2_silver, true, {0U, 0U, 0U, 0U}, val_w);

                // Row 3: Accuracy + Neutralized
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "ACCURACY:", kRx + 8.0F, 240.0F, 8.6F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                StackText combat_txt;
                if (d.shots_fired == 0U)
                {
                    combat_txt.Append("--% (0/0)");
                }
                else
                {
                    const std::uint64_t f64 = d.shots_fired;
                    const std::uint64_t h64 = d.shots_hit;
                    const std::uint64_t p64 = (h64 * 100ULL + f64 / 2ULL) / f64;
                    const std::uint32_t pct = p64 > 100ULL ? 100U : static_cast<std::uint32_t>(p64);
                    combat_txt.AppendU32(pct);
                    combat_txt.Append("% (");
                    combat_txt.AppendU32(d.shots_hit);
                    combat_txt.AppendChar('/');
                    combat_txt.AppendU32(d.shots_fired);
                    combat_txt.AppendChar(')');
                }
                combat_txt.Append("   HOSTILES ");
                combat_txt.AppendU32(d.npcs_neutralized);
                combat_txt.AppendChar('/');
                combat_txt.AppendU32(d.npcs_total);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, combat_txt.View(), val_x, 240.0F, 8.6F,
                    ps2_white, true, {0U, 0U, 0U, 0U}, val_w);

                // Row 4: Vitals (Armor + Life inline sleek metallic-framed gauges)
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "VITALS:", kRx + 8.0F, 264.0F, 8.6F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                const std::uint32_t armor_pct = std::min(d.armor_percent, 100U);
                const std::uint32_t health_pct = std::min(d.health_percent, 100U);
                const float half_w = std::max(72.0F, (val_w - 14.0F) * 0.5F);
                {
                    StackText albl;
                    albl.Append("ARMOR ");
                    albl.AppendU32(armor_pct);
                    albl.AppendChar('%');
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, albl.View(), val_x, 261.0F, 8.0F,
                        ps2_ice, true, {0U, 0U, 0U, 0U}, half_w);
                    FillRoundedRectAa(s, val_x, 272.5F, half_w, 6.0F, 1.0F,
                        Rgba8{6U, 13U, 24U, 224U}, Rgba8{152U, 176U, 198U, 215U}, 0.9F);
                    if (armor_pct > 0U)
                    {
                        FillRoundedRectAa(s, val_x + 1.5F, 274.0F,
                            (half_w - 3.0F) * (static_cast<float>(armor_pct) / 100.0F),
                            3.0F, 0.5F, ps2_armor);
                    }
                }
                {
                    const float lx = val_x + half_w + 14.0F;
                    StackText hlbl;
                    hlbl.Append("LIFE ");
                    hlbl.AppendU32(health_pct);
                    hlbl.AppendChar('%');
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, hlbl.View(), lx, 261.0F, 8.0F,
                        ps2_white, true, {0U, 0U, 0U, 0U}, half_w);
                    FillRoundedRectAa(s, lx, 272.5F, half_w, 6.0F, 1.0F,
                        Rgba8{6U, 13U, 24U, 224U}, Rgba8{152U, 176U, 198U, 215U}, 0.9F);
                    if (health_pct > 0U)
                    {
                        FillRoundedRectAa(s, lx + 1.5F, 274.0F,
                            (half_w - 3.0F) * (static_cast<float>(health_pct) / 100.0F),
                            3.0F, 0.5F, ps2_life);
                    }
                }

                // Row 5: Operative variants (safe clamping)
                const std::uint32_t var_count = std::max<std::uint32_t>(1U, d.agent_variant_count);
                const std::uint32_t body_var =
                    std::clamp<std::uint32_t>(d.agent_body_variant, 1U, var_count);
                const std::uint32_t head_var =
                    std::clamp<std::uint32_t>(d.agent_head_variant, 1U, var_count);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "OPERATIVE:", kRx + 8.0F, 293.0F, 8.6F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                StackText op_txt;
                op_txt.Append("BODY ");
                op_txt.AppendU32(body_var);
                op_txt.AppendChar('/');
                op_txt.AppendU32(var_count);
                op_txt.Append("   HEAD ");
                op_txt.AppendU32(head_var);
                op_txt.AppendChar('/');
                op_txt.AppendU32(var_count);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, op_txt.View(), val_x, 293.0F, 8.6F,
                    ps2_white, true, {0U, 0U, 0U, 0U}, val_w);

                // Row 6: Squad Link
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "SQUAD LINK:", kRx + 8.0F, 314.0F, 8.6F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                const bool coop_active = d.coop_is_host || d.coop_peer_count > 0U;
                bool any_peer_downed = false;
                StackText coop_txt;
                if (!coop_active)
                {
                    coop_txt.Append("SOLO");
                }
                else if (d.coop_is_host)
                {
                    coop_txt.Append("CO-OP HOST +");
                    coop_txt.AppendU32(d.coop_peer_count);
                }
                else
                {
                    coop_txt.Append("CO-OP PEER +");
                    coop_txt.AppendU32(d.coop_peer_count);
                }
                if (d.coop_peer_count > 0U)
                {
                    const std::size_t peer_n = std::min<std::size_t>(
                        d.coop_peer_count, d.coop_peer_health_percents.size());
                    coop_txt.Append(" [");
                    for (std::size_t pi = 0U; pi < peer_n; ++pi)
                    {
                        if (pi > 0U)
                            coop_txt.AppendChar(' ');
                        coop_txt.AppendChar('P');
                        coop_txt.AppendU32(static_cast<std::uint32_t>(pi + 2U));
                        coop_txt.AppendChar(':');
                        if (d.coop_peer_downed[pi])
                        {
                            coop_txt.Append("DOWN");
                            any_peer_downed = true;
                        }
                        else
                        {
                            coop_txt.AppendU32(
                                std::min<std::uint32_t>(d.coop_peer_health_percents[pi], 100U));
                            coop_txt.AppendChar('%');
                        }
                    }
                    coop_txt.AppendChar(']');
                }
                const Rgba8 coop_col = any_peer_downed
                    ? Rgba8{255U, 126U, 112U, 255U}
                    : (coop_active ? ps2_ice : ps2_silver);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, coop_txt.View(), val_x, 314.0F,
                    d.coop_peer_count > 0U ? 7.6F : 8.6F,
                    coop_col, true, {0U, 0U, 0U, 0U}, val_w);

                // Row 7: Persistent Agency Rank & Campaign Progression (when provided)
                if (!d.agency_rank_label.empty())
                {
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "RANK:", kRx + 8.0F, 333.0F, 8.4F,
                        ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, d.agency_rank_label,
                        val_x, 333.0F, 8.4F, ps2_gold, true, {0U, 0U, 0U, 0U}, val_w);
                }
                if (!d.campaign_progress_line.empty() || !d.best_time_label.empty())
                {
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "CAMPAIGN:", kRx + 8.0F, 350.0F, 8.4F,
                        ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                    StackText camp_txt;
                    if (!d.campaign_progress_line.empty())
                        camp_txt.Append(d.campaign_progress_line);
                    const bool has_best_already =
                        d.campaign_progress_line.find("BEST ") != std::string_view::npos;
                    if (!d.best_time_label.empty() && !has_best_already)
                    {
                        if (!d.campaign_progress_line.empty())
                            camp_txt.Append("  //  ");
                        camp_txt.Append("BEST ");
                        camp_txt.Append(d.best_time_label);
                    }
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, camp_txt.View(),
                        val_x, 350.5F, 7.2F, ps2_ice, true, {0U, 0U, 0U, 0U}, val_w);
                }
            }
            else
            {
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "OPERATIVE:", kRx + 8.0F, 200.0F, 8.8F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "FIELD DEPLOYED", val_x, 200.0F, 8.8F,
                    ps2_white, true, {0U, 0U, 0U, 0U}, val_w);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "SQUAD LINK:", kRx + 8.0F, 222.0F, 8.8F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "SOLO", val_x, 222.0F, 8.8F,
                    ps2_silver, true, {0U, 0U, 0U, 0U}, val_w);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "TERMINAL:", kRx + 8.0F, 244.0F, 8.8F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "IPCA PDA ONLINE", val_x, 244.0F, 8.8F,
                    ps2_ice, true, {0U, 0U, 0U, 0U}, val_w);
                if (!d.agency_rank_label.empty())
                {
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "RANK:", kRx + 8.0F, 266.0F, 8.6F,
                        ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, d.agency_rank_label,
                        val_x, 266.0F, 8.6F, ps2_gold, true, {0U, 0U, 0U, 0U}, val_w);
                }
                if (!d.campaign_progress_line.empty() || !d.best_time_label.empty())
                {
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "CAMPAIGN:", kRx + 8.0F, 288.0F, 8.6F,
                        ps2_muted, true, {0U, 0U, 0U, 0U}, 94.0F);
                    StackText camp_txt;
                    if (!d.campaign_progress_line.empty())
                        camp_txt.Append(d.campaign_progress_line);
                    const bool has_best_already =
                        d.campaign_progress_line.find("BEST ") != std::string_view::npos;
                    if (!d.best_time_label.empty() && !has_best_already)
                    {
                        if (!d.campaign_progress_line.empty())
                            camp_txt.Append("  //  ");
                        camp_txt.Append("BEST ");
                        camp_txt.Append(d.best_time_label);
                    }
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, camp_txt.View(),
                        val_x, 288.5F, 7.2F, ps2_ice, true, {0U, 0U, 0U, 0U}, val_w);
                }
            }

            // Bottom summary strip inside right pane at y=378 (manual_n17.jpg).
            DrawLineAa(s, kRx, 369.0F, rx_end, 369.0F, 0.9F, ps2_hairline);
            StackText summary;
            summary.Append("COMPLETED: ");
            summary.AppendU32(d.available ? d.objectives_completed : 0U);
            summary.Append(" / ");
            summary.AppendU32(d.available ? d.objectives_total : 0U);
            summary.Append("    TIME: ");
            const std::uint64_t total_sec = d.available ? (d.elapsed_ms / 1000ULL) : 0ULL;
            const std::uint64_t mins = total_sec / 60ULL;
            const std::uint32_t secs = static_cast<std::uint32_t>(total_sec % 60ULL);
            if (mins < 100ULL)
                summary.AppendTwoDigits(static_cast<std::uint32_t>(mins));
            else
                summary.AppendU32(mins > 9999ULL ? 9999U : static_cast<std::uint32_t>(mins));
            summary.AppendChar(':');
            summary.AppendTwoDigits(secs);
            summary.Append("    SOLO PAR: 12:00");
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, summary.View(), kRx, 377.0F, 8.6F,
                ps2_white, true, {0U, 0U, 0U, 0U}, rw);
            }
        }

        // 4. Bottom PDA footer bar keeping [TAB] UI: VANILLA / UI: CUSTOM cleanly inside [370..606) x [398..426).
        if (height >= 428U)
        {
            if (fw > 28.0F)
                vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, fw - 14.0F, 395.0F);

            DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
                "[UP/DN] SELECT   [ENTER] CONFIRM   [P/ESC] RESUME",
                22.0F, 408.0F, 8.4F, ps2_silver, true, {0U, 0U, 0U, 0U}, 340.0F);

            // Right-side [TAB] UI style indicator strictly inside [370..606) x [398..426).
            const std::string_view tab_txt =
                data.vanilla_style ? "[TAB] UI: VANILLA" : "[TAB] UI: CUSTOM";
            const float tab_w = std::min(198.0F, measure_txt(tab_txt, 8.8F));
            const float pill_w = std::min(220.0F, tab_w + 18.0F);
            const float pill_x = std::clamp(604.0F - pill_w, 372.0F, 604.0F - pill_w);
            const bool tab_hovered = data.hover.kind == PcPauseMenuHitKind::ToggleUiStyle;
            FillRoundedRectAa(s, pill_x, 403.5F, pill_w, 17.5F, 1.5F,
                tab_hovered ? Rgba8{22U, 62U, 102U, 242U} : Rgba8{12U, 34U, 56U, 224U},
                tab_hovered ? ps2_ice : Rgba8{104U, 188U, 244U, 232U},
                tab_hovered ? 1.4F : 1.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, tab_txt,
                pill_x + 9.0F, 407.8F, 8.8F, ps2_gold, false, {0U, 0U, 0U, 0U}, pill_w - 16.0F);
        }
        return;
    }

    // MissionSelect mode in authentic 2004 PS2 IPCA PDA style.
    StackText ms_title;
    ms_title.Append("MISSION SELECT (");
    ms_title.AppendU32(static_cast<std::uint32_t>(data.missions.size()));
    ms_title.AppendChar(')');
    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, ms_title.View(), 20.0F, 13.5F, 11.5F,
        ps2_white, true, ps2_glow, std::max(100.0F, fw * 0.50F));

    StackText ms_right;
    ms_right.Append("ACTIVE: ");
    ms_right.Append(data.active_level_code.empty()
                        ? std::string_view{"NONE"}
                        : std::string_view{data.active_level_code});
    const float mr_max_w = std::max(80.0F, fw * 0.44F);
    const float mr_w = std::min(mr_max_w, measure_txt(ms_right.View(), 8.8F));
    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, ms_right.View(),
        std::max(20.0F, fw - 20.0F - mr_w), 16.0F, 8.8F, ps2_ice, true, {0U, 0U, 0U, 0U}, mr_max_w);

    if (fw > 28.0F && fh > 42.0F)
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, fw - 14.0F, 37.0F);

    const float list_x = 30.0F;
    const float list_w = fw > 68.0F ? (fw - 68.0F) : fw;
    if (data.missions.empty())
    {
        const float nw = std::min(list_w, measure_txt("NO MISSIONS AVAILABLE", 12.0F));
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "NO MISSIONS AVAILABLE",
            (fw - nw) * 0.5F, 198.0F, 12.0F, ps2_muted, true, {0U, 0U, 0U, 0U}, list_w);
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
        const float row_w = needs_scroll && list_w > 18.0F ? (list_w - 14.0F) : list_w;

        for (std::size_t row = 0U; row < visible; ++row)
        {
            const std::size_t idx = window_start + row;
            const PcPauseMissionEntry& entry = data.missions[idx];
            const bool is_selected = (idx == selected);
            const bool is_hovered = !is_selected &&
                data.hover.kind == PcPauseMenuHitKind::MissionRow && data.hover.index == idx;
            const bool is_active =
                !data.active_level_code.empty() && entry.code == data.active_level_code;
            const float row_y = 54.0F + static_cast<float>(row) * 33.0F;
            const float text_h = is_selected ? 10.8F : 10.0F;

            StackText line;
            line.AppendTwoDigits(static_cast<std::uint32_t>(idx + 1U));
            line.Append(". ");
            const std::string_view code_sv =
                entry.code.empty() ? std::string_view{"LEVEL"} : std::string_view{entry.code};
            const std::string_view loc_sv = MissionLocationLabel(code_sv, entry.title);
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

            if (is_selected)
            {
                vanilla_fnt_detail::DrawPs2SelectionBrackets(
                    s, list_x + 4.0F, row_y, std::max(80.0F, row_w - 8.0F), text_h);
            }
            else if (is_hovered)
            {
                FillRoundedRectAa(s, list_x, row_y - 4.0F, row_w, 24.0F, 2.0F,
                    Rgba8{14U, 42U, 72U, 155U}, Rgba8{120U, 194U, 248U, 195U}, 1.0F);
            }
            else
            {
                DrawLineAa(s, list_x, row_y + 21.0F, list_x + row_w, row_y + 21.0F, 0.7F,
                    Rgba8{72U, 114U, 152U, 52U});
            }

            const Rgba8 main_col = is_selected
                ? Rgba8{248U, 252U, 255U, 255U}
                : (is_hovered ? ps2_white
                              : (is_active ? ps2_ice : (entry.completed ? ps2_green : ps2_silver)));
            const Rgba8 tag_col = is_selected
                ? ps2_gold
                : (is_active ? ps2_gold : (entry.completed ? ps2_green : ps2_muted));
            const float tag_w = std::min(165.0F, measure_txt(tag.View(), 9.0F));
            const float tag_x = std::max(list_x + 140.0F, list_x + row_w - 8.0F - tag_w);

            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, line.View(), list_x + 10.0F, row_y,
                text_h, main_col, true, is_selected ? ps2_glow : Rgba8{0U, 0U, 0U, 0U},
                std::max(60.0F, tag_x - (list_x + 18.0F)));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, tag.View(), tag_x, row_y + 0.8F,
                9.0F, tag_col, true, {0U, 0U, 0U, 0U}, tag_w + 4.0F);
        }

        if (needs_scroll && width > 40U)
        {
            const float track_x = list_x + row_w + 8.0F;
            constexpr float kTrackY = 52.0F;
            constexpr float kTrackH = 326.0F;
            FillRoundedRectAa(s, track_x, kTrackY, 5.0F, kTrackH, 1.5F,
                Rgba8{6U, 15U, 28U, 210U}, Rgba8{120U, 158U, 192U, 180U}, 0.9F);
            const float thumb_h = std::max(24.0F,
                kTrackH * static_cast<float>(kVisibleMissionRows) / static_cast<float>(total));
            const std::size_t max_start = total - kVisibleMissionRows;
            const float thumb_travel = std::max(0.0F, kTrackH - thumb_h);
            const float thumb_y = kTrackY +
                thumb_travel * (static_cast<float>(window_start) / static_cast<float>(max_start));
            FillRoundedRectAa(s, track_x + 1.0F, thumb_y, 3.0F, thumb_h, 1.0F, ps2_ice);
        }
    }

    if (height >= 428U)
    {
        if (fw > 28.0F)
            vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, fw - 14.0F, 395.0F);
        const std::string_view prompt = "[UP/DN] SELECT    [ENTER] DEPLOY    [ESC] BACK";
        const float pw = std::min(std::max(120.0F, fw - 40.0F), measure_txt(prompt, 8.8F));
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, prompt,
            (fw - pw) * 0.5F, 408.5F, 8.8F, ps2_ice, true, {0U, 0U, 0U, 0U},
            std::max(120.0F, fw - 40.0F));
    }
}

inline void DrawPauseMissionDossier(const ipca_ui::Rgba8Surface s,
    const float dx, const float dy, const float dw, const float dh,
    const PcPauseMissionDossier& dossier, const bool high_contrast,
    const bool vanilla_mode = false,
    const VanillaBitmapFontView& vanilla_font = {},
    const std::string_view active_level_code = {},
    const PcPauseMenuHitResult hover = {},
    const std::string_view active_title = {}) noexcept
{
    (void)vanilla_mode;
    (void)vanilla_font;
    using namespace ipca_ui;
    const IpcaPalette p = IpcaPalette::Make(high_contrast);

    const Rgba8 dossier_bg = high_contrast
        ? Rgba8{0U, 0U, 0U, 250U}
        : Rgba8{10U, 21U, 38U, 224U};
    const Rgba8 tile_bg = high_contrast
        ? Rgba8{12U, 12U, 12U, 250U}
        : Rgba8{14U, 29U, 50U, 212U};
    const Rgba8 track_col = high_contrast
        ? Rgba8{20U, 20U, 20U, 240U}
        : Rgba8{8U, 17U, 31U, 215U};
    const Rgba8 accent_line = p.electric_blue;
    const Rgba8 border_col = p.border;
    const Rgba8 div_col = high_contrast ? WithAlpha(p.border, 190U) : WithAlpha(border_col, 145U);
    const Rgba8 eyebrow_col = high_contrast ? p.gold : p.muted;
    const Rgba8 primary_ink = p.ink;
    const Rgba8 gold_col = p.gold;
    const Rgba8 accent_fg = p.cyan_bright;
    const Rgba8 armor_col = p.armor_blue;
    const Rgba8 health_col = p.health_crimson;

    FillRoundedRectAa(s, dx, dy, dw, dh, 4.0F, dossier_bg, WithAlpha(p.electric_blue, 190U), 1.2F);
    DrawIpcaScanlines(s, static_cast<int>(dx + 2.0F), static_cast<int>(dy + 2.0F),
        static_cast<int>(dw - 4.0F), static_cast<int>(dh - 4.0F), high_contrast, 3, 14U);
    DrawIpcaCornerBrackets(s, dx + 2.0F, dy + 2.0F, dw - 4.0F, dh - 4.0F, 10.0F,
        p.cyan_bright, WithAlpha(p.electric_glow, 110U), 1.6F, 1.8F);

    const float ix = dx + 14.0F;
    const float ir = dx + dw - 14.0F;
    const float iw = ir - ix;

    const std::uint8_t active_tab = dossier.dossier_tab < 4U ? dossier.dossier_tab : 0U;

    // Always-visible crisp 4-tab header strip (1:OBJ, 2:BRIEF, 3:LOADOUT, 4:AGENCY)
    // across Tabs 0..3, matching PcPauseMenuHitAt 1:1.
    {
        constexpr std::array<std::string_view, 4U> kTabLabels{
            "1:OBJ", "2:BRIEF", "3:LOADOUT", "4:AGENCY"};
        constexpr float kTabGap = 4.0F;
        const float tab_strip_x = dx + 6.0F;
        const float tab_strip_w = dw - 12.0F;
        const float tab_w = (tab_strip_w - kTabGap * 3.0F) * 0.25F;
        for (std::size_t ti = 0U; ti < kTabLabels.size(); ++ti)
        {
            const float tx = tab_strip_x + static_cast<float>(ti) * (tab_w + kTabGap);
            const bool is_active = (static_cast<std::uint8_t>(ti) == active_tab);
            const bool is_hovered = !is_active &&
                hover.kind == PcPauseMenuHitKind::DossierTab && hover.index == ti;
            const Rgba8 tab_fill = is_active
                ? (high_contrast ? Rgba8{255U, 255U, 0U, 255U} : Rgba8{20U, 54U, 92U, 240U})
                : (is_hovered ? p.row_hover
                              : (high_contrast ? Rgba8{12U, 12U, 12U, 250U}
                                               : Rgba8{10U, 22U, 40U, 212U}));
            const Rgba8 tab_bd = is_active
                ? (high_contrast ? Rgba8{255U, 255U, 255U, 255U} : accent_fg)
                : (is_hovered ? (high_contrast ? gold_col : accent_fg) : WithAlpha(border_col, 155U));
            const Rgba8 tab_fg = is_active
                ? (high_contrast ? Rgba8{0U, 0U, 0U, 255U} : gold_col)
                : (is_hovered ? (high_contrast ? gold_col : primary_ink)
                              : (high_contrast ? primary_ink : p.muted));
            FillRoundedRectAa(s, tx, dy + 4.5F, tab_w, 19.0F, 2.5F, tab_fill, tab_bd,
                is_hovered ? 1.3F : 1.0F);
            DrawIpcaTextFitted(s, kTabLabels[ti], tx + 4.5F, dy + 10.2F, 7.2F, tab_fg,
                tab_w - 9.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 5.4F);
        }
        DrawLineAa(s, ix, dy + 26.5F, ir, dy + 26.5F, 1.0F, WithAlpha(p.electric_blue, 160U));
    }

    if (active_tab != 0U)
    {

        if (active_tab == 1U)
        {
            // Tab 1: BRIEFING
            const std::string_view code = active_level_code.empty()
                ? std::string_view{"MISSION"}
                : active_level_code;
            const std::string_view loc = MissionLocationLabel(code, active_title);
            DrawIpcaTextFitted(s, "01 // MISSION BRIEFING", ix, dy + 32.0F, 7.2F, eyebrow_col,
                iw - 82.0F, 0.14F, false, {0U, 0U, 0U, 0U}, 5.6F);
            const float cw = std::min(78.0F, MeasureIpcaTextWidth(code, 7.4F, 0.12F));
            DrawIpcaTextFitted(s, code, ir - cw, dy + 32.0F, 7.4F, accent_fg, 78.0F, 0.12F, false,
                {0U, 0U, 0U, 0U}, 5.6F);

            FillRoundedRectAa(s, ix, dy + 45.0F, iw, 44.0F, 3.0F, tile_bg,
                WithAlpha(border_col, 160U), 1.0F);
            DrawIpcaTextFitted(s, loc.empty() ? code : loc, ix + 8.0F, dy + 51.0F, 9.8F, gold_col,
                iw - 16.0F, 0.12F, true, WithAlpha(accent_line, 55U), 6.8F);

            const std::uint32_t st_total = dossier.stage_total > 0U
                ? static_cast<std::uint32_t>(dossier.stage_total)
                : (dossier.objectives_total > 0U ? dossier.objectives_total : 4U);
            const std::uint32_t st_idx = dossier.stage_index > 0U
                ? std::min<std::uint32_t>(dossier.stage_index, st_total)
                : (dossier.objectives_total > 0U
                        ? std::min<std::uint32_t>(dossier.objectives_completed + 1U, st_total)
                        : 1U);
            StackText stage_line;
            stage_line.Append("STAGE ");
            stage_line.AppendU32(st_idx);
            stage_line.AppendChar('/');
            stage_line.AppendU32(st_total);
            if (!dossier.stage_label.empty())
            {
                stage_line.Append(": ");
                stage_line.Append(dossier.stage_label);
            }
            DrawIpcaTextFitted(s, stage_line.View(), ix + 8.0F, dy + 70.0F, 8.2F, primary_ink,
                iw - 16.0F, 0.11F, false, {0U, 0U, 0U, 0U}, 6.0F);

            // Primary + Bonus progress bar block.
            const bool obj_done = dossier.objectives_total > 0U &&
                dossier.objectives_completed >= dossier.objectives_total;
            const float obj_frac = dossier.objectives_total > 0U
                ? std::clamp(static_cast<float>(dossier.objectives_completed) /
                                 static_cast<float>(dossier.objectives_total),
                      0.0F, 1.0F)
                : 0.0F;
            StackText obj_txt;
            obj_txt.Append("OBJ ");
            obj_txt.AppendU32(dossier.objectives_completed);
            obj_txt.AppendChar('/');
            obj_txt.AppendU32(dossier.objectives_total);
            obj_txt.Append("   BONUS ");
            obj_txt.AppendU32(dossier.bonus_completed);
            obj_txt.AppendChar('/');
            obj_txt.AppendU32(dossier.bonus_total);
            DrawIpcaTextFitted(s, obj_txt.View(), ix, dy + 97.0F, 7.8F,
                obj_done ? p.green_ok : primary_ink, iw, 0.11F, false, {0U, 0U, 0U, 0U}, 5.8F);
            FillRoundedRectAa(s, ix, dy + 111.0F, iw, 9.0F, 2.0F, track_col,
                WithAlpha(accent_line, 180U), 1.0F);
            const float inner_w = (iw - 3.0F) * obj_frac;
            if (inner_w > 1.0F)
            {
                FillRoundedRectAa(s, ix + 1.5F, dy + 112.5F, inner_w, 6.0F, 1.5F,
                    obj_done ? p.green_ok : accent_fg);
            }

            DrawLineAa(s, ix, dy + 128.0F, ir, dy + 128.0F, 1.0F, div_col);
            DrawIpcaTextFitted(s, "FAILED OBJECTIVES", ix, dy + 135.0F, 7.2F, eyebrow_col,
                iw, 0.14F, false, {0U, 0U, 0U, 0U}, 5.8F);

            if (dossier.failed_objectives.empty())
            {
                FillRoundedRectAa(s, ix, dy + 149.0F, iw, 26.0F, 3.0F,
                    high_contrast ? Rgba8{20U, 20U, 0U, 250U} : Rgba8{12U, 42U, 36U, 220U},
                    WithAlpha(p.green_ok, 210U), 1.0F);
                DrawIpcaTextFitted(s, "NONE FAILED", ix + 10.0F, dy + 157.5F, 8.6F,
                    high_contrast ? gold_col : p.green_ok, iw - 20.0F, 0.12F, false,
                    {0U, 0U, 0U, 0U}, 6.2F);
            }
            else
            {
                const std::size_t fail_n =
                    std::min<std::size_t>(dossier.failed_objectives.size(), 6U);
                for (std::size_t fi = 0U; fi < fail_n; ++fi)
                {
                    const float ry = dy + 148.0F + static_cast<float>(fi) * 23.0F;
                    FillRoundedRectAa(s, ix, ry, iw, 19.5F, 2.5F,
                        high_contrast ? Rgba8{24U, 8U, 8U, 250U} : Rgba8{48U, 16U, 22U, 216U},
                        WithAlpha(p.danger_red, 200U), 0.9F);
                    StackText fl;
                    fl.Append("- ");
                    fl.Append(dossier.failed_objectives[fi]);
                    DrawIpcaTextFitted(s, fl.View(), ix + 7.0F, ry + 5.5F, 7.8F,
                        high_contrast ? Rgba8{255U, 128U, 128U, 255U}
                                      : Rgba8{255U, 168U, 158U, 255U},
                        iw - 14.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 5.6F);
                }
            }
        }
        else if (active_tab == 2U)
        {
            // Tab 2: LOADOUT (EQSETUP / EQMODIFY + read-only Q/E slot preview)
            float badge_right = ir;
            if (dossier.weapon_curve_from_gun)
            {
                const float gw = MeasureIpcaTextWidth(".GUN", 7.2F, 0.12F);
                const float pw = gw + 12.0F;
                FillRoundedRectAa(s, badge_right - pw, dy + 29.5F, pw, 14.0F, 2.5F,
                    high_contrast ? Rgba8{20U, 20U, 0U, 250U} : Rgba8{14U, 46U, 72U, 228U},
                    accent_fg, 1.0F);
                DrawIpcaTextFitted(s, ".GUN", badge_right - pw + 6.0F, dy + 32.8F, 7.2F, gold_col,
                    gw + 2.0F, 0.12F, false, {0U, 0U, 0U, 0U}, 5.6F);
                badge_right -= pw + 5.0F;
            }
            if (dossier.is_slot_preview)
            {
                const float prw = MeasureIpcaTextWidth("[PREVIEW]", 6.8F, 0.11F);
                const float ppw = prw + 10.0F;
                FillRoundedRectAa(s, badge_right - ppw, dy + 29.5F, ppw, 14.0F, 2.5F,
                    high_contrast ? Rgba8{255U, 255U, 0U, 255U} : Rgba8{54U, 40U, 10U, 236U},
                    high_contrast ? primary_ink : gold_col, 1.0F);
                DrawIpcaTextFitted(s, "[PREVIEW]", badge_right - ppw + 5.0F, dy + 33.0F, 6.8F,
                    high_contrast ? Rgba8{0U, 0U, 0U, 255U} : gold_col, prw + 2.0F, 0.11F, false,
                    {0U, 0U, 0U, 0U}, 5.2F);
                badge_right -= ppw + 5.0F;
            }
            DrawIpcaTextFitted(s,
                dossier.loadout_modify_subview ? "02 // LOADOUT MODIFY" : "02 // TACTICAL LOADOUT",
                ix, dy + 32.0F, 7.2F, eyebrow_col, std::max(80.0F, badge_right - ix - 2.0F),
                0.14F, false, {0U, 0U, 0U, 0U}, 5.6F);

            FillRoundedRectAa(s, ix, dy + 47.0F, iw, 34.0F, 3.0F, tile_bg,
                WithAlpha(border_col, 160U), 1.0F);
            StackText wpn_txt;
            wpn_txt.Append(dossier.active_slot_label.empty()
                               ? std::string_view{"PRIMARY"}
                               : std::string_view{dossier.active_slot_label});
            wpn_txt.Append(" / ");
            wpn_txt.Append(dossier.weapon_class_label.empty()
                               ? std::string_view{"STANDARD"}
                               : std::string_view{dossier.weapon_class_label});
            StackText ammo_txt;
            ammo_txt.Append("AMMO ");
            ammo_txt.AppendU32(dossier.ammo_in_magazine);
            ammo_txt.AppendChar('/');
            ammo_txt.AppendU32(dossier.ammo_reserve);
            const float ammo_w = std::min(108.0F, MeasureIpcaTextWidth(ammo_txt.View(), 8.4F, 0.10F));
            const Rgba8 ammo_col = dossier.ammo_in_magazine == 0U
                ? p.danger_red
                : (dossier.ammo_in_magazine <= 3U ? p.amber_warn : gold_col);
            DrawIpcaTextFitted(s, wpn_txt.View(), ix + 8.0F, dy + 58.0F, 9.2F, primary_ink,
                std::max(80.0F, iw - ammo_w - 22.0F), 0.11F, true, {0U, 0U, 0U, 0U}, 6.4F);
            DrawIpcaTextFitted(s, ammo_txt.View(), ir - ammo_w - 8.0F, dy + 59.0F, 8.4F, ammo_col,
                ammo_w + 4.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 6.0F);

            // 2x2 Ballistics grid: EQSETUP (RPM/DMG/RANGE/RELOAD) or EQMODIFY (BARREL/SPREAD/RELOAD/CURVE).
            const float cell_w = (iw - 8.0F) * 0.5F;
            constexpr float kCellH = 38.0F;
            const auto draw_stat = [&](const float cx, const float cy,
                                       const std::string_view lbl, const std::string_view val,
                                       const Rgba8 vcol) {
                FillRoundedRectAa(s, cx, cy, cell_w, kCellH, 3.0F, tile_bg,
                    WithAlpha(border_col, 155U), 1.0F);
                DrawIpcaTextFitted(s, lbl, cx + 8.0F, cy + 5.5F, 6.8F, p.muted,
                    cell_w - 16.0F, 0.12F, false, {0U, 0U, 0U, 0U}, 5.5F);
                DrawIpcaTextFitted(s, val, cx + 8.0F, cy + 19.0F, 10.2F, vcol,
                    cell_w - 16.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 6.2F);
            };

            if (dossier.loadout_modify_subview)
            {
                StackText spread_txt;
                AppendSpreadDegreesText(spread_txt, ResolveLoadoutSpreadDegrees(dossier));
                StackText rel_txt;
                AppendReloadDurationText(rel_txt, dossier.weapon_reload_ms);
                const std::string_view curve_lbl =
                    dossier.weapon_curve_from_gun ? "RETAIL .GUN" : "DEFAULT";

                draw_stat(ix, dy + 89.0F, "BARREL", ResolveLoadoutBarrelLabel(dossier), accent_fg);
                draw_stat(ix + cell_w + 8.0F, dy + 89.0F, "SPREAD", spread_txt.View(), primary_ink);
                draw_stat(ix, dy + 134.0F, "RELOAD", rel_txt.View(), gold_col);
                draw_stat(ix + cell_w + 8.0F, dy + 134.0F, "CURVE SOURCE", curve_lbl,
                    dossier.weapon_curve_from_gun ? gold_col : (high_contrast ? primary_ink : p.muted));

                FillRoundedRectAa(s, ix, dy + 178.0F, iw, 22.0F, 3.0F, tile_bg,
                    WithAlpha(border_col, 150U), 1.0F);
                StackText base_ballistics;
                base_ballistics.Append("RPM ");
                if (dossier.weapon_rpm > 0U) base_ballistics.AppendU32(dossier.weapon_rpm);
                else base_ballistics.Append("--");
                base_ballistics.Append("  //  DMG ");
                if (dossier.weapon_damage > 0U) base_ballistics.AppendU32(dossier.weapon_damage);
                else base_ballistics.Append("--");
                base_ballistics.Append("  //  RNG ");
                if (dossier.weapon_range_m > 0U)
                {
                    base_ballistics.AppendU32(dossier.weapon_range_m);
                    base_ballistics.AppendChar('M');
                }
                else
                {
                    base_ballistics.Append("--");
                }
                DrawIpcaTextFitted(s, base_ballistics.View(), ix + 8.0F, dy + 185.0F, 7.8F,
                    primary_ink, iw - 16.0F, 0.11F, false, {0U, 0U, 0U, 0U}, 5.6F);

                DrawLineAa(s, ix, dy + 206.0F, ir, dy + 206.0F, 1.0F, div_col);
                DrawIpcaTextFitted(s, "OPERATIVE APPEARANCE & VITALS", ix, dy + 212.0F, 7.0F,
                    eyebrow_col, iw, 0.14F, false, {0U, 0U, 0U, 0U}, 5.6F);

                const std::uint32_t var_count = std::max<std::uint32_t>(1U, dossier.agent_variant_count);
                const std::uint32_t body_var =
                    std::clamp<std::uint32_t>(dossier.agent_body_variant, 1U, var_count);
                const std::uint32_t head_var =
                    std::clamp<std::uint32_t>(dossier.agent_head_variant, 1U, var_count);
                FillRoundedRectAa(s, ix, dy + 224.0F, iw, 22.0F, 3.0F, tile_bg,
                    WithAlpha(border_col, 155U), 1.0F);
                StackText op_txt;
                op_txt.Append("BODY ");
                op_txt.AppendU32(body_var);
                op_txt.AppendChar('/');
                op_txt.AppendU32(var_count);
                op_txt.Append("  //  HEAD ");
                op_txt.AppendU32(head_var);
                op_txt.AppendChar('/');
                op_txt.AppendU32(var_count);
                DrawIpcaTextFitted(s, op_txt.View(), ix + 8.0F, dy + 231.0F, 8.2F, primary_ink,
                    iw - 16.0F, 0.12F, false, {0U, 0U, 0U, 0U}, 5.8F);

                const std::uint32_t armor_pct = std::min(dossier.armor_percent, 100U);
                const std::uint32_t health_pct = std::min(dossier.health_percent, 100U);
                const float half_w = (iw - 8.0F) * 0.5F;
                StackText av;
                av.Append("ARMOR ");
                av.AppendU32(armor_pct);
                av.AppendChar('%');
                StackText hv;
                hv.Append("HEALTH ");
                hv.AppendU32(health_pct);
                hv.AppendChar('%');
                DrawIpcaTextFitted(s, av.View(), ix, dy + 253.0F, 7.2F, armor_col, half_w, 0.11F,
                    false, {0U, 0U, 0U, 0U}, 5.6F);
                DrawAngledParallelogramBarAa(s, ix, dy + 264.0F, half_w - 8.0F, 8.5F, 5.0F,
                    static_cast<float>(armor_pct) / 100.0F, armor_col, track_col,
                    WithAlpha(accent_line, 195U));
                DrawIpcaTextFitted(s, hv.View(), ix + half_w + 8.0F, dy + 253.0F, 7.2F, health_col,
                    half_w, 0.11F, false, {0U, 0U, 0U, 0U}, 5.6F);
                DrawAngledParallelogramBarAa(s, ix + half_w + 8.0F, dy + 264.0F, half_w - 8.0F, 8.5F,
                    5.0F, static_cast<float>(health_pct) / 100.0F, health_col, track_col,
                    WithAlpha(accent_line, 195U));
            }
            else
            {
                StackText rpm_txt;
                if (dossier.weapon_rpm > 0U) rpm_txt.AppendU32(dossier.weapon_rpm); else rpm_txt.Append("--");
                StackText dmg_txt;
                if (dossier.weapon_damage > 0U) dmg_txt.AppendU32(dossier.weapon_damage); else dmg_txt.Append("--");
                StackText rng_txt;
                if (dossier.weapon_range_m > 0U)
                {
                    rng_txt.AppendU32(dossier.weapon_range_m);
                    rng_txt.AppendChar('M');
                }
                else
                {
                    rng_txt.Append("--");
                }
                StackText rel_txt;
                rel_txt.Append("RELOAD: ");
                AppendReloadDurationText(rel_txt, dossier.weapon_reload_ms);

                draw_stat(ix, dy + 89.0F, "FIRE RATE (RPM)", rpm_txt.View(), accent_fg);
                draw_stat(ix + cell_w + 8.0F, dy + 89.0F, "BASE DAMAGE", dmg_txt.View(), primary_ink);
                draw_stat(ix, dy + 134.0F, "EFFECTIVE RANGE", rng_txt.View(), primary_ink);
                draw_stat(ix + cell_w + 8.0F, dy + 134.0F, "RELOAD CURVE", rel_txt.View(), gold_col);

                DrawLineAa(s, ix, dy + 181.0F, ir, dy + 181.0F, 1.0F, div_col);
                DrawIpcaTextFitted(s, "OPERATIVE APPEARANCE & VITALS", ix, dy + 188.0F, 7.2F,
                    eyebrow_col, iw, 0.14F, false, {0U, 0U, 0U, 0U}, 5.8F);

                const std::uint32_t var_count = std::max<std::uint32_t>(1U, dossier.agent_variant_count);
                const std::uint32_t body_var =
                    std::clamp<std::uint32_t>(dossier.agent_body_variant, 1U, var_count);
                const std::uint32_t head_var =
                    std::clamp<std::uint32_t>(dossier.agent_head_variant, 1U, var_count);
                FillRoundedRectAa(s, ix, dy + 202.0F, iw, 26.0F, 3.0F, tile_bg,
                    WithAlpha(border_col, 155U), 1.0F);
                StackText op_txt;
                op_txt.Append("BODY ");
                op_txt.AppendU32(body_var);
                op_txt.AppendChar('/');
                op_txt.AppendU32(var_count);
                op_txt.Append("  //  HEAD ");
                op_txt.AppendU32(head_var);
                op_txt.AppendChar('/');
                op_txt.AppendU32(var_count);
                DrawIpcaTextFitted(s, op_txt.View(), ix + 8.0F, dy + 210.5F, 8.6F, primary_ink,
                    iw - 16.0F, 0.12F, false, {0U, 0U, 0U, 0U}, 6.2F);

                const std::uint32_t armor_pct = std::min(dossier.armor_percent, 100U);
                const std::uint32_t health_pct = std::min(dossier.health_percent, 100U);
                const float half_w = (iw - 8.0F) * 0.5F;
                StackText av;
                av.Append("ARMOR ");
                av.AppendU32(armor_pct);
                av.AppendChar('%');
                StackText hv;
                hv.Append("HEALTH ");
                hv.AppendU32(health_pct);
                hv.AppendChar('%');
                DrawIpcaTextFitted(s, av.View(), ix, dy + 238.0F, 7.4F, armor_col, half_w, 0.11F,
                    false, {0U, 0U, 0U, 0U}, 5.8F);
                DrawAngledParallelogramBarAa(s, ix, dy + 250.0F, half_w - 8.0F, 9.0F, 5.0F,
                    static_cast<float>(armor_pct) / 100.0F, armor_col, track_col,
                    WithAlpha(accent_line, 195U));
                DrawIpcaTextFitted(s, hv.View(), ix + half_w + 8.0F, dy + 238.0F, 7.4F, health_col,
                    half_w, 0.11F, false, {0U, 0U, 0U, 0U}, 5.8F);
                DrawAngledParallelogramBarAa(s, ix + half_w + 8.0F, dy + 250.0F, half_w - 8.0F, 9.0F,
                    5.0F, static_cast<float>(health_pct) / 100.0F, health_col, track_col,
                    WithAlpha(accent_line, 195U));
            }
        }
        else
        {
            // Tab 3: AGENCY
            DrawIpcaTextFitted(s, "03 // AGENCY RECORD", ix, dy + 32.0F, 7.2F, eyebrow_col,
                iw, 0.14F, false, {0U, 0U, 0U, 0U}, 5.6F);

            FillRoundedRectAa(s, ix, dy + 45.0F, iw, 52.0F, 3.0F, tile_bg,
                WithAlpha(border_col, 165U), 1.0F);
            DrawIpcaTextFitted(s,
                dossier.agency_rank_label.empty()
                    ? std::string_view{"FIELD OPERATIVE"}
                    : dossier.agency_rank_label,
                ix + 8.0F, dy + 52.0F, 10.2F, gold_col, iw - 16.0F, 0.12F, true,
                WithAlpha(accent_line, 55U), 6.8F);

            StackText camp_line;
            camp_line.Append(dossier.campaign_progress_line.empty()
                                 ? std::string_view{"CAMPAIGN 0/18"}
                                 : dossier.campaign_progress_line);
            const bool has_best_already =
                dossier.campaign_progress_line.find("BEST ") != std::string_view::npos;
            if (!dossier.best_time_label.empty() && !has_best_already)
            {
                camp_line.Append("  //  BEST ");
                camp_line.Append(dossier.best_time_label);
            }
            DrawIpcaTextFitted(s, camp_line.View(), ix + 8.0F, dy + 74.0F, 8.0F, accent_fg,
                iw - 16.0F, 0.11F, false, {0U, 0U, 0U, 0U}, 5.8F);

            DrawLineAa(s, ix, dy + 105.0F, ir, dy + 105.0F, 1.0F, div_col);
            const std::string_view medals_hdr = dossier.agency_medals_line.empty()
                ? std::string_view{"MEDALS: 0/6  [NONE EARNED]"}
                : dossier.agency_medals_line;
            DrawIpcaTextFitted(s, medals_hdr, ix, dy + 112.0F, 7.4F, gold_col, iw, 0.11F, false,
                {0U, 0U, 0U, 0U}, 5.6F);

            const std::size_t medal_n =
                std::min<std::size_t>(dossier.agency_medal_names.size(), 6U);
            if (medal_n == 0U)
            {
                FillRoundedRectAa(s, ix, dy + 128.0F, iw, 28.0F, 3.0F, tile_bg,
                    WithAlpha(border_col, 140U), 1.0F);
                DrawIpcaTextFitted(s, "NO COMMENDATIONS ON FILE", ix + 8.0F, dy + 138.0F, 8.0F,
                    p.muted, iw - 16.0F, 0.11F, false, {0U, 0U, 0U, 0U}, 5.8F);
            }
            else
            {
                const float col_w = (iw - 8.0F) * 0.5F;
                for (std::size_t mi = 0U; mi < medal_n; ++mi)
                {
                    const float mx = ix + static_cast<float>(mi % 2U) * (col_w + 8.0F);
                    const float my = dy + 128.0F + static_cast<float>(mi / 2U) * 28.0F;
                    FillRoundedRectAa(s, mx, my, col_w, 23.0F, 2.5F,
                        high_contrast ? Rgba8{20U, 20U, 0U, 250U} : Rgba8{14U, 36U, 60U, 224U},
                        WithAlpha(gold_col, 210U), 1.0F);
                    DrawFilledCircleAa(s, mx + 8.5F, my + 11.5F, 2.5F, gold_col);
                    DrawIpcaTextFitted(s, dossier.agency_medal_names[mi], mx + 15.0F, my + 7.5F,
                        7.6F, primary_ink, col_w - 20.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 5.6F);
                }
            }

            DrawLineAa(s, ix, dy + 220.0F, ir, dy + 220.0F, 1.0F, div_col);
            DrawIpcaTextFitted(s, "SQUAD CO-OP TELEMETRY", ix, dy + 227.0F, 7.2F, eyebrow_col,
                iw, 0.14F, false, {0U, 0U, 0U, 0U}, 5.6F);

            bool any_peer_downed = false;
            StackText coop_txt;
            AppendSquadLinkVitalsText(coop_txt, dossier, true, any_peer_downed);
            const bool coop_active = dossier.coop_is_host || dossier.coop_peer_count > 0U;
            const Rgba8 pill_bg = coop_active
                ? (high_contrast ? Rgba8{20U, 20U, 0U, 255U}
                                 : (any_peer_downed ? Rgba8{54U, 18U, 24U, 232U}
                                                    : Rgba8{12U, 46U, 66U, 232U}))
                : tile_bg;
            const Rgba8 pill_bd = any_peer_downed
                ? p.danger_red
                : (coop_active ? accent_fg : WithAlpha(border_col, 175U));
            const Rgba8 pill_fg = any_peer_downed
                ? (high_contrast ? Rgba8{255U, 84U, 84U, 255U} : Rgba8{255U, 148U, 138U, 255U})
                : (coop_active ? (high_contrast ? gold_col : accent_fg)
                               : (high_contrast ? primary_ink : p.muted));
            FillRoundedRectAa(s, ix, dy + 242.0F, iw, 24.0F, 3.0F, pill_bg, pill_bd, 1.1F);
            if (coop_active)
            {
                DrawFilledCircleAa(s, ix + 9.0F, dy + 254.0F, 2.5F,
                    any_peer_downed ? p.danger_red : p.green_ok);
            }
            DrawIpcaTextFitted(s, coop_txt.View(), ix + (coop_active ? 17.0F : 8.0F), dy + 249.5F,
                8.2F, pill_fg, iw - (coop_active ? 24.0F : 16.0F), 0.11F, false,
                {0U, 0U, 0U, 0U}, 5.6F);
        }

        // Crisp dossier footer showing [ / ] TAB affordance (Tab 2 adds Q/E & R hints).
        const float foot_y = dy + dh - 17.5F;
        DrawLineAa(s, ix, foot_y - 4.0F, ir, foot_y - 4.0F, 1.0F, div_col);
        if (active_tab == 2U)
        {
            const Rgba8 foot_hl_bd = high_contrast ? gold_col : accent_fg;
            if (hover.kind == PcPauseMenuHitKind::LoadoutSlotPrev)
            {
                FillRoundedRectAa(s, 372.0F, foot_y - 2.0F, 33.0F, 14.0F, 2.0F,
                    p.row_hover, foot_hl_bd, 1.1F);
            }
            else if (hover.kind == PcPauseMenuHitKind::LoadoutSlotNext)
            {
                FillRoundedRectAa(s, 405.0F, foot_y - 2.0F, 37.0F, 14.0F, 2.0F,
                    p.row_hover, foot_hl_bd, 1.1F);
            }
            else if (hover.kind == PcPauseMenuHitKind::LoadoutToggleModify)
            {
                FillRoundedRectAa(s, 442.0F, foot_y - 2.0F, 160.0F, 14.0F, 2.0F,
                    p.row_hover, foot_hl_bd, 1.1F);
            }
            const std::string_view tab2_hint = dossier.loadout_modify_subview
                ? "[ / ] TAB  Q/E: SLOT  R: SETUP"
                : "[ / ] TAB  Q/E: SLOT  R: MODIFY";
            DrawIpcaTextFitted(s, tab2_hint, ix, foot_y + 1.0F, 7.0F, gold_col, iw, 0.10F,
                false, {0U, 0U, 0U, 0U}, 5.2F);
        }
        else
        {
            DrawIpcaTextFitted(s, "[ / ] TAB", ix, foot_y + 1.0F, 7.2F, gold_col, 72.0F, 0.12F,
                false, {0U, 0U, 0U, 0U}, 5.6F);
            DrawIpcaTextFitted(s, "IPCA TACTICAL DOSSIER", ir - 140.0F, foot_y + 1.0F, 7.0F,
                high_contrast ? primary_ink : p.muted, 140.0F, 0.12F, false, {0U, 0U, 0U, 0U}, 5.4F);
        }
        return;
    }

    // Section 1: MISSION STATUS (stage header, objective progress bar, BONUS badge).
    DrawIpcaTextFitted(s, "01 // MISSION STATUS", ix, dy + 32.0F, 7.2F, eyebrow_col,
        iw - 120.0F, 0.14F, false, {0U, 0U, 0U, 0U}, 5.8F);
    {
        StackText bonus_txt;
        Rgba8 bonus_fg = eyebrow_col;
        Rgba8 bonus_bg = tile_bg;
        Rgba8 bonus_bd = WithAlpha(border_col, 170U);
        if (dossier.bonus_total == 0U)
        {
            bonus_txt.Append("BONUS NONE");
            bonus_fg = high_contrast ? p.muted : p.dimmed;
        }
        else if (dossier.bonus_completed >= dossier.bonus_total)
        {
            bonus_txt.Append("BONUS DONE");
            bonus_fg = high_contrast ? gold_col : p.green_ok;
            bonus_bg = high_contrast ? Rgba8{20U, 20U, 0U, 250U} : Rgba8{14U, 50U, 40U, 224U};
            bonus_bd = WithAlpha(p.green_ok, 220U);
        }
        else
        {
            bonus_txt.Append("BONUS ");
            bonus_txt.AppendU32(dossier.bonus_completed);
            bonus_txt.AppendChar('/');
            bonus_txt.AppendU32(dossier.bonus_total);
            bonus_fg = accent_fg;
            bonus_bg = high_contrast ? Rgba8{20U, 20U, 0U, 250U} : Rgba8{14U, 34U, 58U, 224U};
            bonus_bd = WithAlpha(accent_fg, 210U);
        }
        const float bw = MeasureIpcaTextWidth(bonus_txt.View(), 7.2F, 0.11F);
        const float pill_w = std::min(118.0F, bw + 10.0F);
        const float pill_x = ir - pill_w;
        const float pill_y = dy + 29.5F;
        FillRoundedRectAa(s, pill_x, pill_y, pill_w, 14.0F, 2.5F, bonus_bg, bonus_bd, 1.0F);
        DrawIpcaTextFitted(s, bonus_txt.View(), pill_x + 5.0F, pill_y + 3.4F, 7.2F, bonus_fg,
            pill_w - 10.0F, 0.11F, false, {0U, 0U, 0U, 0U}, 5.6F);
    }

    {
        const std::uint32_t st_total = dossier.stage_total > 0U
            ? static_cast<std::uint32_t>(dossier.stage_total)
            : (dossier.objectives_total > 0U ? dossier.objectives_total : 4U);
        const std::uint32_t st_idx = dossier.stage_index > 0U
            ? std::min<std::uint32_t>(dossier.stage_index, st_total)
            : (dossier.objectives_total > 0U
                    ? std::min<std::uint32_t>(dossier.objectives_completed + 1U, st_total)
                    : 1U);
        StackText stage_line;
        stage_line.Append("STAGE ");
        stage_line.AppendU32(st_idx);
        stage_line.AppendChar('/');
        stage_line.AppendU32(st_total);
        if (!dossier.stage_label.empty())
        {
            stage_line.Append(": ");
            stage_line.Append(dossier.stage_label);
        }
        DrawIpcaTextFitted(s, stage_line.View(), ix, dy + 47.0F, 9.2F, gold_col, iw, 0.12F, true,
            WithAlpha(accent_line, 60U), 6.8F);
    }

    {
        StackText obj_txt;
        obj_txt.Append("OBJ ");
        obj_txt.AppendU32(dossier.objectives_completed);
        obj_txt.AppendChar('/');
        obj_txt.AppendU32(dossier.objectives_total);
        const float obj_w = MeasureIpcaTextWidth(obj_txt.View(), 8.2F, 0.12F);
        const float reserved_obj_w = std::max(54.0F, obj_w);
        const float bar_w = std::max(40.0F, iw - reserved_obj_w - 10.0F);
        const float bar_y = dy + 64.0F;
        const bool obj_done =
            dossier.objectives_total > 0U && dossier.objectives_completed >= dossier.objectives_total;
        const float obj_frac = dossier.objectives_total > 0U
            ? std::clamp(static_cast<float>(dossier.objectives_completed) /
                             static_cast<float>(dossier.objectives_total),
                  0.0F, 1.0F)
            : 0.0F;
        FillRoundedRectAa(s, ix, bar_y, bar_w, 9.0F, 2.0F, track_col,
            WithAlpha(accent_line, 175U), 1.0F);
        const float inner_w = (bar_w - 3.0F) * obj_frac;
        if (inner_w > 1.0F)
        {
            FillRoundedRectAa(s, ix + 1.5F, bar_y + 1.5F, inner_w, 6.0F, 1.5F,
                obj_done ? p.green_ok : accent_fg);
        }
        DrawIpcaTextFitted(s, obj_txt.View(), ir - obj_w, bar_y + 0.5F, 8.2F,
            obj_done ? p.green_ok : primary_ink, reserved_obj_w + 2.0F, 0.12F, false,
            {0U, 0U, 0U, 0U}, 6.0F);
    }
    DrawLineAa(s, ix, dy + 80.0F, ir, dy + 80.0F, 1.0F, div_col);

    // Section 2: COMBAT TELEMETRY (Accuracy, Neutralized, Elapsed, mini Armor + Health bars).
    DrawIpcaTextFitted(s, "02 // COMBAT TELEMETRY", ix, dy + 86.0F, 7.2F, eyebrow_col,
        iw, 0.14F, false, {0U, 0U, 0U, 0U}, 5.8F);
    {
        const float card_y = dy + 98.0F;
        constexpr float kCardH = 28.0F;
        constexpr float kW0 = 114.0F;
        constexpr float kW1 = 88.0F;
        constexpr float kW2 = 82.0F;
        constexpr float kGap = 6.0F;
        const float x0 = ix;
        const float x1 = x0 + kW0 + kGap;
        const float x2 = x1 + kW1 + kGap;

        // Card 0: Accuracy
        FillRoundedRectAa(s, x0, card_y, kW0, kCardH, 3.0F, tile_bg, WithAlpha(border_col, 150U), 1.0F);
        DrawIpcaTextFitted(s, "ACCURACY", x0 + 6.0F, card_y + 3.5F, 6.5F, p.muted,
            kW0 - 12.0F, 0.12F, false, {0U, 0U, 0U, 0U}, 5.5F);
        StackText acc_txt;
        if (dossier.shots_fired == 0U)
        {
            acc_txt.Append("--% (0/0)");
        }
        else
        {
            const std::uint64_t fired64 = dossier.shots_fired;
            const std::uint64_t hit64 = dossier.shots_hit;
            const std::uint64_t pct64 = (hit64 * 100ULL + fired64 / 2ULL) / fired64;
            const std::uint32_t pct = pct64 > 100ULL ? 100U : static_cast<std::uint32_t>(pct64);
            acc_txt.AppendU32(pct);
            acc_txt.Append("% (");
            acc_txt.AppendU32(dossier.shots_hit);
            acc_txt.AppendChar('/');
            acc_txt.AppendU32(dossier.shots_fired);
            acc_txt.AppendChar(')');
        }
        DrawIpcaTextFitted(s, acc_txt.View(), x0 + 6.0F, card_y + 14.5F, 8.4F, accent_fg,
            kW0 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 6.2F);

        // Card 1: Neutralized
        FillRoundedRectAa(s, x1, card_y, kW1, kCardH, 3.0F, tile_bg, WithAlpha(border_col, 150U), 1.0F);
        DrawIpcaTextFitted(s, "NEUTRALIZED", x1 + 6.0F, card_y + 3.5F, 6.5F, p.muted,
            kW1 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 5.8F);
        StackText neut_txt;
        neut_txt.AppendU32(dossier.npcs_neutralized);
        neut_txt.AppendChar('/');
        neut_txt.AppendU32(dossier.npcs_total);
        DrawIpcaTextFitted(s, neut_txt.View(), x1 + 6.0F, card_y + 14.5F, 8.8F, gold_col,
            kW1 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 6.2F);

        // Card 2: Elapsed MM:SS
        FillRoundedRectAa(s, x2, card_y, kW2, kCardH, 3.0F, tile_bg, WithAlpha(border_col, 150U), 1.0F);
        DrawIpcaTextFitted(s, "ELAPSED", x2 + 6.0F, card_y + 3.5F, 6.5F, p.muted,
            kW2 - 12.0F, 0.12F, false, {0U, 0U, 0U, 0U}, 5.5F);
        StackText time_txt;
        const std::uint64_t total_sec = dossier.elapsed_ms / 1000ULL;
        const std::uint64_t mins = total_sec / 60ULL;
        const std::uint32_t secs = static_cast<std::uint32_t>(total_sec % 60ULL);
        if (mins < 100ULL)
        {
            time_txt.AppendTwoDigits(static_cast<std::uint32_t>(mins));
        }
        else
        {
            const std::uint32_t capped = mins > 9999ULL ? 9999U : static_cast<std::uint32_t>(mins);
            time_txt.AppendU32(capped);
        }
        time_txt.AppendChar(':');
        time_txt.AppendTwoDigits(secs);
        DrawIpcaTextFitted(s, time_txt.View(), x2 + 6.0F, card_y + 14.5F, 8.8F, primary_ink,
            kW2 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 6.2F);
    }

    // Mini Blue Armor + Crimson Health bars with percentages.
    {
        const float col_w = (iw - 8.0F) * 0.5F;
        const float ax = ix;
        const float hx = ix + col_w + 8.0F;
        const float lbl_y = dy + 132.0F;
        const float bar_y = dy + 143.5F;

        const std::uint32_t armor_pct = std::min(dossier.armor_percent, 100U);
        const std::uint32_t health_pct = std::min(dossier.health_percent, 100U);
        const float armor_frac = static_cast<float>(armor_pct) / 100.0F;
        const float health_frac = static_cast<float>(health_pct) / 100.0F;

        StackText armor_val;
        armor_val.AppendU32(armor_pct);
        armor_val.AppendChar('%');
        const float av_w = MeasureIpcaTextWidth(armor_val.View(), 7.2F, 0.10F);
        DrawIpcaTextFitted(s, "ARMOR", ax, lbl_y, 7.0F, armor_col, col_w - av_w - 6.0F, 0.12F, false,
            {0U, 0U, 0U, 0U}, 5.8F);
        DrawIpcaTextFitted(s, armor_val.View(), ax + col_w - av_w, lbl_y, 7.2F, primary_ink,
            av_w + 2.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 5.8F);
        DrawAngledParallelogramBarAa(s, ax, bar_y, col_w - 8.0F, 9.0F, 5.0F, armor_frac,
            armor_col, track_col, WithAlpha(accent_line, 195U));

        StackText health_val;
        health_val.AppendU32(health_pct);
        health_val.AppendChar('%');
        const float hv_w = MeasureIpcaTextWidth(health_val.View(), 7.2F, 0.10F);
        DrawIpcaTextFitted(s, "HEALTH", hx, lbl_y, 7.0F, health_col, col_w - hv_w - 6.0F, 0.12F, false,
            {0U, 0U, 0U, 0U}, 5.8F);
        DrawIpcaTextFitted(s, health_val.View(), hx + col_w - hv_w, lbl_y, 7.2F, primary_ink,
            hv_w + 2.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 5.8F);
        DrawAngledParallelogramBarAa(s, hx, bar_y, col_w - 8.0F, 9.0F, 5.0F, health_frac,
            health_col, track_col, WithAlpha(accent_line, 195U));
    }
    DrawLineAa(s, ix, dy + 160.0F, ir, dy + 160.0F, 1.0F, div_col);

    // Section 3: WEAPON PROFILE (<slot> // <class>, GUN badge, ammo, RPM / DMG / RNG).
    DrawIpcaTextFitted(s, "03 // WEAPON PROFILE", ix, dy + 166.0F, 7.2F, eyebrow_col,
        iw - 46.0F, 0.14F, false, {0U, 0U, 0U, 0U}, 5.8F);
    if (dossier.weapon_curve_from_gun)
    {
        const float gw = MeasureIpcaTextWidth("GUN", 7.2F, 0.14F);
        const float pill_w = gw + 12.0F;
        const float pill_x = ir - pill_w;
        const float pill_y = dy + 164.5F;
        FillRoundedRectAa(s, pill_x, pill_y, pill_w, 14.0F, 2.5F,
            high_contrast ? Rgba8{20U, 20U, 0U, 250U} : Rgba8{14U, 46U, 72U, 228U},
            accent_fg, 1.0F);
        DrawIpcaTextFitted(s, "GUN", pill_x + 6.0F, pill_y + 3.4F, 7.2F, gold_col,
            gw + 2.0F, 0.14F, false, {0U, 0U, 0U, 0U}, 5.8F);
    }

    {
        StackText ammo_txt;
        ammo_txt.Append("AMMO ");
        ammo_txt.AppendU32(dossier.ammo_in_magazine);
        ammo_txt.AppendChar('/');
        ammo_txt.AppendU32(dossier.ammo_reserve);
        const float ammo_w = MeasureIpcaTextWidth(ammo_txt.View(), 8.4F, 0.11F);
        const float ammo_x = std::max(ix + 100.0F, ir - ammo_w);
        const Rgba8 ammo_col = dossier.ammo_in_magazine == 0U
            ? p.danger_red
            : (dossier.ammo_in_magazine <= 3U ? p.amber_warn : gold_col);
        DrawIpcaTextFitted(s, ammo_txt.View(), ammo_x, dy + 183.0F, 8.4F, ammo_col,
            ir - ammo_x, 0.11F, false, {0U, 0U, 0U, 0U}, 6.6F);

        StackText wpn_txt;
        wpn_txt.Append(dossier.active_slot_label.empty()
                           ? std::string_view{"PRIMARY"}
                           : std::string_view{dossier.active_slot_label});
        wpn_txt.Append(" // ");
        wpn_txt.Append(dossier.weapon_class_label.empty()
                           ? std::string_view{"STANDARD"}
                           : std::string_view{dossier.weapon_class_label});
        const float wpn_max_w = std::max(60.0F, ammo_x - ix - 10.0F);
        DrawIpcaTextFitted(s, wpn_txt.View(), ix, dy + 183.0F, 8.6F, primary_ink, wpn_max_w, 0.12F,
            false, {0U, 0U, 0U, 0U}, 6.5F);
    }

    {
        const float box_y = dy + 198.0F;
        constexpr float kBoxW = 94.0F;
        constexpr float kBoxH = 26.0F;
        constexpr float kGap = 7.0F;
        const auto draw_curve_box = [&](const float bx, const std::string_view label,
                                        const std::string_view value, const Rgba8 val_col) {
            FillRoundedRectAa(s, bx, box_y, kBoxW, kBoxH, 3.0F, tile_bg,
                WithAlpha(border_col, 150U), 1.0F);
            DrawIpcaTextFitted(s, label, bx + 6.0F, box_y + 3.0F, 6.5F, p.muted,
                kBoxW - 12.0F, 0.12F, false, {0U, 0U, 0U, 0U}, 5.5F);
            DrawIpcaTextFitted(s, value, bx + 6.0F, box_y + 13.5F, 8.6F, val_col,
                kBoxW - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 6.2F);
        };

        StackText rpm_txt;
        if (dossier.weapon_rpm > 0U)
            rpm_txt.AppendU32(dossier.weapon_rpm);
        else
            rpm_txt.Append("--");
        draw_curve_box(ix, "RPM", rpm_txt.View(), accent_fg);

        StackText dmg_txt;
        if (dossier.weapon_damage > 0U)
            dmg_txt.AppendU32(dossier.weapon_damage);
        else
            dmg_txt.Append("--");
        draw_curve_box(ix + kBoxW + kGap, "DMG", dmg_txt.View(), primary_ink);

        StackText rng_txt;
        if (dossier.weapon_range_m > 0U)
        {
            rng_txt.AppendU32(dossier.weapon_range_m);
            rng_txt.AppendChar('M');
        }
        else
        {
            rng_txt.Append("--");
        }
        draw_curve_box(ix + (kBoxW + kGap) * 2.0F, "RNG", rng_txt.View(), primary_ink);
    }
    DrawLineAa(s, ix, dy + 232.0F, ir, dy + 232.0F, 1.0F, div_col);

    // Section 4: OPERATIVE (BODY X/12 // HEAD Y/12 + Agency Rank + Co-Op LAN + Campaign stats).
    DrawIpcaTextFitted(s, "04 // OPERATIVE", ix, dy + 238.0F, 7.2F, eyebrow_col,
        dossier.agency_rank_label.empty() ? iw : 112.0F, 0.14F, false, {0U, 0U, 0U, 0U}, 5.8F);
    if (!dossier.agency_rank_label.empty())
    {
        const float max_rw = std::max(60.0F, iw - 118.0F);
        const float raw_rw = MeasureIpcaTextWidth(dossier.agency_rank_label, 7.2F, 0.11F);
        const float eff_rw = std::min(raw_rw, max_rw);
        DrawIpcaTextFitted(s, dossier.agency_rank_label, ir - eff_rw, dy + 238.0F, 7.2F,
            gold_col, max_rw, 0.11F, false, {0U, 0U, 0U, 0U}, 5.6F);
    }
    {
        const std::uint32_t var_count = std::max<std::uint32_t>(1U, dossier.agent_variant_count);
        const std::uint32_t body_var =
            std::clamp<std::uint32_t>(dossier.agent_body_variant, 1U, var_count);
        const std::uint32_t head_var =
            std::clamp<std::uint32_t>(dossier.agent_head_variant, 1U, var_count);

        const float strip_y = dy + 251.0F;
        FillRoundedRectAa(s, ix, strip_y, iw, 24.0F, 3.0F, tile_bg, WithAlpha(border_col, 150U), 1.0F);
        StackText op_txt;
        op_txt.Append("BODY ");
        op_txt.AppendU32(body_var);
        op_txt.AppendChar('/');
        op_txt.AppendU32(var_count);
        op_txt.Append("  //  HEAD ");
        op_txt.AppendU32(head_var);
        op_txt.AppendChar('/');
        op_txt.AppendU32(var_count);
        DrawIpcaTextFitted(s, op_txt.View(), ix + 8.0F, strip_y + 7.8F, 8.4F, primary_ink,
            iw - 16.0F, 0.12F, false, {0U, 0U, 0U, 0U}, 6.4F);
    }

    {
        const float pill_y = dy + 281.5F;
        DrawIpcaTextFitted(s, "SQUAD LINK", ix, pill_y + 5.5F, 7.4F, p.muted, 66.0F, 0.12F, false,
            {0U, 0U, 0U, 0U}, 5.8F);

        const bool coop_active = dossier.coop_is_host || dossier.coop_peer_count > 0U;
        bool any_peer_downed = false;
        StackText coop_txt;
        if (!coop_active)
        {
            coop_txt.Append("SOLO");
        }
        else if (dossier.coop_is_host)
        {
            coop_txt.Append(dossier.coop_peer_count > 0U ? "HOST +" : "CO-OP HOST +");
            coop_txt.AppendU32(dossier.coop_peer_count);
        }
        else
        {
            coop_txt.Append(dossier.coop_peer_count > 0U ? "PEER +" : "CO-OP PEER +");
            coop_txt.AppendU32(dossier.coop_peer_count);
        }
        if (dossier.coop_peer_count > 0U)
        {
            const std::size_t peer_n = std::min<std::size_t>(
                dossier.coop_peer_count, dossier.coop_peer_health_percents.size());
            coop_txt.Append(" | ");
            for (std::size_t pi = 0U; pi < peer_n; ++pi)
            {
                if (pi > 0U)
                    coop_txt.AppendChar(' ');
                coop_txt.AppendChar('P');
                coop_txt.AppendU32(static_cast<std::uint32_t>(pi + 2U));
                coop_txt.AppendChar(':');
                if (dossier.coop_peer_downed[pi])
                {
                    coop_txt.Append("DOWN");
                    any_peer_downed = true;
                }
                else
                {
                    coop_txt.AppendU32(
                        std::min<std::uint32_t>(dossier.coop_peer_health_percents[pi], 100U));
                    coop_txt.AppendChar('%');
                }
            }
        }

        const float cw = MeasureIpcaTextWidth(coop_txt.View(), 8.0F, 0.12F);
        const float dot_pad = coop_active ? 10.0F : 0.0F;
        const float max_pill_w = dossier.coop_peer_count > 0U ? (iw - 72.0F) : (iw - 84.0F);
        const float pill_w = std::min(max_pill_w, cw + 14.0F + dot_pad);
        const float pill_x = ir - pill_w;
        const Rgba8 pill_bg = coop_active
            ? (high_contrast ? Rgba8{20U, 20U, 0U, 255U}
                             : (any_peer_downed ? Rgba8{54U, 18U, 24U, 232U}
                                                : Rgba8{12U, 46U, 66U, 232U}))
            : tile_bg;
        const Rgba8 pill_bd = any_peer_downed
            ? p.danger_red
            : (coop_active ? accent_fg : WithAlpha(border_col, 175U));
        const Rgba8 pill_fg = any_peer_downed
            ? (high_contrast ? Rgba8{255U, 84U, 84U, 255U} : Rgba8{255U, 148U, 138U, 255U})
            : (coop_active ? (high_contrast ? p.gold : p.cyan_bright)
                           : (high_contrast ? p.ink : p.muted));
        FillRoundedRectAa(s, pill_x, pill_y, pill_w, 19.0F, 3.0F, pill_bg, pill_bd, 1.1F);
        if (coop_active)
        {
            const Rgba8 dot_col = any_peer_downed
                ? p.danger_red
                : (dossier.coop_peer_count > 0U ? p.green_ok : accent_fg);
            DrawFilledCircleAa(s, pill_x + 8.5F, pill_y + 9.5F, 2.5F, dot_col);
        }
        DrawIpcaTextFitted(s, coop_txt.View(), pill_x + 7.0F + dot_pad, pill_y + 5.5F, 8.0F,
            pill_fg, pill_w - 14.0F - dot_pad, 0.11F, false, {0U, 0U, 0U, 0U}, 5.4F);
    }
    if (!dossier.campaign_progress_line.empty() || !dossier.best_time_label.empty())
    {
        StackText camp_line;
        if (!dossier.campaign_progress_line.empty())
            camp_line.Append(dossier.campaign_progress_line);
        const bool has_best_already =
            dossier.campaign_progress_line.find("BEST ") != std::string_view::npos;
        if (!dossier.best_time_label.empty() && !has_best_already)
        {
            if (!dossier.campaign_progress_line.empty())
                camp_line.Append("  //  ");
            camp_line.Append("BEST ");
            camp_line.Append(dossier.best_time_label);
        }
        DrawIpcaTextFitted(s, camp_line.View(), ix, dy + 303.0F, 6.8F, accent_fg,
            iw, 0.11F, false, {0U, 0U, 0U, 0U}, 5.0F);
    }
}
} // namespace pc_pause_menu_detail

// [any thread; pure, allocation-free] Half-open hit test over the 640x448 PC Pause Menu.
// Matches Main option rows (0..7), MissionSelect visible rows (scroll-offset aware), the
// 4 Dossier tabs (1:OBJ..4:AGENCY), Tab 2 Loadout Q/E/R controls, and the [TAB] UI style
// pill in both CustomIpca/WCAG and VanillaDisc layouts. Out-of-bounds/non-finite -> None.
[[nodiscard]] inline PcPauseMenuHitResult PcPauseMenuHitAt(
    const float x, const float y, const PcPauseMenuHitLayout& layout) noexcept
{
    using namespace pc_pause_menu_detail;
    if (!(std::isfinite(x) && std::isfinite(y)) || x < 0.0F || y < 0.0F ||
        x >= static_cast<float>(kPcPauseMenuWidth) || y >= static_cast<float>(kPcPauseMenuHeight))
    {
        return {};
    }

    constexpr float kFw = static_cast<float>(kPcPauseMenuWidth);
    const std::uint8_t active_tab = layout.dossier_tab < 4U ? layout.dossier_tab : 0U;

    if (layout.mode == PcPauseMenuMode::Main)
    {
        constexpr std::size_t kOptionCount = static_cast<std::size_t>(PcPauseMenuOption::Count);
        if (layout.vanilla_disc_layout)
        {
            if (layout.disc_composed && active_tab != 0U)
            {
                // Retail full-screen sub-view (no left-column MainOptions): expose Tab 2 Q/E/R footer zones.
                if (layout.dossier_available && active_tab == 2U && y >= 371.0F && y < 428.0F)
                {
                    if (x >= 210.0F && x < 280.0F)
                        return {PcPauseMenuHitKind::LoadoutSlotPrev, 0U};
                    if (x >= 280.0F && x < 350.0F)
                        return {PcPauseMenuHitKind::LoadoutSlotNext, 0U};
                    if (x >= 354.0F && x < 470.0F)
                        return {PcPauseMenuHitKind::LoadoutToggleModify, 0U};
                }
                return {};
            }

            // Left PDA option column (x=18..184, row_y = 52 + i * 36.5).
            if (x >= 18.0F && x < 184.0F)
            {
                const std::size_t max_opts = layout.disc_composed ? 7U : kOptionCount;
                for (std::size_t i = 0U; i < max_opts; ++i)
                {
                    const float row_y = 52.0F + static_cast<float>(i) * 36.5F;
                    if (y >= row_y - 8.0F && y < row_y + 22.0F)
                        return {PcPauseMenuHitKind::MainOption, i};
                }
            }

            // Right PDA 4-tab strip (rx=204..616, tab_w=100, gap=4, y=46..62.5).
            if (layout.dossier_available && !layout.disc_composed)
            {
                if (y >= 46.0F && y < 62.5F)
                {
                    for (std::size_t ti = 0U; ti < 4U; ++ti)
                    {
                        const float tx = 204.0F + static_cast<float>(ti) * 104.0F;
                        if (x >= tx && x < tx + 100.0F)
                            return {PcPauseMenuHitKind::DossierTab, ti};
                    }
                }
                if (active_tab == 2U && y >= 371.0F && y < 392.0F)
                {
                    if (x >= 290.0F && x < 346.0F)
                        return {PcPauseMenuHitKind::LoadoutSlotPrev, 0U};
                    if (x >= 346.0F && x < 404.0F)
                        return {PcPauseMenuHitKind::LoadoutSlotNext, 0U};
                    if (x >= 408.0F && x < 520.0F)
                        return {PcPauseMenuHitKind::LoadoutToggleModify, 0U};
                }
            }

            // Bottom-right [TAB] UI: VANILLA toggle pill ([372..604) x [400..424)).
            if (!layout.disc_composed && RectContainsF(x, y, 372.0F, 400.0F, 232.0F, 24.0F))
                return {PcPauseMenuHitKind::ToggleUiStyle, 0U};
            return {};
        }

        // CustomIpca / WCAG Main layout (content_w=592, split menu_w=256 when dossier shown).
        constexpr float kContentW = kFw - 48.0F;
        const float menu_w = layout.dossier_available ? 256.0F : kContentW;
        if (x >= 24.0F && x < 24.0F + menu_w)
        {
            for (std::size_t i = 0U; i < kOptionCount; ++i)
            {
                const float row_y = 74.0F + static_cast<float>(i) * 39.0F;
                if (y >= row_y && y < row_y + 34.0F)
                    return {PcPauseMenuHitKind::MainOption, i};
            }
        }

        if (layout.dossier_available)
        {
            // Right dossier 4-tab strip (dx=292, dy=74, dw=324 -> strip_x=298, tab_w=75, gap=4, y=78.5..97.5).
            if (y >= 78.5F && y < 97.5F)
            {
                for (std::size_t ti = 0U; ti < 4U; ++ti)
                {
                    const float tx = 298.0F + static_cast<float>(ti) * 79.0F;
                    if (x >= tx && x < tx + 75.0F)
                        return {PcPauseMenuHitKind::DossierTab, ti};
                }
            }
            // Tab 2 Loadout footer action strip (ix=306..602, foot_y=370.5, y=366.5..386).
            if (active_tab == 2U && y >= 366.5F && y < 386.0F)
            {
                if (x >= 372.0F && x < 405.0F)
                    return {PcPauseMenuHitKind::LoadoutSlotPrev, 0U};
                if (x >= 405.0F && x < 442.0F)
                    return {PcPauseMenuHitKind::LoadoutSlotNext, 0U};
                if (x >= 442.0F && x < 602.0F)
                    return {PcPauseMenuHitKind::LoadoutToggleModify, 0U};
            }
        }

        // Bottom footer [TAB] UI: CUSTOM / VANILLA key-legend pill (y=398..426).
        if (y >= 398.0F && y < 426.0F)
        {
            float kx = 34.0F;
            kx += KeyLegendPillAdvance("UP/DN", "SELECT");
            kx += KeyLegendPillAdvance("ENTER", "CONFIRM");
            kx += KeyLegendPillAdvance("P/ESC", "RESUME");
            const float tab_end = std::min(
                24.0F + kContentW, kx + KeyLegendPillAdvance("TAB", "UI: VANILLA") - 6.0F);
            if (x >= kx && x < tab_end)
                return {PcPauseMenuHitKind::ToggleUiStyle, 0U};
        }
        return {};
    }

    // MissionSelect mode (scroll-offset aware).
    if (layout.mission_count == 0U || layout.mission_scroll_offset >= layout.mission_count)
        return {};
    const std::size_t visible =
        std::min(kVisibleMissionRows, layout.mission_count - layout.mission_scroll_offset);
    const bool needs_scroll = layout.mission_count > kVisibleMissionRows;

    if (layout.vanilla_disc_layout)
    {
        constexpr float kListX = 30.0F;
        constexpr float kListW = kFw - 68.0F;
        const float row_w = needs_scroll ? (kListW - 14.0F) : kListW;
        if (x >= kListX && x < kListX + row_w)
        {
            for (std::size_t row = 0U; row < visible; ++row)
            {
                const float row_y = 54.0F + static_cast<float>(row) * 33.0F;
                if (y >= row_y - 5.0F && y < row_y + 23.0F)
                    return {PcPauseMenuHitKind::MissionRow, layout.mission_scroll_offset + row};
            }
        }
        return {};
    }

    constexpr float kContentW = kFw - 48.0F;
    const float row_w = needs_scroll ? (kContentW - 14.0F) : kContentW;
    if (x >= 24.0F && x < 24.0F + row_w)
    {
        for (std::size_t row = 0U; row < visible; ++row)
        {
            const float row_y = 74.0F + static_cast<float>(row) * 31.0F;
            if (y >= row_y && y < row_y + 28.0F)
                return {PcPauseMenuHitKind::MissionRow, layout.mission_scroll_offset + row};
        }
    }
    return {};
}

[[nodiscard]] inline PcPauseMenuHitResult PcPauseMenuHitAt(
    const float x, const float y, const PcPauseMenuViewData& data) noexcept
{
    const PcPauseMenuHitLayout layout{
        .mode = data.mode,
        .dossier_available = data.dossier.available,
        .dossier_tab = data.dossier.dossier_tab,
        .vanilla_disc_layout = data.vanilla_style && !data.high_contrast,
        .disc_composed = !data.disc_composed_rgba8.empty(),
        .mission_count = data.missions.size(),
        .mission_scroll_offset = pc_pause_menu_detail::ComputeMissionScrollOffset(
            data.missions.size(), data.selected_mission_index),
    };
    return PcPauseMenuHitAt(x, y, layout);
}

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

    if (data.vanilla_style && !data.high_contrast)
    {
        if (width > 0U && height > 0U &&
            data.disc_composed_rgba8.size() ==
                static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U)
        {
            std::copy(data.disc_composed_rgba8.begin(), data.disc_composed_rgba8.end(),
                rgba8_out.begin());
            if (data.hover.kind != PcPauseMenuHitKind::None && data.mode == PcPauseMenuMode::Main)
            {
                const std::uint8_t active_tab =
                    data.dossier.dossier_tab < 4U ? data.dossier.dossier_tab : 0U;
                constexpr Rgba8 kDiscHoverFill{46U, 148U, 236U, 54U};
                constexpr Rgba8 kDiscHoverBorder{148U, 214U, 252U, 215U};
                if (active_tab == 0U && data.hover.kind == PcPauseMenuHitKind::MainOption &&
                    data.hover.index < 7U && data.hover.index != data.selected_main_index &&
                    !(data.hover.index == static_cast<std::size_t>(PcPauseMenuOption::Movies) &&
                        !data.movies_available))
                {
                    const float ry = 52.0F + static_cast<float>(data.hover.index) * 36.5F - 6.0F;
                    FillRoundedRectAa(s, 18.0F, ry, 166.0F, 26.0F, 2.5F,
                        kDiscHoverFill, kDiscHoverBorder, 1.4F);
                }
                else if (active_tab == 2U && data.dossier.available)
                {
                    if (data.hover.kind == PcPauseMenuHitKind::LoadoutSlotPrev)
                    {
                        FillRoundedRectAa(s, 210.0F, 374.0F, 68.0F, 48.0F, 2.5F,
                            kDiscHoverFill, kDiscHoverBorder, 1.4F);
                    }
                    else if (data.hover.kind == PcPauseMenuHitKind::LoadoutSlotNext)
                    {
                        FillRoundedRectAa(s, 280.0F, 374.0F, 68.0F, 48.0F, 2.5F,
                            kDiscHoverFill, kDiscHoverBorder, 1.4F);
                    }
                    else if (data.hover.kind == PcPauseMenuHitKind::LoadoutToggleModify)
                    {
                        FillRoundedRectAa(s, 354.0F, 374.0F, 114.0F, 48.0F, 2.5F,
                            kDiscHoverFill, kDiscHoverBorder, 1.4F);
                    }
                }
            }
            return;
        }
        pc_pause_menu_detail::DrawPs2VanillaPauseMenu(s, width, height, data);
        return;
    }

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
        title.Append("PAUSED");
        StackText subtitle;
        if (!data.active_title.empty())
        {
            subtitle.Append(data.active_title);
        }
        else
        {
            title.Append(" - ");
            title.Append(data.active_level_code.empty()
                             ? std::string_view{"MISSION"}
                             : std::string_view{data.active_level_code});
            subtitle.Append("IPCA AGENCY TERMINAL");
        }
        if (!data.graphics_preset_label.empty())
        {
            StackText decorated = subtitle;
            decorated.Append("  //  ");
            decorated.Append(data.graphics_preset_label);
            if (MeasureIpcaTextWidth(decorated.View(), 9.5F, 0.18F) <= fw - 60.0F)
                subtitle = decorated;
        }
        if (fw > 28.0F && fh > 66.0F)
        {
            DrawIpcaHeaderBanner(
                s, 14.0F, 14.0F, fw - 28.0F, 50.0F, title.View(), subtitle.View(), data.high_contrast);
        }

        constexpr std::size_t kOptionCount = static_cast<std::size_t>(PcPauseMenuOption::Count);
        const std::size_t selected =
            data.selected_main_index < kOptionCount ? data.selected_main_index : (kOptionCount - 1U);
        const bool show_dossier = data.dossier.available && fw >= 580.0F && fh >= 420.0F;
        const float menu_w = show_dossier ? 256.0F : content_w;

        for (std::size_t i = 0U; i < kOptionCount; ++i)
        {
            const float row_y = 74.0F + static_cast<float>(i) * 39.0F;
            const auto opt = static_cast<PcPauseMenuOption>(i);
            const bool is_selected = (i == selected);
            const bool is_disabled =
                (opt == PcPauseMenuOption::Movies && !data.movies_available);
            const bool is_hovered = !is_selected && !is_disabled &&
                data.hover.kind == PcPauseMenuHitKind::MainOption && data.hover.index == i;

            if (is_selected)
            {
                DrawIpcaSelectionBrackets(s, 24.0F, row_y, menu_w, 34.0F, data.high_contrast);
            }
            else
            {
                FillRoundedRectAa(s, 24.0F, row_y, menu_w, 34.0F, 3.0F,
                    is_hovered ? p.row_hover : p.row_bg,
                    is_hovered ? p.cyan_bright : WithAlpha(is_disabled ? p.dimmed : p.border, 160U),
                    is_hovered ? 1.4F : 1.0F);
            }

            StackText line;
            line.Append(pc_pause_menu_detail::MainOptionLabel(opt));
            if (is_disabled)
                line.Append(" [N/A]");

            const Rgba8 text_col = is_selected ? p.gold : (is_disabled ? p.dimmed : p.ink);
            const Rgba8 glow_col = is_selected ? WithAlpha(p.electric_blue, 110U) : Rgba8{0U, 0U, 0U, 0U};
            if (show_dossier)
            {
                pc_pause_menu_detail::DrawIpcaTextFitted(s, line.View(), 38.0F, row_y + 12.0F,
                    10.0F, text_col, menu_w - 28.0F, 0.12F, true, glow_col, 7.2F);
            }
            else
            {
                DrawIpcaTextRgba8(s, line.View(), 42.0F, row_y + 10.0F, 13.0F, text_col, 0.16F, true,
                    glow_col, content_w - 36.0F);
            }
        }

        if (show_dossier)
        {
            pc_pause_menu_detail::DrawPauseMissionDossier(
                s, 292.0F, 74.0F, 324.0F, 314.0F, data.dossier, data.high_contrast,
                false, {}, data.active_level_code, data.hover, data.active_title);
        }

        if (height >= 428U)
        {
            const std::string_view ui_style_label =
                data.vanilla_style ? "UI: VANILLA" : "UI: CUSTOM";
            FillRoundedRectAa(s, 24.0F, 398.0F, content_w, 28.0F, 3.0F, p.row_bg,
                WithAlpha(p.electric_blue, 175U), 1.0F);
            float kx = 34.0F;
            kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "UP/DN", "SELECT", data.high_contrast);
            kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "ENTER", "CONFIRM", data.high_contrast);
            kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "P/ESC", "RESUME", data.high_contrast);
            if (data.hover.kind == PcPauseMenuHitKind::ToggleUiStyle)
            {
                const float avail_w = std::max(0.0F, 24.0F + content_w - kx - 2.0F);
                const float tab_w = std::min(
                    avail_w,
                    pc_pause_menu_detail::KeyLegendPillAdvance("TAB", ui_style_label) - 6.0F);
                if (tab_w > 0.0F)
                {
                    FillRoundedRectAa(s, kx - 3.0F, 401.0F, tab_w + 6.0F, 22.0F, 3.0F,
                        p.row_hover, p.cyan_bright, 1.2F);
                }
            }
            (void)DrawIpcaKeyLegendPill(s, kx, 404.5F, "TAB", ui_style_label, data.high_contrast);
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
    ms_sub.Append(!data.active_title.empty() ? data.active_title
        : (data.active_level_code.empty() ? std::string_view{"NONE"}
                                         : std::string_view{data.active_level_code}));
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
            const bool is_hovered = !is_selected &&
                data.hover.kind == PcPauseMenuHitKind::MissionRow && data.hover.index == idx;
            const bool is_active =
                !data.active_level_code.empty() && entry.code == data.active_level_code;
            const float row_y = 74.0F + static_cast<float>(row) * 31.0F;

            if (is_selected)
            {
                DrawIpcaSelectionBrackets(s, 24.0F, row_y, row_w, 28.0F, data.high_contrast);
            }
            else
            {
                FillRoundedRectAa(s, 24.0F, row_y, row_w, 28.0F, 3.0F,
                    is_hovered ? p.row_hover : p.row_bg,
                    is_hovered ? p.cyan_bright
                               : WithAlpha(is_active ? p.gold : (entry.completed ? p.green_ok : p.border), 170U),
                    is_hovered ? 1.4F : 1.0F);
            }

            StackText line;
            line.AppendTwoDigits(static_cast<std::uint32_t>(idx + 1U));
            line.Append(". ");
            const std::string_view code_sv =
                entry.code.empty() ? std::string_view{"LEVEL"} : std::string_view{entry.code};
            const std::string_view loc_sv = pc_pause_menu_detail::MissionLocationLabel(code_sv, entry.title);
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
            const float tag_w = MeasureIpcaTextWidth(tag.View(), 9.5F, 0.12F);
            const Rgba8 tag_col = is_selected
                ? p.gold
                : (is_active ? p.amber_warn : (entry.completed ? p.green_ok : p.muted));
            const float tag_x = std::max(38.0F, 24.0F + row_w - 14.0F - tag_w);
            pc_pause_menu_detail::DrawIpcaTextFitted(s, line.View(), 38.0F, row_y + 8.5F,
                11.0F, main_col, std::max(40.0F, tag_x - 48.0F), 0.14F, true,
                is_selected ? WithAlpha(p.electric_blue, 95U) : Rgba8{0U, 0U, 0U, 0U});
            DrawIpcaTextRgba8(s, tag.View(), tag_x,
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
