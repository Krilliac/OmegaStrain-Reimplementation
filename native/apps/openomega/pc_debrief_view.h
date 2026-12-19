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
inline constexpr std::uint32_t kPcDebriefWidth = 640U;
inline constexpr std::uint32_t kPcDebriefHeight = 448U;

struct PcDebriefSummary
{
    std::string level_code;
    std::string location_label;
    std::uint32_t elapsed_ms = 0U;
    std::uint32_t best_time_ms = 0U;
    std::uint32_t shots_fired = 0U;
    std::uint32_t shots_hit = 0U;
    std::uint32_t npcs_neutralized = 0U;
    std::uint32_t total_npcs = 0U;
    std::uint32_t objectives_completed = 0U;
    std::uint32_t objectives_total = 0U;
    std::uint32_t bonus_completed = 0U;
    std::uint32_t bonus_total = 0U;
    std::uint32_t damage_taken = 0U;
    bool has_next_mission = false;
    bool high_contrast = false;
    bool gamepad_mode = false;
    bool vanilla_style = false;
    VanillaBitmapFontView vanilla_font{};
};

namespace pc_debrief_detail
{
struct DebriefRating
{
    char rank_letter = 'C';
    std::uint32_t score = 0U;
    std::uint32_t accuracy_percent = 0U;
    std::string_view designation = "MISSION LOGGED";
};

[[nodiscard]] inline DebriefRating EvaluateDebriefRating(const PcDebriefSummary& data) noexcept
{
    const std::uint32_t obj_pts = data.objectives_total == 0U
        ? 40U
        : static_cast<std::uint32_t>(
              (static_cast<std::uint64_t>(std::min(data.objectives_completed, data.objectives_total)) * 40ULL) /
              static_cast<std::uint64_t>(data.objectives_total));

    const std::uint32_t accuracy_pct = data.shots_fired == 0U
        ? 100U
        : static_cast<std::uint32_t>(
              (static_cast<std::uint64_t>(std::min(data.shots_hit, data.shots_fired)) * 100ULL) /
              static_cast<std::uint64_t>(data.shots_fired));
    const std::uint32_t acc_pts = (accuracy_pct * 25U) / 100U;

    const std::uint32_t dmg_pts = data.damage_taken >= 125U
        ? 0U
        : 25U - (data.damage_taken * 25U) / 125U;

    std::uint32_t bonus_pts = 10U;
    if (data.bonus_total > 0U)
    {
        bonus_pts = static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(std::min(data.bonus_completed, data.bonus_total)) * 10ULL) /
            static_cast<std::uint64_t>(data.bonus_total));
    }
    else if (data.total_npcs > 0U)
    {
        bonus_pts = static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(std::min(data.npcs_neutralized, data.total_npcs)) * 10ULL) /
            static_cast<std::uint64_t>(data.total_npcs));
    }

    const std::uint32_t total_score = std::min(100U, obj_pts + acc_pts + dmg_pts + bonus_pts);
    if (total_score >= 88U)
        return DebriefRating{'S', total_score, accuracy_pct, "ELITE OPERATIVE"};
    if (total_score >= 70U)
        return DebriefRating{'A', total_score, accuracy_pct, "FIELD SPECIALIST"};
    if (total_score >= 50U)
        return DebriefRating{'B', total_score, accuracy_pct, "AGENT CLEARED"};
    return DebriefRating{'C', total_score, accuracy_pct, "MISSION LOGGED"};
}

inline void AppendDurationMs(ipca_ui::StackText& out, const std::uint32_t ms) noexcept
{
    const std::uint32_t total_sec = ms / 1000U;
    const std::uint32_t mins = total_sec / 60U;
    const std::uint32_t secs = total_sec % 60U;
    const std::uint32_t centis = (ms % 1000U) / 10U;
    if (mins < 100U)
        out.AppendTwoDigits(mins);
    else
        out.AppendU32(mins);
    out.AppendChar(':');
    out.AppendTwoDigits(secs);
    out.AppendChar('.');
    out.AppendTwoDigits(centis);
}

inline void DrawCenteredText(const ipca_ui::Rgba8Surface s, const std::string_view text,
    const float center_x, const float y, const float pixel_height, const ipca_ui::Rgba8 color,
    const float tracking = 0.14F, const bool drop_shadow = true,
    const ipca_ui::Rgba8 glow_color = {0U, 0U, 0U, 0U},
    const bool vanilla_mode = false,
    const VanillaBitmapFontView& vanilla_font = {},
    const float max_width = 0.0F) noexcept
{
    if (vanilla_mode && vanilla_font.valid())
    {
        const float raw_w = MeasureVanillaBitmapTextWidth(vanilla_font, text, pixel_height, 1.0F);
        const float eff_w = (max_width > 0.0F) ? std::min(raw_w, max_width) : raw_w;
        DrawVanillaBitmapTextRgba8(s, vanilla_font, text, center_x - eff_w * 0.5F, y, pixel_height,
            color, drop_shadow, glow_color, max_width);
        return;
    }
    const float tw = ipca_ui::MeasureIpcaTextWidth(text, pixel_height, tracking);
    const float draw_w = (max_width > 0.0F) ? std::min(tw, max_width) : tw;
    ipca_ui::DrawIpcaTextRgba8(s, text, center_x - draw_w * 0.5F, y, pixel_height, color,
        tracking, drop_shadow, glow_color, max_width > 0.0F ? max_width : 1.0e6F);
}

