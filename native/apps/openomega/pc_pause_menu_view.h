#pragma once

#include "ipca_ui_theme.h"
#include "vanilla_fnt_text_renderer.h"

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
    bool vanilla_style = false;
    VanillaBitmapFontView vanilla_font{};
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

inline void DrawPs2VanillaHeaderBanner(const ipca_ui::Rgba8Surface s,
    const float x, const float y, const float width, const float height,
    const std::string_view title, const std::string_view subtitle,
    const VanillaBitmapFontView& vanilla_font) noexcept
{
    using namespace ipca_ui;
    if (!s.valid() || width <= 0.0F || height <= 0.0F)
        return;
    const int x0 = std::max(0, static_cast<int>(x));
    const int y0 = std::max(0, static_cast<int>(y));
    const int x1 = std::min(static_cast<int>(s.width), static_cast<int>(x + width));
    const int y1 = std::min(static_cast<int>(s.height), static_cast<int>(y + height));
    for (int py = y0; py < y1; ++py)
    {
        const float t = static_cast<float>(py - y0) / std::max(1.0F, height);
        const Rgba8 row_col = LerpColor(Rgba8{12U, 34U, 84U, 236U}, Rgba8{6U, 15U, 40U, 228U}, t);
        for (int px = x0; px < x1; ++px)
            BlendPixelRgba8(s, px, py, row_col, 1.0F);
    }
    vanilla_fnt_detail::DrawPs2CobaltRule(s, x, x + width, y + 1.5F, 1.5F, 2.4F);
    vanilla_fnt_detail::DrawPs2CobaltRule(s, x, x + width, y + height - 1.5F, 1.8F, 2.8F);

    if (!title.empty())
    {
        DrawPauseUiText(s, title, x + 16.0F, y + 8.5F, 15.5F, Rgba8{242U, 248U, 255U, 255U},
            std::max(16.0F, width - 32.0F), 0.14F, true, Rgba8{48U, 126U, 255U, 110U},
            true, vanilla_font, 10.0F);
    }
    if (!subtitle.empty())
    {
        DrawPauseUiText(s, subtitle, x + 16.0F, y + 31.0F, 9.5F, Rgba8{146U, 194U, 255U, 255U},
            std::max(16.0F, width - 32.0F), 0.14F, false, {0U, 0U, 0U, 0U},
            true, vanilla_font, 7.0F);
    }
}

[[nodiscard]] inline float DrawPs2VanillaKeyLegendPill(const ipca_ui::Rgba8Surface s,
    const float x, const float y, const std::string_view key_text,
    const std::string_view action_text, const VanillaBitmapFontView& vanilla_font,
    const float max_right_x = 606.0F) noexcept
{
    using namespace ipca_ui;
    if (!s.valid() || x >= max_right_x - 16.0F)
        return x;
    constexpr float kKeyH = 8.5F;
    const float key_w = MeasurePauseUiTextWidth(key_text, kKeyH, 0.14F, true, vanilla_font);
    const float pill_w = std::min(key_w + 10.0F, std::max(18.0F, max_right_x - x));
    constexpr float kPillH = 15.0F;
    FillRoundedRectAa(s, x, y, pill_w, kPillH, 2.0F, Rgba8{12U, 34U, 82U, 236U},
        Rgba8{62U, 140U, 255U, 235U}, 1.0F);
    DrawPauseUiText(s, key_text, x + 5.0F, y + 3.2F, kKeyH, Rgba8{255U, 217U, 51U, 255U},
        std::max(8.0F, pill_w - 10.0F), 0.14F, false, {0U, 0U, 0U, 0U}, true, vanilla_font, 6.0F);

    float next_x = x + pill_w + 5.0F;
    if (!action_text.empty() && next_x < max_right_x - 8.0F)
    {
        const float avail = max_right_x - next_x;
        const float act_w = std::min(
            avail, MeasurePauseUiTextWidth(action_text, kKeyH, 0.14F, true, vanilla_font));
        DrawPauseUiText(s, action_text, next_x, y + 3.2F, kKeyH, Rgba8{240U, 246U, 255U, 255U},
            avail, 0.14F, false, {0U, 0U, 0U, 0U}, true, vanilla_font, 6.0F);
        next_x += act_w + 11.0F;
    }
    return next_x;
}

