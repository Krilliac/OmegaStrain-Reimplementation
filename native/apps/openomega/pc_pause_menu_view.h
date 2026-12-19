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

inline void DrawPauseMissionDossier(const ipca_ui::Rgba8Surface s,
    const float dx, const float dy, const float dw, const float dh,
    const PcPauseMissionDossier& dossier, const bool high_contrast) noexcept
{
    using namespace ipca_ui;
    const IpcaPalette p = IpcaPalette::Make(high_contrast);

    const Rgba8 dossier_bg = high_contrast ? Rgba8{0U, 0U, 0U, 250U} : Rgba8{10U, 21U, 38U, 224U};
    const Rgba8 tile_bg = high_contrast ? Rgba8{12U, 12U, 12U, 250U} : Rgba8{14U, 29U, 50U, 212U};
    const Rgba8 track_col = high_contrast ? Rgba8{20U, 20U, 20U, 240U} : Rgba8{8U, 17U, 31U, 215U};
    const Rgba8 div_col = high_contrast ? WithAlpha(p.border, 190U) : WithAlpha(p.border, 125U);
    const Rgba8 eyebrow_col = high_contrast ? p.gold : p.muted;

    FillRoundedRectAa(s, dx, dy, dw, dh, 4.0F, dossier_bg, WithAlpha(p.electric_blue, 190U), 1.2F);
    DrawIpcaScanlines(s, static_cast<int>(dx + 2.0F), static_cast<int>(dy + 2.0F),
        static_cast<int>(dw - 4.0F), static_cast<int>(dh - 4.0F), high_contrast, 3, 14U);
    DrawIpcaCornerBrackets(s, dx + 2.0F, dy + 2.0F, dw - 4.0F, dh - 4.0F, 10.0F,
        p.cyan_bright, WithAlpha(p.electric_glow, 110U), 1.6F, 1.8F);

    const float ix = dx + 14.0F;
    const float ir = dx + dw - 14.0F;
    const float iw = ir - ix;

    // Header strip inside dossier card.
    const Rgba8 hdr_bg = high_contrast ? Rgba8{20U, 20U, 0U, 255U} : Rgba8{16U, 40U, 72U, 216U};
    FillRoundedRectAa(s, dx + 4.0F, dy + 4.0F, dw - 8.0F, 20.0F, 2.5F, hdr_bg);
    DrawLineAa(s, dx + 9.0F, dy + 8.0F, dx + 9.0F, dy + 20.0F, 2.2F, p.cyan_bright);
    DrawIpcaTextFitted(s, "TACTICAL MISSION DOSSIER", ix + 2.0F, dy + 9.6F, 8.8F,
        high_contrast ? p.gold : p.cyan_bright, iw - 54.0F, 0.14F, false);

    // Live indicator on right edge of header strip.
    const float live_w = MeasureIpcaTextWidth("LIVE", 7.4F, 0.14F);
    const float live_x = ir - live_w;
    DrawFilledCircleAa(s, live_x - 6.5F, dy + 14.0F, 2.4F, p.green_ok);
    DrawIpcaTextRgba8(s, "LIVE", live_x, dy + 10.3F, 7.4F, p.green_ok, 0.14F, false);
    DrawLineAa(s, ix, dy + 26.0F, ir, dy + 26.0F, 1.0F, WithAlpha(p.electric_blue, 150U));

    // Section 1: MISSION STATUS (stage header, objective progress bar, BONUS badge).
    DrawIpcaTextRgba8(s, "01 // MISSION STATUS", ix, dy + 32.0F, 7.2F, eyebrow_col, 0.14F, false);
    {
        StackText bonus_txt;
        Rgba8 bonus_fg = p.muted;
        Rgba8 bonus_bg = tile_bg;
        Rgba8 bonus_bd = WithAlpha(p.border, 170U);
        if (dossier.bonus_total == 0U)
        {
            bonus_txt.Append("BONUS NONE");
            bonus_fg = high_contrast ? p.muted : p.dimmed;
        }
        else if (dossier.bonus_completed >= dossier.bonus_total)
        {
            bonus_txt.Append("BONUS DONE");
            bonus_fg = high_contrast ? p.gold : p.green_ok;
            bonus_bg = high_contrast ? Rgba8{20U, 20U, 0U, 250U} : Rgba8{14U, 50U, 40U, 224U};
            bonus_bd = WithAlpha(p.green_ok, 220U);
        }
        else
        {
            bonus_txt.Append("BONUS ");
            bonus_txt.AppendU32(dossier.bonus_completed);
            bonus_txt.AppendChar('/');
            bonus_txt.AppendU32(dossier.bonus_total);
            bonus_fg = p.cyan_bright;
            bonus_bg = high_contrast ? Rgba8{20U, 20U, 0U, 250U} : Rgba8{14U, 34U, 58U, 224U};
            bonus_bd = WithAlpha(p.cyan_bright, 210U);
        }
        const float bw = MeasureIpcaTextWidth(bonus_txt.View(), 7.2F, 0.11F);
        const float pill_w = std::min(118.0F, bw + 10.0F);
        const float pill_x = ir - pill_w;
        const float pill_y = dy + 29.5F;
        FillRoundedRectAa(s, pill_x, pill_y, pill_w, 14.0F, 2.5F, bonus_bg, bonus_bd, 1.0F);
        DrawIpcaTextFitted(s, bonus_txt.View(), pill_x + 5.0F, pill_y + 3.4F, 7.2F, bonus_fg,
            pill_w - 10.0F, 0.11F, false);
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
        DrawIpcaTextFitted(s, stage_line.View(), ix, dy + 47.0F, 9.2F, p.gold, iw, 0.12F, true,
            WithAlpha(p.electric_blue, 60U), 6.8F);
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
            WithAlpha(p.electric_blue, 175U), 1.0F);
        const float inner_w = (bar_w - 3.0F) * obj_frac;
        if (inner_w > 1.0F)
        {
            FillRoundedRectAa(s, ix + 1.5F, bar_y + 1.5F, inner_w, 6.0F, 1.5F,
                obj_done ? p.green_ok : p.cyan_bright);
        }
        DrawIpcaTextRgba8(s, obj_txt.View(), ir - obj_w, bar_y + 0.5F, 8.2F,
            obj_done ? p.green_ok : p.ink, 0.12F, false);
    }
    DrawLineAa(s, ix, dy + 80.0F, ir, dy + 80.0F, 1.0F, div_col);

    // Section 2: COMBAT TELEMETRY (Accuracy, Neutralized, Elapsed, mini Armor + Health bars).
    DrawIpcaTextRgba8(s, "02 // COMBAT TELEMETRY", ix, dy + 86.0F, 7.2F, eyebrow_col, 0.14F, false);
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
        FillRoundedRectAa(s, x0, card_y, kW0, kCardH, 3.0F, tile_bg, WithAlpha(p.border, 150U), 1.0F);
        DrawIpcaTextRgba8(s, "ACCURACY", x0 + 6.0F, card_y + 3.5F, 6.5F, p.muted, 0.12F, false);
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
        DrawIpcaTextFitted(s, acc_txt.View(), x0 + 6.0F, card_y + 14.5F, 8.4F, p.cyan_bright,
            kW0 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 6.2F);

        // Card 1: Neutralized
        FillRoundedRectAa(s, x1, card_y, kW1, kCardH, 3.0F, tile_bg, WithAlpha(p.border, 150U), 1.0F);
        DrawIpcaTextFitted(s, "NEUTRALIZED", x1 + 6.0F, card_y + 3.5F, 6.5F, p.muted,
            kW1 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 5.8F);
        StackText neut_txt;
        neut_txt.AppendU32(dossier.npcs_neutralized);
        neut_txt.AppendChar('/');
        neut_txt.AppendU32(dossier.npcs_total);
        DrawIpcaTextFitted(s, neut_txt.View(), x1 + 6.0F, card_y + 14.5F, 8.8F, p.gold,
            kW1 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 6.2F);

        // Card 2: Elapsed MM:SS
        FillRoundedRectAa(s, x2, card_y, kW2, kCardH, 3.0F, tile_bg, WithAlpha(p.border, 150U), 1.0F);
        DrawIpcaTextRgba8(s, "ELAPSED", x2 + 6.0F, card_y + 3.5F, 6.5F, p.muted, 0.12F, false);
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
        DrawIpcaTextFitted(s, time_txt.View(), x2 + 6.0F, card_y + 14.5F, 8.8F, p.ink,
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
        DrawIpcaTextRgba8(s, "ARMOR", ax, lbl_y, 7.0F, p.armor_blue, 0.12F, false);
        DrawIpcaTextRgba8(s, armor_val.View(), ax + col_w - av_w, lbl_y, 7.2F, p.ink, 0.10F, false);
        DrawAngledParallelogramBarAa(s, ax, bar_y, col_w - 8.0F, 9.0F, 5.0F, armor_frac,
            p.armor_blue, track_col, WithAlpha(p.electric_blue, 195U));

        StackText health_val;
        health_val.AppendU32(health_pct);
        health_val.AppendChar('%');
        const float hv_w = MeasureIpcaTextWidth(health_val.View(), 7.2F, 0.10F);
        DrawIpcaTextRgba8(s, "HEALTH", hx, lbl_y, 7.0F, p.health_crimson, 0.12F, false);
        DrawIpcaTextRgba8(s, health_val.View(), hx + col_w - hv_w, lbl_y, 7.2F, p.ink, 0.10F, false);
        DrawAngledParallelogramBarAa(s, hx, bar_y, col_w - 8.0F, 9.0F, 5.0F, health_frac,
            p.health_crimson, track_col, WithAlpha(p.electric_blue, 195U));
    }
    DrawLineAa(s, ix, dy + 160.0F, ir, dy + 160.0F, 1.0F, div_col);

    // Section 3: WEAPON PROFILE (<slot> // <class>, GUN badge, ammo, RPM / DMG / RNG).
    DrawIpcaTextRgba8(s, "03 // WEAPON PROFILE", ix, dy + 166.0F, 7.2F, eyebrow_col, 0.14F, false);
    if (dossier.weapon_curve_from_gun)
    {
        const float gw = MeasureIpcaTextWidth("GUN", 7.2F, 0.14F);
        const float pill_w = gw + 12.0F;
        const float pill_x = ir - pill_w;
        const float pill_y = dy + 164.5F;
        FillRoundedRectAa(s, pill_x, pill_y, pill_w, 14.0F, 2.5F,
            high_contrast ? Rgba8{20U, 20U, 0U, 250U} : Rgba8{14U, 46U, 72U, 228U},
            p.cyan_bright, 1.0F);
        DrawIpcaTextRgba8(s, "GUN", pill_x + 6.0F, pill_y + 3.4F, 7.2F, p.gold, 0.14F, false);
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
            : (dossier.ammo_in_magazine <= 3U ? p.amber_warn : p.gold);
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
        DrawIpcaTextFitted(s, wpn_txt.View(), ix, dy + 183.0F, 8.6F, p.ink, wpn_max_w, 0.12F,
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
                WithAlpha(p.border, 150U), 1.0F);
            DrawIpcaTextRgba8(s, label, bx + 6.0F, box_y + 3.0F, 6.5F, p.muted, 0.12F, false);
            DrawIpcaTextFitted(s, value, bx + 6.0F, box_y + 13.5F, 8.6F, val_col,
                kBoxW - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, 6.2F);
        };

        StackText rpm_txt;
        if (dossier.weapon_rpm > 0U)
            rpm_txt.AppendU32(dossier.weapon_rpm);
        else
            rpm_txt.Append("--");
        draw_curve_box(ix, "RPM", rpm_txt.View(), p.cyan_bright);

        StackText dmg_txt;
        if (dossier.weapon_damage > 0U)
            dmg_txt.AppendU32(dossier.weapon_damage);
        else
            dmg_txt.Append("--");
        draw_curve_box(ix + kBoxW + kGap, "DMG", dmg_txt.View(), p.ink);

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
        draw_curve_box(ix + (kBoxW + kGap) * 2.0F, "RNG", rng_txt.View(), p.ink);
    }
    DrawLineAa(s, ix, dy + 232.0F, ir, dy + 232.0F, 1.0F, div_col);

    // Section 4: OPERATIVE (BODY X/12 // HEAD Y/12 + Co-Op LAN status pill).
    DrawIpcaTextRgba8(s, "04 // OPERATIVE", ix, dy + 238.0F, 7.2F, eyebrow_col, 0.14F, false);
    {
        const std::uint32_t var_count = std::max<std::uint32_t>(1U, dossier.agent_variant_count);
        const std::uint32_t body_var =
            std::clamp<std::uint32_t>(dossier.agent_body_variant, 1U, var_count);
        const std::uint32_t head_var =
            std::clamp<std::uint32_t>(dossier.agent_head_variant, 1U, var_count);

        const float strip_y = dy + 251.0F;
        FillRoundedRectAa(s, ix, strip_y, iw, 24.0F, 3.0F, tile_bg, WithAlpha(p.border, 150U), 1.0F);
        StackText op_txt;
        op_txt.Append("BODY ");
        op_txt.AppendU32(body_var);
        op_txt.AppendChar('/');
        op_txt.AppendU32(var_count);
        op_txt.Append("  //  HEAD ");
        op_txt.AppendU32(head_var);
        op_txt.AppendChar('/');
        op_txt.AppendU32(var_count);
        DrawIpcaTextFitted(s, op_txt.View(), ix + 8.0F, strip_y + 7.8F, 8.4F, p.ink,
            iw - 16.0F, 0.12F, false, {0U, 0U, 0U, 0U}, 6.4F);
    }

    {
        const float pill_y = dy + 281.5F;
        DrawIpcaTextRgba8(s, "SQUAD LINK", ix, pill_y + 5.5F, 7.4F, p.muted, 0.12F, false);

        const bool coop_active = dossier.coop_is_host || dossier.coop_peer_count > 0U;
        StackText coop_txt;
        if (!coop_active)
        {
            coop_txt.Append("SOLO");
        }
        else if (dossier.coop_is_host)
        {
            coop_txt.Append("CO-OP HOST +");
            coop_txt.AppendU32(dossier.coop_peer_count);
        }
        else
        {
            coop_txt.Append("CO-OP PEER +");
            coop_txt.AppendU32(dossier.coop_peer_count);
        }

        const float cw = MeasureIpcaTextWidth(coop_txt.View(), 8.0F, 0.12F);
        const float dot_pad = coop_active ? 10.0F : 0.0F;
        const float pill_w = std::min(iw - 84.0F, cw + 14.0F + dot_pad);
        const float pill_x = ir - pill_w;
        const Rgba8 pill_bg = coop_active
            ? (high_contrast ? Rgba8{20U, 20U, 0U, 255U} : Rgba8{12U, 46U, 66U, 232U})
            : tile_bg;
        const Rgba8 pill_bd = coop_active ? p.cyan_bright : WithAlpha(p.border, 175U);
        const Rgba8 pill_fg = coop_active
            ? (high_contrast ? p.gold : p.cyan_bright)
            : (high_contrast ? p.ink : p.muted);
        FillRoundedRectAa(s, pill_x, pill_y, pill_w, 19.0F, 3.0F, pill_bg, pill_bd, 1.1F);
        if (coop_active)
        {
            const Rgba8 dot_col = dossier.coop_peer_count > 0U ? p.green_ok : p.cyan_bright;
            DrawFilledCircleAa(s, pill_x + 8.5F, pill_y + 9.5F, 2.5F, dot_col);
        }
        DrawIpcaTextFitted(s, coop_txt.View(), pill_x + 7.0F + dot_pad, pill_y + 5.5F, 8.0F,
            pill_fg, pill_w - 14.0F - dot_pad, 0.12F, false, {0U, 0U, 0U, 0U}, 6.2F);
    }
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
        const bool show_dossier = data.dossier.available && fw >= 580.0F && fh >= 420.0F;
        const float menu_w = show_dossier ? 256.0F : content_w;

        for (std::size_t i = 0U; i < kOptionCount; ++i)
        {
            const float row_y = 74.0F + static_cast<float>(i) * 39.0F;
            const auto opt = static_cast<PcPauseMenuOption>(i);
            const bool is_selected = (i == selected);
            const bool is_disabled =
                (opt == PcPauseMenuOption::Movies && !data.movies_available);

            if (is_selected)
            {
                DrawIpcaSelectionBrackets(s, 24.0F, row_y, menu_w, 34.0F, data.high_contrast);
            }
            else
            {
                FillRoundedRectAa(s, 24.0F, row_y, menu_w, 34.0F, 3.0F, p.row_bg,
                    WithAlpha(is_disabled ? p.dimmed : p.border, 160U), 1.0F);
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
                s, 292.0F, 74.0F, 324.0F, 314.0F, data.dossier, data.high_contrast);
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
