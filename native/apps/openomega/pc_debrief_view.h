#pragma once

#include "ipca_ui_theme.h"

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
    const ipca_ui::Rgba8 glow_color = {0U, 0U, 0U, 0U}) noexcept
{
    const float tw = ipca_ui::MeasureIpcaTextWidth(text, pixel_height, tracking);
    ipca_ui::DrawIpcaTextRgba8(s, text, center_x - tw * 0.5F, y, pixel_height, color,
        tracking, drop_shadow, glow_color);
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
    const IpcaPalette p = IpcaPalette::Make(hc);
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

    // 2. Main IPCA translucent glass dossier frame (inner composite alpha ~215).
    constexpr float kPanelX = 22.0F;
    constexpr float kPanelY = 16.0F;
    constexpr float kPanelW = 596.0F;
    constexpr float kPanelH = 416.0F;
    const Rgba8 header_accent = hc ? p.gold : LerpColor(p.electric_blue, p.green_ok, 0.42F);
    const Rgba8 header_glow = WithAlpha(header_accent, hc ? 140U : 125U);

    if (!hc)
    {
        FillRoundedRectAa(s, kPanelX + 3.0F, kPanelY + 4.0F, kPanelW, kPanelH, 7.0F,
            Rgba8{2U, 5U, 12U, 110U});
    }
    FillRoundedRectAa(s, kPanelX, kPanelY, kPanelW, kPanelH, 6.0F,
        hc ? Rgba8{0U, 0U, 0U, 232U} : Rgba8{9U, 20U, 36U, 174U},
        WithAlpha(p.electric_blue, hc ? 255U : 215U), 1.5F);
    DrawIpcaScanlines(s, static_cast<int>(kPanelX + 4.0F), static_cast<int>(kPanelY + 60.0F),
        static_cast<int>(kPanelW - 8.0F), static_cast<int>(kPanelH - 64.0F), hc, 4, 14U);
    DrawIpcaCornerBrackets(s, kPanelX - 2.0F, kPanelY - 2.0F, kPanelW + 4.0F, kPanelH + 4.0F,
        16.0F, p.cyan_bright, p.electric_glow, 1.8F, 2.2F);

    // 3. Angled glowing cyan/emerald IPCA header banner.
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
                : LerpColor(Rgba8{14U, 46U, 74U, 215U}, Rgba8{9U, 22U, 38U, 204U}, v);
            for (int px = hx0; px < hx1; ++px)
                BlendPixelRgba8(s, px, py, row_col, 1.0F);
        }

        // Angled emerald-cyan mission-complete ribbon at top-right of header.
        const Rgba8 slash_fill = hc ? Rgba8{36U, 36U, 0U, 240U} : Rgba8{18U, 72U, 64U, 216U};
        DrawFilledTriangleAa(s, 474.0F, 22.0F, 488.0F, 22.0F, 474.0F, 44.0F,
            WithAlpha(header_accent, hc ? 200U : 110U));
        DrawAngledParallelogramBarAa(s, 478.0F, 22.0F, 122.0F, 20.0F, 8.0F, 1.0F,
            slash_fill, slash_fill, hc ? p.gold : p.green_ok);
        DrawIpcaTextRgba8(s, "OPS COMPLETE", 495.0F, 27.5F, 8.5F,
            hc ? p.gold : p.green_ok, 0.13F, false);

        // Double glowing cyan/emerald header hairlines and vertical status pillar.
        DrawLineAa(s, kHdrX, kHdrY + 1.5F, kHdrX + kHdrW, kHdrY + 1.5F, 1.5F,
            header_accent, header_glow, 2.2F);
        DrawLineAa(s, kHdrX, kHdrY + kHdrH - 1.5F, kHdrX + kHdrW, kHdrY + kHdrH - 1.5F, 1.6F,
            p.electric_blue, p.electric_glow, 2.4F);
        DrawLineAa(s, kHdrX + 9.0F, kHdrY + 9.0F, kHdrX + 9.0F, kHdrY + kHdrH - 9.0F, 3.2F,
            hc ? p.gold : p.green_ok, header_glow, 2.4F);

        DrawIpcaTextRgba8(s, "MISSION ACCOMPLISHED // IPCA DEBRIEF", 42.0F, 26.5F, 11.8F,
            p.ink, 0.13F, true, WithAlpha(header_accent, 110U), 430.0F);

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
        DrawIpcaTextRgba8(s, subtitle.View(), 42.0F, 50.5F, 9.0F, p.cyan_bright, 0.15F, false,
            {0U, 0U, 0U, 0U}, 556.0F);
    }

    // 4. Mission Timing & Record Strip.
    {
        constexpr float kTx = 36.0F;
        constexpr float kTy = 84.0F;
        constexpr float kTw = 568.0F;
        constexpr float kTh = 36.0F;
        FillRoundedRectAa(s, kTx, kTy, kTw, kTh, 3.5F, p.row_bg,
            WithAlpha(p.border, 195U), 1.0F);
        FillRectBlend(s, static_cast<int>(kTx), static_cast<int>(kTy + 4.0F), 3,
            static_cast<int>(kTh - 8.0F), p.cyan_bright);

        DrawIpcaTextRgba8(s, "MISSION TIME", kTx + 14.0F, kTy + 5.5F, 7.5F, p.muted, 0.14F, false);
        StackText elapsed_str;
        pc_debrief_detail::AppendDurationMs(elapsed_str, data.elapsed_ms);
        DrawIpcaTextRgba8(s, elapsed_str.View(), kTx + 14.0F, kTy + 17.0F, 12.5F, p.ink,
            0.14F, true, WithAlpha(p.electric_blue, 70U));

        DrawLineAa(s, kTx + 196.0F, kTy + 7.0F, kTx + 196.0F, kTy + kTh - 7.0F, 1.0F,
            WithAlpha(p.border, 150U));

        DrawIpcaTextRgba8(s, "BEST TIME", kTx + 210.0F, kTy + 5.5F, 7.5F, p.muted, 0.14F, false);
        StackText best_str;
        if (data.best_time_ms > 0U)
            pc_debrief_detail::AppendDurationMs(best_str, data.best_time_ms);
        else
            best_str.Append("--:--.--");
        DrawIpcaTextRgba8(s, best_str.View(), kTx + 210.0F, kTy + 17.0F, 12.5F, p.cyan_bright,
            0.14F, false);

        const bool is_new_record =
            data.elapsed_ms > 0U && (data.best_time_ms == 0U || data.elapsed_ms <= data.best_time_ms);
        const Rgba8 badge_fill = is_new_record
            ? (hc ? Rgba8{40U, 40U, 0U, 245U} : Rgba8{56U, 46U, 16U, 224U})
            : (hc ? Rgba8{16U, 16U, 16U, 240U} : Rgba8{14U, 34U, 54U, 220U});
        const Rgba8 badge_border = is_new_record ? p.gold : p.electric_blue;
        FillRoundedRectAa(s, kTx + 422.0F, kTy + 8.0F, 136.0F, 20.0F, 3.0F,
            badge_fill, badge_border, 1.1F);
        pc_debrief_detail::DrawCenteredText(s,
            is_new_record ? "NEW RECORD" : "TIME LOGGED",
            kTx + 490.0F, kTy + 13.5F, 8.5F, is_new_record ? p.gold : p.cyan_bright,
            0.14F, false);
    }

    // 5. Two-Column Telemetry Cards (2x2 Grid, x=36..428, y=128..358).
    const auto draw_card_shell = [&](const float x, const float y, const float w, const float h,
                                     const Rgba8 accent) noexcept {
        FillRoundedRectAa(s, x, y, w, h, 4.0F, p.card_bg, WithAlpha(p.border, 195U), 1.0F);
        DrawLineAa(s, x + 4.0F, y + 1.0F, x + w - 4.0F, y + 1.0F, 1.2F, WithAlpha(accent, 210U));
        FillRectBlend(s, static_cast<int>(x), static_cast<int>(y + 6.0F), 3, 22, accent);
    };
    const Rgba8 bar_track = hc ? Rgba8{18U, 18U, 18U, 235U} : Rgba8{8U, 16U, 28U, 220U};

    // Card (0,0): Objectives + Bonus badge.
    {
        constexpr float cx = 36.0F;
        constexpr float cy = 128.0F;
        constexpr float cw = 190.0F;
        constexpr float ch = 110.0F;
        const bool all_primary =
            data.objectives_total == 0U || data.objectives_completed >= data.objectives_total;
        const Rgba8 accent = all_primary ? p.green_ok : p.amber_warn;
        draw_card_shell(cx, cy, cw, ch, accent);
        DrawIpcaTextRgba8(s, "OBJECTIVES", cx + 12.0F, cy + 10.0F, 8.5F, accent, 0.15F, false);

        StackText obj_val;
        obj_val.AppendU32(data.objectives_completed);
        obj_val.Append(" / ");
        obj_val.AppendU32(data.objectives_total);
        DrawIpcaTextRgba8(s, obj_val.View(), cx + 12.0F, cy + 27.0F, 16.0F, p.ink, 0.12F, true);

        const float obj_frac = data.objectives_total == 0U
            ? 1.0F
            : static_cast<float>(std::min(data.objectives_completed, data.objectives_total)) /
                  static_cast<float>(data.objectives_total);
        DrawAngledParallelogramBarAa(s, cx + 12.0F, cy + 54.0F, 156.0F, 9.0F, 6.0F, obj_frac,
            accent, bar_track, WithAlpha(accent, 195U));

        // Bonus objective badge pill.
        const bool bonus_all = data.bonus_total > 0U && data.bonus_completed >= data.bonus_total;
        const Rgba8 b_fill = bonus_all
            ? (hc ? Rgba8{32U, 32U, 0U, 245U} : Rgba8{18U, 56U, 46U, 224U})
            : (hc ? Rgba8{14U, 14U, 14U, 240U} : Rgba8{14U, 30U, 48U, 215U});
        const Rgba8 b_border = bonus_all ? p.gold : WithAlpha(p.border, 190U);
        FillRoundedRectAa(s, cx + 12.0F, cy + 74.0F, 164.0F, 23.0F, 3.0F, b_fill, b_border, 1.0F);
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
            bonus_all ? p.gold : p.cyan_bright, 0.12F, false);
    }

    // Card (1,0): Accuracy % progress bar + Hits/Shots.
    {
        constexpr float cx = 238.0F;
        constexpr float cy = 128.0F;
        constexpr float cw = 190.0F;
        constexpr float ch = 110.0F;
        const Rgba8 accent = rating.accuracy_percent >= 75U ? p.cyan_bright : p.electric_blue;
        draw_card_shell(cx, cy, cw, ch, accent);
        DrawIpcaTextRgba8(s, "ACCURACY", cx + 12.0F, cy + 10.0F, 8.5F, accent, 0.15F, false);

        StackText acc_val;
        acc_val.AppendU32(rating.accuracy_percent);
        acc_val.AppendChar('%');
        DrawIpcaTextRgba8(s, acc_val.View(), cx + 12.0F, cy + 27.0F, 16.0F,
            rating.accuracy_percent >= 80U ? p.gold : p.ink, 0.12F, true);

        const float acc_frac = static_cast<float>(rating.accuracy_percent) / 100.0F;
        DrawAngledParallelogramBarAa(s, cx + 12.0F, cy + 54.0F, 156.0F, 9.0F, 6.0F, acc_frac,
            rating.accuracy_percent >= 80U ? p.gold : p.cyan_bright, bar_track,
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
        DrawIpcaTextRgba8(s, shots_txt.View(), cx + 12.0F, cy + 80.0F, 8.5F,
            data.shots_fired == 0U ? p.green_ok : p.muted, 0.12F, false, {0U, 0U, 0U, 0U}, 168.0F);
    }

    // Card (0,1): Hostiles Neutralized.
    {
        constexpr float cx = 36.0F;
        constexpr float cy = 248.0F;
        constexpr float cw = 190.0F;
        constexpr float ch = 110.0F;
        const Rgba8 accent = p.amber_warn;
        draw_card_shell(cx, cy, cw, ch, accent);
        DrawIpcaTextRgba8(s, "NEUTRALIZED", cx + 12.0F, cy + 10.0F, 8.5F, accent, 0.15F, false);

        StackText npc_val;
        npc_val.AppendU32(data.npcs_neutralized);
        if (data.total_npcs > 0U)
        {
            npc_val.Append(" / ");
            npc_val.AppendU32(data.total_npcs);
        }
        DrawIpcaTextRgba8(s, npc_val.View(), cx + 12.0F, cy + 27.0F, 16.0F, p.ink, 0.12F, true);

        const float npc_frac = data.total_npcs == 0U
            ? (data.npcs_neutralized > 0U ? 1.0F : 0.0F)
            : static_cast<float>(std::min(data.npcs_neutralized, data.total_npcs)) /
                  static_cast<float>(data.total_npcs);
        DrawAngledParallelogramBarAa(s, cx + 12.0F, cy + 54.0F, 156.0F, 9.0F, 6.0F, npc_frac,
            accent, bar_track, WithAlpha(accent, 195U));

        DrawIpcaTextRgba8(s, "HOSTILES ENGAGED", cx + 12.0F, cy + 80.0F, 8.5F, p.muted,
            0.12F, false, {0U, 0U, 0U, 0U}, 168.0F);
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
            : (data.damage_taken <= 40U ? p.armor_blue : p.health_crimson);
        draw_card_shell(cx, cy, cw, ch, accent);
        DrawIpcaTextRgba8(s, "DAMAGE TAKEN", cx + 12.0F, cy + 10.0F, 8.5F, accent, 0.15F, false);

        StackText dmg_val;
        dmg_val.AppendU32(data.damage_taken);
        dmg_val.Append(" HP");
        DrawIpcaTextRgba8(s, dmg_val.View(), cx + 12.0F, cy + 27.0F, 16.0F,
            untouched ? p.green_ok : p.ink, 0.12F, true);

        // Integrity remaining gauge (full green when 0 damage taken).
        const float integrity_frac =
            1.0F - static_cast<float>(std::min(data.damage_taken, 100U)) / 100.0F;
        DrawAngledParallelogramBarAa(s, cx + 12.0F, cy + 54.0F, 156.0F, 9.0F, 6.0F, integrity_frac,
            accent, bar_track, WithAlpha(accent, 195U));

        const std::string_view dmg_note = untouched
            ? "UNTOUCHED // GHOST"
            : (data.damage_taken <= 40U ? "LIGHT CONTACT" : "HEAVY RESISTANCE");
        DrawIpcaTextRgba8(s, dmg_note, cx + 12.0F, cy + 80.0F, 8.5F,
            untouched ? p.green_ok : p.muted, 0.12F, false, {0U, 0U, 0U, 0U}, 168.0F);
    }

    // 6. Tactical Rank Medallion Card (S / A / B / C inside glowing IPCA circular arc emblem).
    {
        constexpr float rx = 440.0F;
        constexpr float ry = 128.0F;
        constexpr float rw = 164.0F;
        constexpr float rh = 230.0F;
        constexpr float mcx = rx + rw * 0.5F;
        constexpr float mcy = 224.0F;

        Rgba8 rank_col = p.amber_warn;
        if (rating.rank_letter == 'S')
            rank_col = p.gold;
        else if (rating.rank_letter == 'A')
            rank_col = p.green_ok;
        else if (rating.rank_letter == 'B')
            rank_col = p.cyan_bright;
        const Rgba8 rank_glow = WithAlpha(rank_col, hc ? 175U : 155U);

        FillRoundedRectAa(s, rx, ry, rw, rh, 4.0F, p.card_bg,
            WithAlpha(rank_col, hc ? 255U : 190U), 1.2F);
        DrawIpcaCornerBrackets(s, rx + 4.0F, ry + 4.0F, rw - 8.0F, rh - 8.0F, 10.0F,
            rank_col, WithAlpha(rank_col, 95U), 1.3F, 1.5F);
        pc_debrief_detail::DrawCenteredText(s, "TACTICAL RANK", mcx, ry + 11.0F, 8.5F,
            p.cyan_bright, 0.16F, false);

        // Recessed dark medallion core disc.
        DrawFilledCircleAa(s, mcx, mcy, 44.0F,
            hc ? Rgba8{0U, 0U, 0U, 245U} : Rgba8{6U, 14U, 26U, 224U});

        // Twin outer tactical telemetry arcs (IPCA radar motif).
        const Rgba8 outer_arc = WithAlpha(p.electric_blue, hc ? 220U : 150U);
        DrawGlowingArcAa(s, mcx, mcy, 52.0F, -0.82F * kPi, -0.18F * kPi, 1.3F,
            outer_arc, WithAlpha(p.electric_blue, 70U), 1.8F);
        DrawGlowingArcAa(s, mcx, mcy, 52.0F, 0.18F * kPi, 0.82F * kPi, 1.3F,
            outer_arc, WithAlpha(p.electric_blue, 70U), 1.8F);

        // Background track ring + score-swept glowing rank arc.
        DrawGlowingCircleRingAa(s, mcx, mcy, 45.0F, 2.6F, WithAlpha(p.border, 120U),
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

        // Large glowing vector rank letter centered in the emblem.
        const std::array<char, 1U> rank_chars{rating.rank_letter};
        const std::string_view rank_sv(rank_chars.data(), 1U);
        const float letter_h = 38.0F;
        // 6-unit glyph body on 10-unit vertical grid centers optically on mcx.
        const float visual_w = 6.0F * (letter_h / 10.0F);
        DrawIpcaTextRgba8(s, rank_sv, mcx - visual_w * 0.5F, mcy - letter_h * 0.5F,
            letter_h, rank_col, 0.0F, true, rank_glow);

        pc_debrief_detail::DrawCenteredText(s, rating.designation, mcx, 289.0F, 9.0F,
            rank_col, 0.13F, false);

        FillRoundedRectAa(s, rx + 12.0F, 309.0F, rw - 24.0F, 22.0F, 3.0F, p.row_bg,
            WithAlpha(rank_col, 185U), 1.0F);
        StackText score_txt;
        score_txt.Append("RATING ");
        score_txt.AppendU32(rating.score);
        score_txt.Append(" / 100");
        pc_debrief_detail::DrawCenteredText(s, score_txt.View(), mcx, 315.5F, 8.5F,
            p.ink, 0.12F, false);

        pc_debrief_detail::DrawCenteredText(s, "IPCA VERIFIED", mcx, 339.5F, 7.5F,
            p.muted, 0.16F, false);
    }

    // 7. Footer Key-Badge Pill Bar (keyboard or gamepad).
    {
        constexpr float fx = 36.0F;
        constexpr float fy = 368.0F;
        constexpr float fw = 568.0F;
        constexpr float fh = 44.0F;
        FillRoundedRectAa(s, fx, fy, fw, fh, 4.0F, p.row_bg,
            WithAlpha(p.electric_blue, 195U), 1.1F);

        const std::string_view primary_act =
            data.has_next_mission ? "NEXT MISSION" : "BRIEFING";
        float kx = fx + 18.0F;
        if (data.gamepad_mode)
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