inline void DrawDebriefText(const ipca_ui::Rgba8Surface s, const std::string_view text,
    const float x, const float y, const float pixel_height, const ipca_ui::Rgba8 color,
    const float tracking, const bool drop_shadow, const ipca_ui::Rgba8 glow_color,
    const float max_width, const bool vanilla_mode,
    const VanillaBitmapFontView& vanilla_font) noexcept
{
    if (vanilla_mode && vanilla_font.valid())
    {
        DrawVanillaBitmapTextRgba8(s, vanilla_font, text, x, y, pixel_height, color,
            drop_shadow, glow_color, max_width);
        return;
    }
    ipca_ui::DrawIpcaTextRgba8(s, text, x, y, pixel_height, color, tracking, drop_shadow,
        glow_color, max_width > 0.0F ? max_width : 1.0e6F);
}

[[nodiscard]] inline float DrawVanillaDebriefKeyPill(const ipca_ui::Rgba8Surface s,
    const float x, const float y, const std::string_view key_text,
    const std::string_view action_text, const VanillaBitmapFontView& vanilla_font) noexcept
{
    using namespace ipca_ui;
    constexpr float kKeyH = 8.5F;
    const float key_w = vanilla_font.valid()
        ? MeasureVanillaBitmapTextWidth(vanilla_font, key_text, kKeyH, 1.0F)
        : MeasureIpcaTextWidth(key_text, kKeyH, 0.14F);
    const float pill_w = key_w + 10.0F;
    FillRoundedRectAa(s, x, y, pill_w, 15.0F, 2.0F, Rgba8{12U, 34U, 82U, 236U},
        Rgba8{62U, 140U, 255U, 235U}, 1.0F);
    DrawDebriefText(s, key_text, x + 5.0F, y + 3.2F, kKeyH, Rgba8{255U, 217U, 51U, 255U},
        0.14F, false, {0U, 0U, 0U, 0U}, pill_w - 6.0F, true, vanilla_font);
    float next_x = x + pill_w + 5.0F;
    if (!action_text.empty())
    {
        const float act_w = vanilla_font.valid()
            ? MeasureVanillaBitmapTextWidth(vanilla_font, action_text, kKeyH, 1.0F)
            : MeasureIpcaTextWidth(action_text, kKeyH, 0.14F);
        DrawDebriefText(s, action_text, next_x, y + 3.2F, kKeyH, Rgba8{240U, 246U, 255U, 255U},
            0.14F, false, {0U, 0U, 0U, 0U}, 140.0F, true, vanilla_font);
        next_x += std::min(act_w, 140.0F) + 12.0F;
    }
    return next_x;
}
} // namespace pc_debrief_detail