inline void DrawPauseMissionDossier(const ipca_ui::Rgba8Surface s,
    const float dx, const float dy, const float dw, const float dh,
    const PcPauseMissionDossier& dossier, const bool high_contrast,
    const bool vanilla_mode = false,
    const VanillaBitmapFontView& vanilla_font = {}) noexcept
{
    using namespace ipca_ui;
    const IpcaPalette p = IpcaPalette::Make(high_contrast);
    const Rgba8 ps2_cobalt{34U, 106U, 236U, 255U};
    const Rgba8 ps2_cobalt_bright{72U, 148U, 255U, 255U};
    const Rgba8 ps2_gold{255U, 217U, 51U, 255U};
    const Rgba8 ps2_white{240U, 246U, 255U, 255U};
    const Rgba8 ps2_muted{154U, 186U, 230U, 255U};

    const Rgba8 dossier_bg = high_contrast
        ? Rgba8{0U, 0U, 0U, 250U}
        : (vanilla_mode ? Rgba8{6U, 14U, 36U, 228U} : Rgba8{10U, 21U, 38U, 224U});
    const Rgba8 tile_bg = high_contrast
        ? Rgba8{12U, 12U, 12U, 250U}
        : (vanilla_mode ? Rgba8{9U, 21U, 52U, 216U} : Rgba8{14U, 29U, 50U, 212U});
    const Rgba8 track_col = high_contrast
        ? Rgba8{20U, 20U, 20U, 240U}
        : (vanilla_mode ? Rgba8{5U, 11U, 28U, 220U} : Rgba8{8U, 17U, 31U, 215U});
    const Rgba8 accent_line = vanilla_mode ? ps2_cobalt_bright : p.electric_blue;
    const Rgba8 border_col = vanilla_mode ? ps2_cobalt : p.border;
    const Rgba8 div_col = high_contrast ? WithAlpha(p.border, 190U) : WithAlpha(border_col, 145U);
    const Rgba8 eyebrow_col = high_contrast ? p.gold : (vanilla_mode ? ps2_muted : p.muted);
    const Rgba8 primary_ink = vanilla_mode ? ps2_white : p.ink;
    const Rgba8 gold_col = vanilla_mode ? ps2_gold : p.gold;
    const Rgba8 accent_fg = vanilla_mode ? ps2_cobalt_bright : p.cyan_bright;
    const Rgba8 armor_col = vanilla_mode ? Rgba8{36U, 118U, 224U, 255U} : p.armor_blue;
    const Rgba8 health_col = vanilla_mode ? Rgba8{204U, 36U, 32U, 255U} : p.health_crimson;

    if (vanilla_mode)
    {
        FillRoundedRectAa(s, dx, dy, dw, dh, 2.0F, dossier_bg, WithAlpha(ps2_cobalt, 210U), 1.2F);
        vanilla_fnt_detail::DrawPs2CobaltMatrixGrid(s, static_cast<int>(dx + 2.0F),
            static_cast<int>(dy + 2.0F), static_cast<int>(dw - 4.0F), static_cast<int>(dh - 4.0F), 16);
        vanilla_fnt_detail::DrawPs2CobaltRule(s, dx + 2.0F, dx + dw - 2.0F, dy + 1.5F, 1.4F, 2.0F);
        vanilla_fnt_detail::DrawPs2CobaltRule(s, dx + 2.0F, dx + dw - 2.0F, dy + dh - 1.5F, 1.4F, 2.0F);
    }
    else
    {
        FillRoundedRectAa(s, dx, dy, dw, dh, 4.0F, dossier_bg, WithAlpha(p.electric_blue, 190U), 1.2F);
        DrawIpcaScanlines(s, static_cast<int>(dx + 2.0F), static_cast<int>(dy + 2.0F),
            static_cast<int>(dw - 4.0F), static_cast<int>(dh - 4.0F), high_contrast, 3, 14U);
        DrawIpcaCornerBrackets(s, dx + 2.0F, dy + 2.0F, dw - 4.0F, dh - 4.0F, 10.0F,
            p.cyan_bright, WithAlpha(p.electric_glow, 110U), 1.6F, 1.8F);
    }

    const float ix = dx + 14.0F;
    const float ir = dx + dw - 14.0F;
    const float iw = ir - ix;

    // Header strip inside dossier card.
    const Rgba8 hdr_bg = high_contrast
        ? Rgba8{20U, 20U, 0U, 255U}
        : (vanilla_mode ? Rgba8{12U, 34U, 82U, 224U} : Rgba8{16U, 40U, 72U, 216U});
    FillRoundedRectAa(s, dx + 4.0F, dy + 4.0F, dw - 8.0F, 20.0F, vanilla_mode ? 1.5F : 2.5F, hdr_bg);
    if (!vanilla_mode)
        DrawLineAa(s, dx + 9.0F, dy + 8.0F, dx + 9.0F, dy + 20.0F, 2.2F, p.cyan_bright);
    DrawPauseUiText(s, "TACTICAL MISSION DOSSIER", ix + 2.0F, dy + 9.6F, 8.8F,
        high_contrast ? p.gold : (vanilla_mode ? ps2_gold : p.cyan_bright),
        iw - 54.0F, 0.14F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 6.2F);

    // Live indicator on right edge of header strip.
    const float live_w = MeasurePauseUiTextWidth("LIVE", 7.4F, 0.14F, vanilla_mode, vanilla_font);
    const float live_x = ir - live_w;
    DrawFilledCircleAa(s, live_x - 6.5F, dy + 14.0F, 2.4F, p.green_ok);
    DrawPauseUiText(s, "LIVE", live_x, dy + 10.3F, 7.4F, p.green_ok,
        std::max(24.0F, live_w + 2.0F), 0.14F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 6.0F);
    if (vanilla_mode)
        vanilla_fnt_detail::DrawPs2CobaltRule(s, ix, ir, dy + 26.0F, 1.1F, 1.8F);
    else
        DrawLineAa(s, ix, dy + 26.0F, ir, dy + 26.0F, 1.0F, WithAlpha(p.electric_blue, 150U));

    // Section 1: MISSION STATUS (stage header, objective progress bar, BONUS badge).
    DrawPauseUiText(s, "01 // MISSION STATUS", ix, dy + 32.0F, 7.2F, eyebrow_col,
        iw - 120.0F, 0.14F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 5.8F);
    {
        StackText bonus_txt;
        Rgba8 bonus_fg = eyebrow_col;
        Rgba8 bonus_bg = tile_bg;
        Rgba8 bonus_bd = WithAlpha(border_col, 170U);
        if (dossier.bonus_total == 0U)
        {
            bonus_txt.Append("BONUS NONE");
            bonus_fg = high_contrast ? p.muted : (vanilla_mode ? ps2_muted : p.dimmed);
        }
        else if (dossier.bonus_completed >= dossier.bonus_total)
        {
            bonus_txt.Append("BONUS DONE");
            bonus_fg = (high_contrast || vanilla_mode) ? gold_col : p.green_ok;
            bonus_bg = high_contrast ? Rgba8{20U, 20U, 0U, 250U}
                                     : (vanilla_mode ? Rgba8{14U, 42U, 78U, 230U}
                                                     : Rgba8{14U, 50U, 40U, 224U});
            bonus_bd = WithAlpha(vanilla_mode ? gold_col : p.green_ok, 220U);
        }
        else
        {
            bonus_txt.Append("BONUS ");
            bonus_txt.AppendU32(dossier.bonus_completed);
            bonus_txt.AppendChar('/');
            bonus_txt.AppendU32(dossier.bonus_total);
            bonus_fg = accent_fg;
            bonus_bg = high_contrast ? Rgba8{20U, 20U, 0U, 250U}
                                     : (vanilla_mode ? Rgba8{12U, 34U, 78U, 228U}
                                                     : Rgba8{14U, 34U, 58U, 224U});
            bonus_bd = WithAlpha(accent_fg, 210U);
        }
        const float bw = MeasurePauseUiTextWidth(bonus_txt.View(), 7.2F, 0.11F, vanilla_mode, vanilla_font);
        const float pill_w = std::min(118.0F, bw + 10.0F);
        const float pill_x = ir - pill_w;
        const float pill_y = dy + 29.5F;
        FillRoundedRectAa(s, pill_x, pill_y, pill_w, 14.0F, 2.5F, bonus_bg, bonus_bd, 1.0F);
        DrawPauseUiText(s, bonus_txt.View(), pill_x + 5.0F, pill_y + 3.4F, 7.2F, bonus_fg,
            pill_w - 10.0F, 0.11F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 5.6F);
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
        DrawPauseUiText(s, stage_line.View(), ix, dy + 47.0F, 9.2F, gold_col, iw, 0.12F, true,
            WithAlpha(accent_line, 60U), vanilla_mode, vanilla_font, 6.8F);
    }

    {
        StackText obj_txt;
        obj_txt.Append("OBJ ");
        obj_txt.AppendU32(dossier.objectives_completed);
        obj_txt.AppendChar('/');
        obj_txt.AppendU32(dossier.objectives_total);
        const float obj_w = MeasurePauseUiTextWidth(obj_txt.View(), 8.2F, 0.12F, vanilla_mode, vanilla_font);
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
        DrawPauseUiText(s, obj_txt.View(), ir - obj_w, bar_y + 0.5F, 8.2F,
            obj_done ? p.green_ok : primary_ink, reserved_obj_w + 2.0F, 0.12F, false,
            {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 6.0F);
    }
    DrawLineAa(s, ix, dy + 80.0F, ir, dy + 80.0F, 1.0F, div_col);

    // Section 2: COMBAT TELEMETRY (Accuracy, Neutralized, Elapsed, mini Armor + Health bars).
    DrawPauseUiText(s, "02 // COMBAT TELEMETRY", ix, dy + 86.0F, 7.2F, eyebrow_col,
        iw, 0.14F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 5.8F);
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
        DrawPauseUiText(s, "ACCURACY", x0 + 6.0F, card_y + 3.5F, 6.5F,
            vanilla_mode ? ps2_muted : p.muted, kW0 - 12.0F, 0.12F, false, {0U, 0U, 0U, 0U},
            vanilla_mode, vanilla_font, 5.5F);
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
        DrawPauseUiText(s, acc_txt.View(), x0 + 6.0F, card_y + 14.5F, 8.4F, accent_fg,
            kW0 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 6.2F);

        // Card 1: Neutralized
        FillRoundedRectAa(s, x1, card_y, kW1, kCardH, 3.0F, tile_bg, WithAlpha(border_col, 150U), 1.0F);
        DrawPauseUiText(s, "NEUTRALIZED", x1 + 6.0F, card_y + 3.5F, 6.5F,
            vanilla_mode ? ps2_muted : p.muted, kW1 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U},
            vanilla_mode, vanilla_font, 5.8F);
        StackText neut_txt;
        neut_txt.AppendU32(dossier.npcs_neutralized);
        neut_txt.AppendChar('/');
        neut_txt.AppendU32(dossier.npcs_total);
        DrawPauseUiText(s, neut_txt.View(), x1 + 6.0F, card_y + 14.5F, 8.8F, gold_col,
            kW1 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 6.2F);

        // Card 2: Elapsed MM:SS
        FillRoundedRectAa(s, x2, card_y, kW2, kCardH, 3.0F, tile_bg, WithAlpha(border_col, 150U), 1.0F);
        DrawPauseUiText(s, "ELAPSED", x2 + 6.0F, card_y + 3.5F, 6.5F,
            vanilla_mode ? ps2_muted : p.muted, kW2 - 12.0F, 0.12F, false, {0U, 0U, 0U, 0U},
            vanilla_mode, vanilla_font, 5.5F);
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
        DrawPauseUiText(s, time_txt.View(), x2 + 6.0F, card_y + 14.5F, 8.8F, primary_ink,
            kW2 - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 6.2F);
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
        const float av_w = MeasurePauseUiTextWidth(armor_val.View(), 7.2F, 0.10F, vanilla_mode, vanilla_font);
        DrawPauseUiText(s, "ARMOR", ax, lbl_y, 7.0F, armor_col, col_w - av_w - 6.0F, 0.12F, false,
            {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 5.8F);
        DrawPauseUiText(s, armor_val.View(), ax + col_w - av_w, lbl_y, 7.2F, primary_ink,
            av_w + 2.0F, 0.10F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 5.8F);
        DrawAngledParallelogramBarAa(s, ax, bar_y, col_w - 8.0F, 9.0F, 5.0F, armor_frac,
            armor_col, track_col, WithAlpha(accent_line, 195U));

        StackText health_val;
        health_val.AppendU32(health_pct);
        health_val.AppendChar('%');
        const float hv_w = MeasurePauseUiTextWidth(health_val.View(), 7.2F, 0.10F, vanilla_mode, vanilla_font);
        DrawPauseUiText(s, "HEALTH", hx, lbl_y, 7.0F, health_col, col_w - hv_w - 6.0F, 0.12F, false,
            {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 5.8F);
        DrawPauseUiText(s, health_val.View(), hx + col_w - hv_w, lbl_y, 7.2F, primary_ink,
            hv_w + 2.0F, 0.10F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 5.8F);
        DrawAngledParallelogramBarAa(s, hx, bar_y, col_w - 8.0F, 9.0F, 5.0F, health_frac,
            health_col, track_col, WithAlpha(accent_line, 195U));
    }
    DrawLineAa(s, ix, dy + 160.0F, ir, dy + 160.0F, 1.0F, div_col);

    // Section 3: WEAPON PROFILE (<slot> // <class>, GUN badge, ammo, RPM / DMG / RNG).
    DrawPauseUiText(s, "03 // WEAPON PROFILE", ix, dy + 166.0F, 7.2F, eyebrow_col,
        iw - 46.0F, 0.14F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 5.8F);
    if (dossier.weapon_curve_from_gun)
    {
        const float gw = MeasurePauseUiTextWidth("GUN", 7.2F, 0.14F, vanilla_mode, vanilla_font);
        const float pill_w = gw + 12.0F;
        const float pill_x = ir - pill_w;
        const float pill_y = dy + 164.5F;
        FillRoundedRectAa(s, pill_x, pill_y, pill_w, 14.0F, 2.5F,
            high_contrast ? Rgba8{20U, 20U, 0U, 250U}
                          : (vanilla_mode ? Rgba8{12U, 38U, 88U, 232U}
                                          : Rgba8{14U, 46U, 72U, 228U}),
            accent_fg, 1.0F);
        DrawPauseUiText(s, "GUN", pill_x + 6.0F, pill_y + 3.4F, 7.2F, gold_col,
            gw + 2.0F, 0.14F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 5.8F);
    }

    {
        StackText ammo_txt;
        ammo_txt.Append("AMMO ");
        ammo_txt.AppendU32(dossier.ammo_in_magazine);
        ammo_txt.AppendChar('/');
        ammo_txt.AppendU32(dossier.ammo_reserve);
        const float ammo_w = MeasurePauseUiTextWidth(ammo_txt.View(), 8.4F, 0.11F, vanilla_mode, vanilla_font);
        const float ammo_x = std::max(ix + 100.0F, ir - ammo_w);
        const Rgba8 ammo_col = dossier.ammo_in_magazine == 0U
            ? p.danger_red
            : (dossier.ammo_in_magazine <= 3U ? p.amber_warn : gold_col);
        DrawPauseUiText(s, ammo_txt.View(), ammo_x, dy + 183.0F, 8.4F, ammo_col,
            ir - ammo_x, 0.11F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 6.6F);

        StackText wpn_txt;
        wpn_txt.Append(dossier.active_slot_label.empty()
                           ? std::string_view{"PRIMARY"}
                           : std::string_view{dossier.active_slot_label});
        wpn_txt.Append(" // ");
        wpn_txt.Append(dossier.weapon_class_label.empty()
                           ? std::string_view{"STANDARD"}
                           : std::string_view{dossier.weapon_class_label});
        const float wpn_max_w = std::max(60.0F, ammo_x - ix - 10.0F);
        DrawPauseUiText(s, wpn_txt.View(), ix, dy + 183.0F, 8.6F, primary_ink, wpn_max_w, 0.12F,
            false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 6.5F);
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
            DrawPauseUiText(s, label, bx + 6.0F, box_y + 3.0F, 6.5F,
                vanilla_mode ? ps2_muted : p.muted, kBoxW - 12.0F, 0.12F, false, {0U, 0U, 0U, 0U},
                vanilla_mode, vanilla_font, 5.5F);
            DrawPauseUiText(s, value, bx + 6.0F, box_y + 13.5F, 8.6F, val_col,
                kBoxW - 12.0F, 0.10F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 6.2F);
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

    // Section 4: OPERATIVE (BODY X/12 // HEAD Y/12 + Co-Op LAN status pill).
    DrawPauseUiText(s, "04 // OPERATIVE", ix, dy + 238.0F, 7.2F, eyebrow_col,
        iw, 0.14F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 5.8F);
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
        DrawPauseUiText(s, op_txt.View(), ix + 8.0F, strip_y + 7.8F, 8.4F, primary_ink,
            iw - 16.0F, 0.12F, false, {0U, 0U, 0U, 0U}, vanilla_mode, vanilla_font, 6.4F);
    }

    {
        const float pill_y = dy + 281.5F;
        DrawPauseUiText(s, "SQUAD LINK", ix, pill_y + 5.5F, 7.4F,
            vanilla_mode ? ps2_muted : p.muted, 80.0F, 0.12F, false, {0U, 0U, 0U, 0U},
            vanilla_mode, vanilla_font, 5.8F);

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

        const float cw = MeasurePauseUiTextWidth(coop_txt.View(), 8.0F, 0.12F, vanilla_mode, vanilla_font);
        const float dot_pad = coop_active ? 10.0F : 0.0F;
        const float pill_w = std::min(iw - 84.0F, cw + 14.0F + dot_pad);
        const float pill_x = ir - pill_w;
        const Rgba8 pill_bg = coop_active
            ? (high_contrast ? Rgba8{20U, 20U, 0U, 255U}
                             : (vanilla_mode ? Rgba8{12U, 38U, 88U, 232U}
                                             : Rgba8{12U, 46U, 66U, 232U}))
            : tile_bg;
        const Rgba8 pill_bd = coop_active ? accent_fg : WithAlpha(border_col, 175U);
        const Rgba8 pill_fg = coop_active
            ? (high_contrast ? p.gold : (vanilla_mode ? gold_col : p.cyan_bright))
            : (high_contrast ? p.ink : (vanilla_mode ? ps2_muted : p.muted));
        FillRoundedRectAa(s, pill_x, pill_y, pill_w, 19.0F, 3.0F, pill_bg, pill_bd, 1.1F);
        if (coop_active)
        {
            const Rgba8 dot_col = dossier.coop_peer_count > 0U ? p.green_ok : accent_fg;
            DrawFilledCircleAa(s, pill_x + 8.5F, pill_y + 9.5F, 2.5F, dot_col);
        }
        DrawPauseUiText(s, coop_txt.View(), pill_x + 7.0F + dot_pad, pill_y + 5.5F, 8.0F,
            pill_fg, pill_w - 14.0F - dot_pad, 0.12F, false, {0U, 0U, 0U, 0U},
            vanilla_mode, vanilla_font, 6.2F);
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
    const bool vanilla_mode = data.vanilla_style && !data.high_contrast;
    const Rgba8 ps2_cobalt{34U, 106U, 236U, 255U};
    const Rgba8 ps2_cobalt_bright{72U, 148U, 255U, 255U};
    const Rgba8 ps2_gold{255U, 217U, 51U, 255U};
    const Rgba8 ps2_white{240U, 246U, 255U, 255U};

    ClearSurface(s, vanilla_mode ? Rgba8{4U, 9U, 24U, 216U} : p.backdrop_glass);

    const float fw = static_cast<float>(width);
    const float fh = static_cast<float>(height);
    const float content_w = fw > 48.0F ? (fw - 48.0F) : fw;

    if (fw > 24.0F && fh > 24.0F)
    {
        if (vanilla_mode)
        {
            FillRoundedRectAa(s, 12.0F, 12.0F, fw - 24.0F, fh - 24.0F, 2.0F,
                Rgba8{6U, 14U, 34U, 224U}, WithAlpha(ps2_cobalt, 220U), 1.4F);
            vanilla_fnt_detail::DrawPs2CobaltMatrixGrid(s, 14, 14,
                static_cast<int>(fw - 28.0F), static_cast<int>(fh - 28.0F), 16);
            vanilla_fnt_detail::DrawPs2CobaltRule(s, 14.0F, fw - 14.0F, 13.5F, 1.6F, 2.6F);
            vanilla_fnt_detail::DrawPs2CobaltRule(s, 14.0F, fw - 14.0F, fh - 13.5F, 1.6F, 2.6F);
        }
        else
        {
            FillRoundedRectAa(s, 12.0F, 12.0F, fw - 24.0F, fh - 24.0F, 5.0F,
                p.panel_glass, p.electric_blue, 1.5F);
        }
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
            if (vanilla_mode)
            {
                pc_pause_menu_detail::DrawPs2VanillaHeaderBanner(
                    s, 14.0F, 14.0F, fw - 28.0F, 50.0F, title.View(), subtitle.View(),
                    data.vanilla_font);
            }
            else
            {
                DrawIpcaHeaderBanner(
                    s, 14.0F, 14.0F, fw - 28.0F, 50.0F, title.View(), subtitle.View(), data.high_contrast);
            }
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

            if (vanilla_mode)
            {
                if (is_selected)
                {
                    // Classic 2004 PS2 cobalt highlight band + glowing royal-blue horizontal rules (no cyan brackets).
                    FillRoundedRectAa(s, 24.0F, row_y, menu_w, 34.0F, 1.5F,
                        Rgba8{18U, 52U, 126U, 214U});
                    vanilla_fnt_detail::DrawPs2CobaltRule(s, 24.0F, 24.0F + menu_w, row_y + 1.0F, 1.3F, 2.2F);
                    vanilla_fnt_detail::DrawPs2CobaltRule(s, 24.0F, 24.0F + menu_w, row_y + 33.0F, 1.3F, 2.2F);
                    const float dy_mid = row_y + 17.0F;
                    DrawFilledTriangleAa(s, 30.0F, dy_mid - 3.5F, 35.0F, dy_mid, 30.0F, dy_mid + 3.5F, ps2_gold);
                }
                else
                {
                    FillRoundedRectAa(s, 24.0F, row_y, menu_w, 34.0F, 1.5F,
                        Rgba8{8U, 19U, 46U, 174U},
                        WithAlpha(is_disabled ? Rgba8{72U, 88U, 120U, 255U} : ps2_cobalt, 115U), 0.9F);
                }
            }
            else if (is_selected)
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

            if (vanilla_mode)
            {
                const Rgba8 text_col = is_selected
                    ? ps2_gold
                    : (is_disabled ? Rgba8{104U, 122U, 154U, 255U} : ps2_white);
                const Rgba8 glow_col = is_selected ? Rgba8{48U, 126U, 255U, 95U} : Rgba8{0U, 0U, 0U, 0U};
                const float text_x = show_dossier ? 40.0F : 42.0F;
                const float text_h = show_dossier ? 10.0F : 13.0F;
                const float text_y = row_y + (34.0F - text_h) * 0.5F;
                pc_pause_menu_detail::DrawPauseUiText(s, line.View(), text_x, text_y, text_h,
                    text_col, menu_w - (text_x - 24.0F) - 10.0F, 0.13F, true, glow_col,
                    true, data.vanilla_font, 7.0F);
            }
            else
            {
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
        }

        if (show_dossier)
        {
            pc_pause_menu_detail::DrawPauseMissionDossier(
                s, 292.0F, 74.0F, 324.0F, 314.0F, data.dossier, data.high_contrast,
                vanilla_mode, data.vanilla_font);
        }

        if (height >= 428U)
        {
            const std::string_view ui_style_label =
                data.vanilla_style ? "UI: VANILLA" : "UI: CUSTOM";
            if (vanilla_mode)
            {
                FillRoundedRectAa(s, 24.0F, 398.0F, content_w, 28.0F, 1.5F,
                    Rgba8{8U, 19U, 46U, 218U});
                vanilla_fnt_detail::DrawPs2CobaltRule(s, 24.0F, 24.0F + content_w, 398.8F, 1.2F, 2.0F);
                float kx = 34.0F;
                kx = pc_pause_menu_detail::DrawPs2VanillaKeyLegendPill(
                    s, kx, 404.5F, "UP/DN", "SELECT", data.vanilla_font);
                kx = pc_pause_menu_detail::DrawPs2VanillaKeyLegendPill(
                    s, kx, 404.5F, "ENTER", "CONFIRM", data.vanilla_font);
                kx = pc_pause_menu_detail::DrawPs2VanillaKeyLegendPill(
                    s, kx, 404.5F, "P/ESC", "RESUME", data.vanilla_font);
                (void)pc_pause_menu_detail::DrawPs2VanillaKeyLegendPill(
                    s, kx, 404.5F, "TAB", ui_style_label, data.vanilla_font, 606.0F);
            }
            else
            {
                FillRoundedRectAa(s, 24.0F, 398.0F, content_w, 28.0F, 3.0F, p.row_bg,
                    WithAlpha(p.electric_blue, 175U), 1.0F);
                float kx = 34.0F;
                kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "UP/DN", "SELECT", data.high_contrast);
                kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "ENTER", "CONFIRM", data.high_contrast);
                kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "P/ESC", "RESUME", data.high_contrast);
                (void)DrawIpcaKeyLegendPill(s, kx, 404.5F, "TAB", ui_style_label, data.high_contrast);
            }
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
        if (vanilla_mode)
        {
            pc_pause_menu_detail::DrawPs2VanillaHeaderBanner(
                s, 14.0F, 14.0F, fw - 28.0F, 50.0F, ms_title.View(), ms_sub.View(),
                data.vanilla_font);
        }
        else
        {
            DrawIpcaHeaderBanner(
                s, 14.0F, 14.0F, fw - 28.0F, 50.0F, ms_title.View(), ms_sub.View(), data.high_contrast);
        }
    }

    if (data.missions.empty())
    {
        FillRoundedRectAa(s, 24.0F, 180.0F, content_w, 48.0F, vanilla_mode ? 2.0F : 4.0F,
            vanilla_mode ? Rgba8{8U, 19U, 46U, 200U} : p.row_bg,
            vanilla_mode ? ps2_cobalt : p.border, 1.2F);
        pc_pause_menu_detail::DrawPauseUiText(s, "NO MISSIONS AVAILABLE", 48.0F, 197.0F, 13.0F,
            vanilla_mode ? Rgba8{154U, 186U, 230U, 255U} : p.muted, content_w - 48.0F, 0.16F, true,
            {0U, 0U, 0U, 0U}, vanilla_mode, data.vanilla_font, 8.0F);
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

            if (vanilla_mode)
            {
                if (is_selected)
                {
                    FillRoundedRectAa(s, 24.0F, row_y, row_w, 28.0F, 1.5F,
                        Rgba8{18U, 52U, 126U, 214U});
                    vanilla_fnt_detail::DrawPs2CobaltRule(s, 24.0F, 24.0F + row_w, row_y + 1.0F, 1.2F, 2.0F);
                    vanilla_fnt_detail::DrawPs2CobaltRule(s, 24.0F, 24.0F + row_w, row_y + 27.0F, 1.2F, 2.0F);
                    const float dy_mid = row_y + 14.0F;
                    DrawFilledTriangleAa(s, 29.0F, dy_mid - 3.0F, 33.5F, dy_mid, 29.0F, dy_mid + 3.0F, ps2_gold);
                }
                else
                {
                    FillRoundedRectAa(s, 24.0F, row_y, row_w, 28.0F, 1.5F,
                        Rgba8{8U, 19U, 46U, 174U},
                        WithAlpha(is_active ? ps2_gold : (entry.completed ? p.green_ok : ps2_cobalt), 130U),
                        0.9F);
                }
            }
            else if (is_selected)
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
                ? (vanilla_mode ? ps2_gold : p.gold)
                : (is_active ? (vanilla_mode ? ps2_cobalt_bright : p.cyan_bright)
                             : (entry.completed ? p.green_ok : (vanilla_mode ? ps2_white : p.ink)));
            const float tag_w = pc_pause_menu_detail::MeasurePauseUiTextWidth(
                tag.View(), 9.5F, 0.12F, vanilla_mode, data.vanilla_font);
            const Rgba8 tag_col = is_selected
                ? (vanilla_mode ? ps2_gold : p.gold)
                : (is_active ? (vanilla_mode ? ps2_gold : p.amber_warn)
                             : (entry.completed ? p.green_ok
                                                : (vanilla_mode ? Rgba8{154U, 186U, 230U, 255U} : p.muted)));
            if (vanilla_mode)
            {
                pc_pause_menu_detail::DrawPauseUiText(s, line.View(), 38.0F, row_y + 8.5F, 11.0F,
                    main_col, std::max(40.0F, row_w - 170.0F), 0.14F, true,
                    is_selected ? Rgba8{48U, 126U, 255U, 95U} : Rgba8{0U, 0U, 0U, 0U},
                    true, data.vanilla_font, 7.5F);
                pc_pause_menu_detail::DrawPauseUiText(s, tag.View(),
                    std::max(38.0F, 24.0F + row_w - 14.0F - tag_w), row_y + 9.2F, 9.5F, tag_col,
                    tag_w + 4.0F, 0.12F, false, {0U, 0U, 0U, 0U}, true, data.vanilla_font, 7.0F);
            }
            else
            {
                DrawIpcaTextRgba8(s, line.View(), 38.0F, row_y + 8.5F, 11.0F, main_col, 0.14F, true,
                    is_selected ? WithAlpha(p.electric_blue, 95U) : Rgba8{0U, 0U, 0U, 0U},
                    std::max(40.0F, row_w - 170.0F));
                DrawIpcaTextRgba8(s, tag.View(), std::max(38.0F, 24.0F + row_w - 14.0F - tag_w),
                    row_y + 9.2F, 9.5F, tag_col, 0.12F, false);
            }
        }

        if (needs_scroll && width > 40U)
        {
            const float track_x = 24.0F + row_w + 6.0F;
            constexpr float kTrackY = 74.0F;
            constexpr float kTrackH = 307.0F;
            FillRoundedRectAa(s, track_x, kTrackY, 6.0F, kTrackH, 2.0F,
                vanilla_mode ? Rgba8{8U, 19U, 46U, 210U} : p.row_bg,
                vanilla_mode ? ps2_cobalt : p.border, 1.0F);
            const float thumb_h = std::max(24.0F,
                kTrackH * static_cast<float>(pc_pause_menu_detail::kVisibleMissionRows) /
                    static_cast<float>(total));
            const std::size_t max_start = total - pc_pause_menu_detail::kVisibleMissionRows;
            const float thumb_travel = std::max(0.0F, kTrackH - thumb_h);
            const float thumb_y = kTrackY +
                thumb_travel * (static_cast<float>(window_start) / static_cast<float>(max_start));
            FillRoundedRectAa(s, track_x + 1.0F, thumb_y, 4.0F, thumb_h, 1.5F,
                vanilla_mode ? ps2_cobalt_bright : p.cyan_bright);
        }
    }

    if (height >= 428U)
    {
        if (vanilla_mode)
        {
            FillRoundedRectAa(s, 24.0F, 398.0F, content_w, 28.0F, 1.5F, Rgba8{8U, 19U, 46U, 218U});
            vanilla_fnt_detail::DrawPs2CobaltRule(s, 24.0F, 24.0F + content_w, 398.8F, 1.2F, 2.0F);
            float kx = 34.0F;
            kx = pc_pause_menu_detail::DrawPs2VanillaKeyLegendPill(
                s, kx, 404.5F, "UP/DN", "SELECT", data.vanilla_font);
            kx = pc_pause_menu_detail::DrawPs2VanillaKeyLegendPill(
                s, kx, 404.5F, "ENTER", "DEPLOY", data.vanilla_font);
            (void)pc_pause_menu_detail::DrawPs2VanillaKeyLegendPill(
                s, kx, 404.5F, "ESC", "BACK", data.vanilla_font);
        }
        else
        {
            FillRoundedRectAa(s, 24.0F, 398.0F, content_w, 28.0F, 3.0F, p.row_bg,
                WithAlpha(p.electric_blue, 175U), 1.0F);
            float kx = 34.0F;
            kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "UP/DN", "SELECT", data.high_contrast);
            kx = DrawIpcaKeyLegendPill(s, kx, 404.5F, "ENTER", "DEPLOY", data.high_contrast);
            (void)DrawIpcaKeyLegendPill(s, kx, 404.5F, "ESC", "BACK", data.high_contrast);
        }
    }
}
} // namespace omega::app