// [game/main/render thread; pure, allocation-free] Rasterizes the 640x448 translucent
// IPCA After-Action Dossier overlay designed to composite over the live 3D scene with
// alpha_blend = true. Trailing bytes past width * height * 4 are never modified.
template <typename GlyphFn>
inline void RasterizePcDebriefRgba8(std::span<std::uint8_t> rgba8_out,
    const std::uint32_t width, const std::uint32_t height,
    const PcDebriefSummary& data, GlyphFn&& glyph_fn) noexcept
{
    (void)glyph_fn;
    using namespace ipca_ui;
    const Rgba8Surface s = MakeSurface(rgba8_out, width, height);
    if (!s.valid())
        return;

    const bool hc = data.high_contrast;
    const bool vanilla_mode = data.vanilla_style && !hc;
    const IpcaPalette p = IpcaPalette::Make(hc);
    const Rgba8 ps2_cobalt{34U, 106U, 236U, 255U};
    const Rgba8 ps2_cobalt_bright{72U, 148U, 255U, 255U};
    const Rgba8 ps2_gold{255U, 217U, 51U, 255U};
    const Rgba8 ps2_white{240U, 246U, 255U, 255U};
    const Rgba8 ps2_muted{154U, 186U, 230U, 255U};
    const Rgba8 ui_ink = vanilla_mode ? ps2_white : p.ink;
    const Rgba8 ui_muted = vanilla_mode ? ps2_muted : p.muted;
    const Rgba8 ui_gold = vanilla_mode ? ps2_gold : p.gold;
    const Rgba8 ui_accent = vanilla_mode ? ps2_cobalt_bright : p.cyan_bright;
    const Rgba8 ui_border = vanilla_mode ? ps2_cobalt : p.border;
    const Rgba8 ui_row_bg = vanilla_mode ? Rgba8{8U, 19U, 46U, 214U} : p.row_bg;
    const Rgba8 ui_card_bg = vanilla_mode ? Rgba8{9U, 21U, 50U, 222U} : p.card_bg;
    const pc_debrief_detail::DebriefRating rating = pc_debrief_detail::EvaluateDebriefRating(data);

    // 1. Translucent outer vignette so the live 3D world breathes softly around the dossier.
    const float inv_hw = 2.0F / std::max(1.0F, static_cast<float>(width));
    const float inv_hh = 2.0F / std::max(1.0F, static_cast<float>(height));
    for (std::uint32_t py = 0U; py < height; ++py)
    {
        const float ny = (static_cast<float>(py) + 0.5F) * inv_hh - 1.0F;
        const float ny2 = ny * ny;
        for (std::uint32_t px = 0U; px < width; ++px)
        {
            const std::size_t off =
                (static_cast<std::size_t>(py) * width + static_cast<std::size_t>(px)) * 4U;
            if (hc)
            {
                s.data[off + 0U] = 0U;
                s.data[off + 1U] = 0U;
                s.data[off + 2U] = 0U;
                s.data[off + 3U] = 212U;
            }
            else if (vanilla_mode)
            {
                const float nx = (static_cast<float>(px) + 0.5F) * inv_hw - 1.0F;
                const float edge_t = std::clamp(0.5F * (nx * nx + ny2), 0.0F, 1.0F);
                s.data[off + 0U] = 3U;
                s.data[off + 1U] = 7U;
                s.data[off + 2U] = 22U;
                s.data[off + 3U] = ClampByte(120.0F + edge_t * 62.0F);
            }
            else
            {
                const float nx = (static_cast<float>(px) + 0.5F) * inv_hw - 1.0F;
                const float edge_t = std::clamp(0.5F * (nx * nx + ny2), 0.0F, 1.0F);
                s.data[off + 0U] = 4U;
                s.data[off + 1U] = 10U;
                s.data[off + 2U] = 20U;
                s.data[off + 3U] = ClampByte(114.0F + edge_t * 58.0F);
            }
        }
    }

    // 2. Main translucent dossier frame.
    constexpr float kPanelX = 22.0F;
    constexpr float kPanelY = 16.0F;
    constexpr float kPanelW = 596.0F;
    constexpr float kPanelH = 416.0F;
    const Rgba8 header_accent = hc
        ? p.gold
        : (vanilla_mode ? ps2_cobalt_bright : LerpColor(p.electric_blue, p.green_ok, 0.42F));
    const Rgba8 header_glow = WithAlpha(header_accent, hc ? 140U : 125U);

    if (!hc)
    {
        FillRoundedRectAa(s, kPanelX + 3.0F, kPanelY + 4.0F, kPanelW, kPanelH,
            vanilla_mode ? 3.0F : 7.0F, Rgba8{2U, 5U, 12U, 110U});
    }
    if (vanilla_mode)
    {
        FillRoundedRectAa(s, kPanelX, kPanelY, kPanelW, kPanelH, 2.5F,
            Rgba8{6U, 14U, 36U, 192U}, WithAlpha(ps2_cobalt, 225U), 1.4F);
        vanilla_fnt_detail::DrawPs2CobaltMatrixGrid(s, static_cast<int>(kPanelX + 4.0F),
            static_cast<int>(kPanelY + 60.0F), static_cast<int>(kPanelW - 8.0F),
            static_cast<int>(kPanelH - 64.0F), 16);
        vanilla_fnt_detail::DrawPs2CobaltRule(s, kPanelX + 2.0F, kPanelX + kPanelW - 2.0F, kPanelY + 1.5F, 1.6F, 2.4F);
        vanilla_fnt_detail::DrawPs2CobaltRule(s, kPanelX + 2.0F, kPanelX + kPanelW - 2.0F, kPanelY + kPanelH - 1.5F, 1.6F, 2.4F);
    }
    else
    {
        FillRoundedRectAa(s, kPanelX, kPanelY, kPanelW, kPanelH, 6.0F,
            hc ? Rgba8{0U, 0U, 0U, 232U} : Rgba8{9U, 20U, 36U, 174U},
            WithAlpha(p.electric_blue, hc ? 255U : 215U), 1.5F);
        DrawIpcaScanlines(s, static_cast<int>(kPanelX + 4.0F), static_cast<int>(kPanelY + 60.0F),
            static_cast<int>(kPanelW - 8.0F), static_cast<int>(kPanelH - 64.0F), hc, 4, 14U);
        DrawIpcaCornerBrackets(s, kPanelX - 2.0F, kPanelY - 2.0F, kPanelW + 4.0F, kPanelH + 4.0F,
            16.0F, p.cyan_bright, p.electric_glow, 1.8F, 2.2F);
    }

    // 3. Glowing header banner.
    constexpr float kHdrX = 24.0F;
    constexpr float kHdrY = 18.0F;
    constexpr float kHdrW = 592.0F;
    constexpr float kHdrH = 58.0F;
    {
        const int hx0 = std::max(0, static_cast<int>(kHdrX));
        const int hy0 = std::max(0, static_cast<int>(kHdrY));
        const int hx1 = std::min(static_cast<int>(s.width), static_cast<int>(kHdrX + kHdrW));
        const int hy1 = std::min(static_cast<int>(s.height), static_cast<int>(kHdrY + kHdrH));
        for (int py = hy0; py < hy1; ++py)
        {
            const float v = static_cast<float>(py - hy0) / kHdrH;
            const Rgba8 row_col = hc
                ? Rgba8{0U, 0U, 0U, 245U}
                : (vanilla_mode
                        ? LerpColor(Rgba8{12U, 36U, 88U, 224U}, Rgba8{6U, 16U, 42U, 214U}, v)
                        : LerpColor(Rgba8{14U, 46U, 74U, 215U}, Rgba8{9U, 22U, 38U, 204U}, v));
            for (int px = hx0; px < hx1; ++px)
                BlendPixelRgba8(s, px, py, row_col, 1.0F);
        }

        // Mission-complete ribbon at top-right of header.
        if (vanilla_mode)
        {
            FillRoundedRectAa(s, 480.0F, 22.0F, 122.0F, 20.0F, 2.0F,
                Rgba8{16U, 44U, 102U, 228U}, ps2_gold, 1.1F);
            pc_debrief_detail::DrawCenteredText(s, "OPS COMPLETE", 541.0F, 27.5F, 8.5F,
                ps2_gold, 0.13F, false, {0U, 0U, 0U, 0U}, true, data.vanilla_font, 114.0F);
            vanilla_fnt_detail::DrawPs2CobaltRule(s, kHdrX, kHdrX + kHdrW, kHdrY + 1.5F, 1.5F, 2.4F);
            vanilla_fnt_detail::DrawPs2CobaltRule(s, kHdrX, kHdrX + kHdrW, kHdrY + kHdrH - 1.5F, 1.8F, 2.8F);
        }
        else
        {
            const Rgba8 slash_fill = hc ? Rgba8{36U, 36U, 0U, 240U} : Rgba8{18U, 72U, 64U, 216U};
            DrawFilledTriangleAa(s, 474.0F, 22.0F, 488.0F, 22.0F, 474.0F, 44.0F,
                WithAlpha(header_accent, hc ? 200U : 110U));
            DrawAngledParallelogramBarAa(s, 478.0F, 22.0F, 122.0F, 20.0F, 8.0F, 1.0F,
                slash_fill, slash_fill, hc ? p.gold : p.green_ok);
            DrawIpcaTextRgba8(s, "OPS COMPLETE", 495.0F, 27.5F, 8.5F,
                hc ? p.gold : p.green_ok, 0.13F, false);

            DrawLineAa(s, kHdrX, kHdrY + 1.5F, kHdrX + kHdrW, kHdrY + 1.5F, 1.5F,
                header_accent, header_glow, 2.2F);
            DrawLineAa(s, kHdrX, kHdrY + kHdrH - 1.5F, kHdrX + kHdrW, kHdrY + kHdrH - 1.5F, 1.6F,
                p.electric_blue, p.electric_glow, 2.4F);
            DrawLineAa(s, kHdrX + 9.0F, kHdrY + 9.0F, kHdrX + 9.0F, kHdrY + kHdrH - 9.0F, 3.2F,
                hc ? p.gold : p.green_ok, header_glow, 2.4F);
        }

        pc_debrief_detail::DrawDebriefText(s, "MISSION ACCOMPLISHED // IPCA DEBRIEF", 42.0F, 26.5F,
            11.8F, ui_ink, 0.13F, true, WithAlpha(header_accent, 110U), 430.0F,
            vanilla_mode, data.vanilla_font);

        StackText subtitle;
        subtitle.Append("SECTOR: ");
        if (!data.location_label.empty())
        {
            subtitle.Append(data.location_label);
            if (!data.level_code.empty())
            {
                subtitle.Append("  //  ");
                subtitle.Append(data.level_code);
            }
        }
        else if (!data.level_code.empty())
        {
            subtitle.Append(data.level_code);
        }
        else
        {
            subtitle.Append("CLASSIFIED OPERATION");
        }
        pc_debrief_detail::DrawDebriefText(s, subtitle.View(), 42.0F, 50.5F, 9.0F,
            vanilla_mode ? Rgba8{146U, 194U, 255U, 255U} : p.cyan_bright, 0.15F, false,
            {0U, 0U, 0U, 0U}, 556.0F, vanilla_mode, data.vanilla_font);
    }

    // 4. Mission Timing & Record Strip.
    {
        constexpr float kTx = 36.0F;
        constexpr float kTy = 84.0F;
        constexpr float kTw = 568.0F;
        constexpr float kTh = 36.0F;
        FillRoundedRectAa(s, kTx, kTy, kTw, kTh, vanilla_mode ? 2.0F : 3.5F, ui_row_bg,
            WithAlpha(ui_border, 195U), 1.0F);
        if (vanilla_mode)
            vanilla_fnt_detail::DrawPs2CobaltRule(s, kTx + 2.0F, kTx + kTw - 2.0F, kTy + 1.0F, 1.2F, 1.8F);
        else
            FillRectBlend(s, static_cast<int>(kTx), static_cast<int>(kTy + 4.0F), 3,
                static_cast<int>(kTh - 8.0F), p.cyan_bright);

        pc_debrief_detail::DrawDebriefText(s, "MISSION TIME", kTx + 14.0F, kTy + 5.5F, 7.5F,
            ui_muted, 0.14F, false, {0U, 0U, 0U, 0U}, 170.0F, vanilla_mode, data.vanilla_font);
        StackText elapsed_str;
        pc_debrief_detail::AppendDurationMs(elapsed_str, data.elapsed_ms);
        pc_debrief_detail::DrawDebriefText(s, elapsed_str.View(), kTx + 14.0F, kTy + 17.0F, 12.5F,
            ui_ink, 0.14F, true, WithAlpha(vanilla_mode ? ps2_cobalt_bright : p.electric_blue, 70U),
            174.0F, vanilla_mode, data.vanilla_font);

        DrawLineAa(s, kTx + 196.0F, kTy + 7.0F, kTx + 196.0F, kTy + kTh - 7.0F, 1.0F,
            WithAlpha(ui_border, 150U));

        pc_debrief_detail::DrawDebriefText(s, "BEST TIME", kTx + 210.0F, kTy + 5.5F, 7.5F,
            ui_muted, 0.14F, false, {0U, 0U, 0U, 0U}, 170.0F, vanilla_mode, data.vanilla_font);
        StackText best_str;
        if (data.best_time_ms > 0U)
            pc_debrief_detail::AppendDurationMs(best_str, data.best_time_ms);
        else
            best_str.Append("--:--.--");
        pc_debrief_detail::DrawDebriefText(s, best_str.View(), kTx + 210.0F, kTy + 17.0F, 12.5F,
            ui_accent, 0.14F, false, {0U, 0U, 0U, 0U}, 198.0F, vanilla_mode, data.vanilla_font);

        const bool is_new_record =
            data.elapsed_ms > 0U && (data.best_time_ms == 0U || data.elapsed_ms <= data.best_time_ms);
        const Rgba8 badge_fill = is_new_record
            ? (hc ? Rgba8{40U, 40U, 0U, 245U}
                  : (vanilla_mode ? Rgba8{24U, 44U, 92U, 232U} : Rgba8{56U, 46U, 16U, 224U}))
            : (hc ? Rgba8{16U, 16U, 16U, 240U}
                  : (vanilla_mode ? Rgba8{10U, 24U, 58U, 224U} : Rgba8{14U, 34U, 54U, 220U}));
        const Rgba8 badge_border = is_new_record ? ui_gold : (vanilla_mode ? ps2_cobalt_bright : p.electric_blue);
        FillRoundedRectAa(s, kTx + 422.0F, kTy + 8.0F, 136.0F, 20.0F, vanilla_mode ? 2.0F : 3.0F,
            badge_fill, badge_border, 1.1F);
        pc_debrief_detail::DrawCenteredText(s,
            is_new_record ? "NEW RECORD" : "TIME LOGGED",
            kTx + 490.0F, kTy + 13.5F, 8.5F, is_new_record ? ui_gold : ui_accent,
            0.14F, false, {0U, 0U, 0U, 0U}, vanilla_mode, data.vanilla_font, 126.0F);
    }

    // 5. Two-Column Telemetry Cards (2x2 Grid, x=36..428, y=128..358).
    const auto draw_card_shell = [&](const float x, const float y, const float w, const float h,
                                     const Rgba8 accent) noexcept {
        FillRoundedRectAa(s, x, y, w, h, vanilla_mode ? 2.0F : 4.0F, ui_card_bg,
            WithAlpha(ui_border, 195U), 1.0F);
        if (vanilla_mode)
        {
            vanilla_fnt_detail::DrawPs2CobaltRule(s, x + 2.0F, x + w - 2.0F, y + 1.2F, 1.2F, 1.8F);
        }
        else
        {
            DrawLineAa(s, x + 4.0F, y + 1.0F, x + w - 4.0F, y + 1.0F, 1.2F, WithAlpha(accent, 210U));
            FillRectBlend(s, static_cast<int>(x), static_cast<int>(y + 6.0F), 3, 22, accent);
        }
    };
    const Rgba8 bar_track = hc
        ? Rgba8{18U, 18U, 18U, 235U}
        : (vanilla_mode ? Rgba8{5U, 11U, 28U, 225U} : Rgba8{8U, 16U, 28U, 220U});

    // Card (0,0): Objectives + Bonus badge.
    {
        constexpr float cx = 36.0F;
        constexpr float cy = 128.0F;
        constexpr float cw = 190.0F;
        constexpr float ch = 110.0F;
        const bool all_primary =
            data.objectives_total == 0U || data.objectives_completed >= data.objectives_total;
        const Rgba8 accent = all_primary ? p.green_ok : (vanilla_mode ? ps2_gold : p.amber_warn);
        draw_card_shell(cx, cy, cw, ch, accent);
        pc_debrief_detail::DrawDebriefText(s, "OBJECTIVES", cx + 12.0F, cy + 10.0F, 8.5F,
            vanilla_mode ? ui_accent : accent, 0.15F, false, {0U, 0U, 0U, 0U}, 166.0F,
            vanilla_mode, data.vanilla_font);

        StackText obj_val;
        obj_val.AppendU32(data.objectives_completed);
        obj_val.Append(" / ");
        obj_val.AppendU32(data.objectives_total);
        pc_debrief_detail::DrawDebriefText(s, obj_val.View(), cx + 12.0F, cy + 27.0F, 16.0F,
            ui_ink, 0.12F, true, {0U, 0U, 0U, 0U}, 166.0F, vanilla_mode, data.vanilla_font);

        const float obj_frac = data.objectives_total == 0U
            ? 1.0F
            : static_cast<float>(std::min(data.objectives_completed, data.objectives_total)) /
                  static_cast<float>(data.objectives_total);
        DrawAngledParallelogramBarAa(s, cx + 12.0F, cy + 54.0F, 156.0F, 9.0F, 6.0F, obj_frac,
            accent, bar_track, WithAlpha(vanilla_mode ? ps2_cobalt_bright : accent, 195U));

        // Bonus objective badge pill.
        const bool bonus_all = data.bonus_total > 0U && data.bonus_completed >= data.bonus_total;
        const Rgba8 b_fill = bonus_all
            ? (hc ? Rgba8{32U, 32U, 0U, 245U}
                  : (vanilla_mode ? Rgba8{16U, 42U, 88U, 228U} : Rgba8{18U, 56U, 46U, 224U}))
            : (hc ? Rgba8{14U, 14U, 14U, 240U}
                  : (vanilla_mode ? Rgba8{10U, 24U, 58U, 220U} : Rgba8{14U, 30U, 48U, 215U}));
        const Rgba8 b_border = bonus_all ? ui_gold : WithAlpha(ui_border, 190U);
        FillRoundedRectAa(s, cx + 12.0F, cy + 74.0F, 164.0F, 23.0F, vanilla_mode ? 2.0F : 3.0F,
            b_fill, b_border, 1.0F);
        StackText bonus_txt;
        if (data.bonus_total > 0U)
        {
            bonus_txt.Append("BONUS ");
            bonus_txt.AppendU32(data.bonus_completed);
            bonus_txt.AppendChar('/');
            bonus_txt.AppendU32(data.bonus_total);
            if (bonus_all)
                bonus_txt.Append(" CLEAR");
        }
        else
        {
            bonus_txt.Append("PRIMARY OPS CLEAR");
        }
        pc_debrief_detail::DrawCenteredText(s, bonus_txt.View(), cx + 94.0F, cy + 81.0F, 8.5F,
            bonus_all ? ui_gold : ui_accent, 0.12F, false, {0U, 0U, 0U, 0U},
            vanilla_mode, data.vanilla_font, 154.0F);
    }

    // Card (1,0): Accuracy % progress bar + Hits/Shots.
    {
        constexpr float cx = 238.0F;
        constexpr float cy = 128.0F;
        constexpr float cw = 190.0F;
        constexpr float ch = 110.0F;
        const Rgba8 accent = rating.accuracy_percent >= 75U ? ui_accent : (vanilla_mode ? ps2_cobalt : p.electric_blue);
        draw_card_shell(cx, cy, cw, ch, accent);
        pc_debrief_detail::DrawDebriefText(s, "ACCURACY", cx + 12.0F, cy + 10.0F, 8.5F, accent,
            0.15F, false, {0U, 0U, 0U, 0U}, 166.0F, vanilla_mode, data.vanilla_font);

        StackText acc_val;
        acc_val.AppendU32(rating.accuracy_percent);
        acc_val.AppendChar('%');
        pc_debrief_detail::DrawDebriefText(s, acc_val.View(), cx + 12.0F, cy + 27.0F, 16.0F,
            rating.accuracy_percent >= 80U ? ui_gold : ui_ink, 0.12F, true,
            {0U, 0U, 0U, 0U}, 166.0F, vanilla_mode, data.vanilla_font);

        const float acc_frac = static_cast<float>(rating.accuracy_percent) / 100.0F;
        DrawAngledParallelogramBarAa(s, cx + 12.0F, cy + 54.0F, 156.0F, 9.0F, 6.0F, acc_frac,
            rating.accuracy_percent >= 80U ? ui_gold : ui_accent, bar_track,
            WithAlpha(accent, 195U));

        StackText shots_txt;
        if (data.shots_fired == 0U)
        {
            shots_txt.Append("STEALTH // 0 SHOTS");
        }
        else
        {
            shots_txt.Append("HITS ");
            shots_txt.AppendU32(data.shots_hit);
            shots_txt.Append(" / ");
            shots_txt.AppendU32(data.shots_fired);
            shots_txt.Append(" SHOTS");
        }
        pc_debrief_detail::DrawDebriefText(s, shots_txt.View(), cx + 12.0F, cy + 80.0F, 8.5F,
            data.shots_fired == 0U ? p.green_ok : ui_muted, 0.12F, false, {0U, 0U, 0U, 0U}, 168.0F,
            vanilla_mode, data.vanilla_font);
    }

    // Card (0,1): Hostiles Neutralized.
    {
        constexpr float cx = 36.0F;
        constexpr float cy = 248.0F;
        constexpr float cw = 190.0F;
        constexpr float ch = 110.0F;
        const Rgba8 accent = vanilla_mode ? ps2_gold : p.amber_warn;
        draw_card_shell(cx, cy, cw, ch, accent);
        pc_debrief_detail::DrawDebriefText(s, "NEUTRALIZED", cx + 12.0F, cy + 10.0F, 8.5F,
            vanilla_mode ? ui_accent : accent, 0.15F, false, {0U, 0U, 0U, 0U}, 166.0F,
            vanilla_mode, data.vanilla_font);

        StackText npc_val;
        npc_val.AppendU32(data.npcs_neutralized);
        if (data.total_npcs > 0U)
        {
            npc_val.Append(" / ");
            npc_val.AppendU32(data.total_npcs);
        }
        pc_debrief_detail::DrawDebriefText(s, npc_val.View(), cx + 12.0F, cy + 27.0F, 16.0F,
            ui_ink, 0.12F, true, {0U, 0U, 0U, 0U}, 166.0F, vanilla_mode, data.vanilla_font);

        const float npc_frac = data.total_npcs == 0U
            ? (data.npcs_neutralized > 0U ? 1.0F : 0.0F)
            : static_cast<float>(std::min(data.npcs_neutralized, data.total_npcs)) /
                  static_cast<float>(data.total_npcs);
        DrawAngledParallelogramBarAa(s, cx + 12.0F, cy + 54.0F, 156.0F, 9.0F, 6.0F, npc_frac,
            accent, bar_track, WithAlpha(vanilla_mode ? ps2_cobalt_bright : accent, 195U));

        pc_debrief_detail::DrawDebriefText(s, "HOSTILES ENGAGED", cx + 12.0F, cy + 80.0F, 8.5F,
            ui_muted, 0.12F, false, {0U, 0U, 0U, 0U}, 168.0F, vanilla_mode, data.vanilla_font);
    }

    // Card (1,1): Damage Taken.
    {
        constexpr float cx = 238.0F;
        constexpr float cy = 248.0F;
        constexpr float cw = 190.0F;
        constexpr float ch = 110.0F;
        const bool untouched = data.damage_taken == 0U;
        const Rgba8 accent = untouched
            ? p.green_ok
            : (data.damage_taken <= 40U
                    ? (vanilla_mode ? Rgba8{36U, 118U, 224U, 255U} : p.armor_blue)
                    : (vanilla_mode ? Rgba8{204U, 36U, 32U, 255U} : p.health_crimson));
        draw_card_shell(cx, cy, cw, ch, accent);
        pc_debrief_detail::DrawDebriefText(s, "DAMAGE TAKEN", cx + 12.0F, cy + 10.0F, 8.5F,
            vanilla_mode ? ui_accent : accent, 0.15F, false, {0U, 0U, 0U, 0U}, 166.0F,
            vanilla_mode, data.vanilla_font);

        StackText dmg_val;
        dmg_val.AppendU32(data.damage_taken);
        dmg_val.Append(" HP");
        pc_debrief_detail::DrawDebriefText(s, dmg_val.View(), cx + 12.0F, cy + 27.0F, 16.0F,
            untouched ? p.green_ok : ui_ink, 0.12F, true, {0U, 0U, 0U, 0U}, 166.0F,
            vanilla_mode, data.vanilla_font);

        // Integrity remaining gauge (full green when 0 damage taken).
        const float integrity_frac =
            1.0F - static_cast<float>(std::min(data.damage_taken, 100U)) / 100.0F;
        DrawAngledParallelogramBarAa(s, cx + 12.0F, cy + 54.0F, 156.0F, 9.0F, 6.0F, integrity_frac,
            accent, bar_track, WithAlpha(vanilla_mode ? ps2_cobalt_bright : accent, 195U));

        const std::string_view dmg_note = untouched
            ? "UNTOUCHED // GHOST"
            : (data.damage_taken <= 40U ? "LIGHT CONTACT" : "HEAVY RESISTANCE");
        pc_debrief_detail::DrawDebriefText(s, dmg_note, cx + 12.0F, cy + 80.0F, 8.5F,
            untouched ? p.green_ok : ui_muted, 0.12F, false, {0U, 0U, 0U, 0U}, 168.0F,
            vanilla_mode, data.vanilla_font);
    }

    // 6. Tactical Rank Medallion Card (S / A / B / C inside glowing circular arc emblem).
    {
        constexpr float rx = 440.0F;
        constexpr float ry = 128.0F;
        constexpr float rw = 164.0F;
        constexpr float rh = 230.0F;
        constexpr float mcx = rx + rw * 0.5F;
        constexpr float mcy = 224.0F;

        Rgba8 rank_col = vanilla_mode ? ps2_gold : p.amber_warn;
        if (rating.rank_letter == 'S')
            rank_col = ui_gold;
        else if (rating.rank_letter == 'A')
            rank_col = p.green_ok;
        else if (rating.rank_letter == 'B')
            rank_col = ui_accent;
        const Rgba8 rank_glow = WithAlpha(rank_col, hc ? 175U : 155U);

        FillRoundedRectAa(s, rx, ry, rw, rh, vanilla_mode ? 2.0F : 4.0F, ui_card_bg,
            WithAlpha(vanilla_mode ? ps2_cobalt_bright : rank_col, hc ? 255U : 190U), 1.2F);
        if (vanilla_mode)
        {
            vanilla_fnt_detail::DrawPs2CobaltRule(s, rx + 2.0F, rx + rw - 2.0F, ry + 1.2F, 1.3F, 2.0F);
            vanilla_fnt_detail::DrawPs2CobaltRule(s, rx + 2.0F, rx + rw - 2.0F, ry + rh - 1.2F, 1.3F, 2.0F);
        }
        else
        {
            DrawIpcaCornerBrackets(s, rx + 4.0F, ry + 4.0F, rw - 8.0F, rh - 8.0F, 10.0F,
                rank_col, WithAlpha(rank_col, 95U), 1.3F, 1.5F);
        }
        pc_debrief_detail::DrawCenteredText(s, "TACTICAL RANK", mcx, ry + 11.0F, 8.5F,
            ui_accent, 0.16F, false, {0U, 0U, 0U, 0U}, vanilla_mode, data.vanilla_font, rw - 16.0F);

        // Recessed dark medallion core disc.
        DrawFilledCircleAa(s, mcx, mcy, 44.0F,
            hc ? Rgba8{0U, 0U, 0U, 245U}
               : (vanilla_mode ? Rgba8{5U, 10U, 24U, 232U} : Rgba8{6U, 14U, 26U, 224U}));

        // Twin outer tactical telemetry arcs.
        const Rgba8 outer_arc = WithAlpha(vanilla_mode ? ps2_cobalt_bright : p.electric_blue, hc ? 220U : 150U);
        DrawGlowingArcAa(s, mcx, mcy, 52.0F, -0.82F * kPi, -0.18F * kPi, 1.3F,
            outer_arc, WithAlpha(vanilla_mode ? ps2_cobalt : p.electric_blue, 70U), 1.8F);
        DrawGlowingArcAa(s, mcx, mcy, 52.0F, 0.18F * kPi, 0.82F * kPi, 1.3F,
            outer_arc, WithAlpha(vanilla_mode ? ps2_cobalt : p.electric_blue, 70U), 1.8F);

        // Background track ring + score-swept glowing rank arc.
        DrawGlowingCircleRingAa(s, mcx, mcy, 45.0F, 2.6F, WithAlpha(ui_border, 120U),
            {0U, 0U, 0U, 0U}, 0.0F);
        if (rating.score >= 100U)
        {
            DrawGlowingCircleRingAa(s, mcx, mcy, 45.0F, 3.2F, rank_col, rank_glow, 5.2F);
        }
        else
        {
            const float sweep =
                std::clamp(static_cast<float>(rating.score) / 100.0F, 0.18F, 0.99F) * 2.0F * kPi;
            DrawGlowingArcAa(s, mcx, mcy, 45.0F, -0.5F * kPi, -0.5F * kPi + sweep, 3.2F,
                rank_col, rank_glow, 5.2F);
        }
        DrawGlowingCircleRingAa(s, mcx, mcy, 36.5F, 1.0F, WithAlpha(rank_col, 130U),
            {0U, 0U, 0U, 0U}, 0.0F);

        // Large glowing rank letter centered in the emblem.
        const std::array<char, 1U> rank_chars{rating.rank_letter};
        const std::string_view rank_sv(rank_chars.data(), 1U);
        const float letter_h = 38.0F;
        if (vanilla_mode && data.vanilla_font.valid())
        {
            const float vw = MeasureVanillaBitmapTextWidth(data.vanilla_font, rank_sv, letter_h, 0.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, rank_sv,
                mcx - vw * 0.5F, mcy - letter_h * 0.5F, letter_h, rank_col, true, rank_glow, 64.0F);
        }
        else
        {
            // 6-unit glyph body on 10-unit vertical grid centers optically on mcx.
            const float visual_w = 6.0F * (letter_h / 10.0F);
            DrawIpcaTextRgba8(s, rank_sv, mcx - visual_w * 0.5F, mcy - letter_h * 0.5F,
                letter_h, rank_col, 0.0F, true, rank_glow);
        }

        pc_debrief_detail::DrawCenteredText(s, rating.designation, mcx, 289.0F, 9.0F,
            rank_col, 0.13F, false, {0U, 0U, 0U, 0U}, vanilla_mode, data.vanilla_font, rw - 14.0F);

        FillRoundedRectAa(s, rx + 12.0F, 309.0F, rw - 24.0F, 22.0F, vanilla_mode ? 2.0F : 3.0F,
            ui_row_bg, WithAlpha(vanilla_mode ? ps2_cobalt_bright : rank_col, 185U), 1.0F);
        StackText score_txt;
        score_txt.Append("RATING ");
        score_txt.AppendU32(rating.score);
        score_txt.Append(" / 100");
        pc_debrief_detail::DrawCenteredText(s, score_txt.View(), mcx, 315.5F, 8.5F,
            ui_ink, 0.12F, false, {0U, 0U, 0U, 0U}, vanilla_mode, data.vanilla_font, rw - 30.0F);

        pc_debrief_detail::DrawCenteredText(s, "IPCA VERIFIED", mcx, 339.5F, 7.5F,
            ui_muted, 0.16F, false, {0U, 0U, 0U, 0U}, vanilla_mode, data.vanilla_font, rw - 16.0F);
    }

    // 7. Footer Key-Badge Pill Bar (keyboard or gamepad).
    {
        constexpr float fx = 36.0F;
        constexpr float fy = 368.0F;
        constexpr float fw = 568.0F;
        constexpr float fh = 44.0F;
        FillRoundedRectAa(s, fx, fy, fw, fh, vanilla_mode ? 2.0F : 4.0F, ui_row_bg,
            WithAlpha(vanilla_mode ? ps2_cobalt_bright : p.electric_blue, 195U), 1.1F);
        if (vanilla_mode)
            vanilla_fnt_detail::DrawPs2CobaltRule(s, fx + 2.0F, fx + fw - 2.0F, fy + 1.0F, 1.2F, 2.0F);

        const std::string_view primary_act =
            data.has_next_mission ? "NEXT MISSION" : "BRIEFING";
        float kx = fx + 18.0F;
        if (vanilla_mode)
        {
            if (data.gamepad_mode)
            {
                kx = pc_debrief_detail::DrawVanillaDebriefKeyPill(
                    s, kx, fy + 14.5F, "SOUTH", primary_act, data.vanilla_font);
                kx = pc_debrief_detail::DrawVanillaDebriefKeyPill(
                    s, kx, fy + 14.5F, "WEST", "REPLAY", data.vanilla_font);
                (void)pc_debrief_detail::DrawVanillaDebriefKeyPill(
                    s, kx, fy + 14.5F, "EAST", "BRIEFING", data.vanilla_font);
            }
            else
            {
                kx = pc_debrief_detail::DrawVanillaDebriefKeyPill(
                    s, kx, fy + 14.5F, "ENTER", primary_act, data.vanilla_font);
                kx = pc_debrief_detail::DrawVanillaDebriefKeyPill(
                    s, kx, fy + 14.5F, "R", "REPLAY", data.vanilla_font);
                (void)pc_debrief_detail::DrawVanillaDebriefKeyPill(
                    s, kx, fy + 14.5F, "ESC", "BRIEFING", data.vanilla_font);
            }
        }
        else if (data.gamepad_mode)
        {
            kx = DrawIpcaKeyLegendPill(s, kx, fy + 14.5F, "SOUTH", primary_act, hc);
            kx = DrawIpcaKeyLegendPill(s, kx, fy + 14.5F, "WEST", "REPLAY", hc);
            (void)DrawIpcaKeyLegendPill(s, kx, fy + 14.5F, "EAST", "BRIEFING", hc);
        }
        else
        {
            kx = DrawIpcaKeyLegendPill(s, kx, fy + 14.5F, "ENTER", primary_act, hc);
            kx = DrawIpcaKeyLegendPill(s, kx, fy + 14.5F, "R", "REPLAY", hc);
            (void)DrawIpcaKeyLegendPill(s, kx, fy + 14.5F, "ESC", "BRIEFING", hc);
        }
    }
}
} // namespace omega::app
