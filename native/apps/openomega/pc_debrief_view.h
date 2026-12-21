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

enum class PcDebriefHitKind : std::uint8_t
{
    None = 0U,
    NextMission,
    ReplayMission,
    ReturnBriefing,
    TabSummary,
    TabObjectives,
};

struct PcDebriefHitResult
{
    PcDebriefHitKind kind = PcDebriefHitKind::None;

    [[nodiscard]] constexpr bool operator==(const PcDebriefHitResult&) const = default;
};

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
    std::span<const std::uint8_t> disc_composed_rgba8{};
    bool show_failed_tab = false;
    std::string_view agency_rank_label{};
    std::string_view campaign_progress_line{};
    std::string_view best_time_label{};
    std::string_view offline_callsign{};
    std::span<const std::string_view> completed_objectives{};
    std::span<const std::string_view> failed_objectives{};
    std::string_view agency_medals_line{};
    PcDebriefHitResult hover{};
};

namespace pc_debrief_detail
{
struct VanillaDebriefFooterSpans final
{
    float x1 = 0.0F, w1 = 0.0F;
    float x2 = 0.0F, w2 = 0.0F;
    float x3 = 0.0F, w3 = 0.0F;
};

[[nodiscard]] inline VanillaDebriefFooterSpans ComputeVanillaDebriefFooterSpans(
    const bool has_next_mission, const bool gamepad_mode = false,
    const VanillaBitmapFontView* const vanilla_font = nullptr) noexcept
{
    constexpr float kFootH = 9.2F;
    constexpr float kMaxW = 560.0F;
    const std::string_view p0 = "[L/R] TABS   ";
    const std::string_view p1 = gamepad_mode
        ? (has_next_mission ? "[SOUTH] NEXT" : "[SOUTH] BRIEFING")
        : (has_next_mission ? "[ENTER] NEXT" : "[ENTER] BRIEFING");
    const std::string_view sep = "   ";
    const std::string_view p2 = gamepad_mode ? "[WEST] REPLAY" : "[R] REPLAY";
    const std::string_view p3 = gamepad_mode ? "[EAST] BRIEFING" : "[ESC] BRIEFING";

    const bool use_fnt = vanilla_font != nullptr && vanilla_font->valid();
    const auto measure_seg = [&](const std::string_view sv, const float h,
                                 const float track_px) noexcept -> float {
        return use_fnt ? MeasureVanillaBitmapTextWidth(*vanilla_font, sv, h, track_px)
                       : ipca_ui::MeasureIpcaTextWidth(sv, h, 0.14F);
    };

    const float raw_track = use_fnt ? 1.0F : (kFootH * 0.14F);
    const float rw0 = measure_seg(p0, kFootH, raw_track);
    const float rw1 = measure_seg(p1, kFootH, raw_track);
    const float rwsep = measure_seg(sep, kFootH, raw_track);
    const float rw2 = measure_seg(p2, kFootH, raw_track);
    const float rw3 = measure_seg(p3, kFootH, raw_track);
    const float raw_total = rw0 + rw1 + rwsep + rw2 + rwsep + rw3 + raw_track * 5.0F;

    float eff_h = kFootH;
    float eff_track = raw_track;
    if (raw_total > kMaxW && raw_total > 1.0e-3F)
    {
        eff_h = std::max(5.5F, kFootH * (kMaxW / raw_total));
        eff_track = use_fnt ? (1.0F * (eff_h / kFootH)) : (eff_h * 0.14F);
    }

    const bool scaled = eff_h != kFootH;
    const float w0 = scaled ? measure_seg(p0, eff_h, eff_track) : rw0;
    const float w1 = scaled ? measure_seg(p1, eff_h, eff_track) : rw1;
    const float wsep = scaled ? measure_seg(sep, eff_h, eff_track) : rwsep;
    const float w2 = scaled ? measure_seg(p2, eff_h, eff_track) : rw2;
    const float w3 = scaled ? measure_seg(p3, eff_h, eff_track) : rw3;
    const float total_w = std::min(kMaxW, w0 + w1 + wsep + w2 + wsep + w3 + eff_track * 5.0F);
    const float start_x = 320.0F - total_w * 0.5F;
    const float x1 = start_x + w0 + eff_track;
    const float x2 = x1 + w1 + wsep + eff_track * 2.0F;
    const float x3 = x2 + w2 + wsep + eff_track * 2.0F;
    return {.x1 = x1, .w1 = w1, .x2 = x2, .w2 = w2, .x3 = x3, .w3 = w3};
}
} // namespace pc_debrief_detail

// [any thread; pure, allocation-free] Half-open hit test over the 640x448 PC Debrief panel.
// Matches the 01 COMPLETED / 02 FAILED tab pills and footer action zones in both
// CustomIpca/WCAG and VanillaDisc layouts. Out-of-bounds and non-finite coordinates return None.
[[nodiscard]] inline PcDebriefHitResult PcDebriefHitAt(
    const float x, const float y, const bool has_next_mission,
    const bool vanilla_disc_layout, const bool gamepad_mode = false,
    const VanillaBitmapFontView* const vanilla_font = nullptr) noexcept
{
    if (!(std::isfinite(x) && std::isfinite(y)) || x < 0.0F || y < 0.0F ||
        x >= static_cast<float>(kPcDebriefWidth) || y >= static_cast<float>(kPcDebriefHeight))
    {
        return {};
    }

    if (vanilla_disc_layout)
    {
        // Header 01 COMPLETED / 02 FAILED tabs (y=68..87).
        if (y >= 68.0F && y < 87.0F)
        {
            if (x >= 368.0F && x < 494.0F)
                return {PcDebriefHitKind::TabSummary};
            if (x >= 500.0F && x < 602.0F)
                return {PcDebriefHitKind::TabObjectives};
        }

        // Centered footer prompt strip below y=368 rule (text at y=392, clickable y=374..418).
        if (y >= 374.0F && y < 418.0F)
        {
            const pc_debrief_detail::VanillaDebriefFooterSpans sp =
                pc_debrief_detail::ComputeVanillaDebriefFooterSpans(
                    has_next_mission, gamepad_mode, vanilla_font);
            if (x >= sp.x1 && x < sp.x1 + sp.w1 + 4.0F)
            {
                return {has_next_mission ? PcDebriefHitKind::NextMission
                                         : PcDebriefHitKind::ReturnBriefing};
            }
            if (x >= sp.x2 - 4.0F && x < sp.x2 + sp.w2 + 4.0F)
                return {PcDebriefHitKind::ReplayMission};
            if (x >= sp.x3 - 4.0F && x < sp.x3 + sp.w3 + 4.0F)
                return {PcDebriefHitKind::ReturnBriefing};
        }
        return {};
    }

    // CustomIpca/WCAG 01 COMPLETED (412..514) / 02 FAILED (520..604) header tab pills (y=47..66).
    if (y >= 47.0F && y < 66.0F)
    {
        if (x >= 412.0F && x < 514.0F)
            return {PcDebriefHitKind::TabSummary};
        if (x >= 520.0F && x < 604.0F)
            return {PcDebriefHitKind::TabObjectives};
    }

    // CustomIpca/WCAG footer key-badge pill bar (fx=36, fy=368, fw=568, fh=44; pills at y=382.5..397.5).
    if (y >= 372.0F && y < 408.0F)
    {
        const auto pill_advance = [](const std::string_view key,
                                     const std::string_view act) noexcept {
            constexpr float kKeyH = 8.5F;
            constexpr float kTrack = 0.14F;
            const float kw = ipca_ui::MeasureIpcaTextWidth(key, kKeyH, kTrack);
            const float aw = ipca_ui::MeasureIpcaTextWidth(act, kKeyH, kTrack);
            return (kw + 10.0F) + 5.0F + aw + 12.0F;
        };
        const std::string_view primary_key = gamepad_mode ? "SOUTH" : "ENTER";
        const std::string_view replay_key = gamepad_mode ? "WEST" : "R";
        const std::string_view briefing_key = gamepad_mode ? "EAST" : "ESC";
        const std::string_view primary_act = has_next_mission ? "NEXT" : "BRIEFING";
        const float x0 = 50.0F;
        const float x1 = x0 + pill_advance("L/R", "TABS");
        const float x2 = x1 + pill_advance(primary_key, primary_act);
        const float x3 = x2 + pill_advance(replay_key, "REPLAY");
        const float x4 = x3 + pill_advance(briefing_key, "BRIEFING");
        if (x >= x1 && x < x2 - 4.0F)
        {
            return {has_next_mission ? PcDebriefHitKind::NextMission
                                     : PcDebriefHitKind::ReturnBriefing};
        }
        if (x >= x2 && x < x3 - 4.0F)
            return {PcDebriefHitKind::ReplayMission};
        if (x >= x3 && x < std::min(604.0F, x4 - 4.0F))
            return {PcDebriefHitKind::ReturnBriefing};
    }
    return {};
}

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

// Cumulative armor and health lost, including damage before a refill.
inline void AppendDamagePoints(ipca_ui::StackText& out, const std::uint32_t points) noexcept
{
    out.AppendU32(points);
    out.Append(" PTS");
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

inline void DrawCenteredIpcaFitted(const ipca_ui::Rgba8Surface s, const std::string_view text,
    const float center_x, const float y, const float pixel_height, const ipca_ui::Rgba8 color,
    const float max_width, const float tracking = 0.12F, const float min_height = 4.6F) noexcept
{
    if (!s.valid() || text.empty() || max_width <= 0.0F || pixel_height <= 0.0F)
        return;
    const float measured = ipca_ui::MeasureIpcaTextWidth(text, pixel_height, tracking);
    float eff_h = pixel_height;
    float eff_y = y;
    float eff_w = measured;
    if (measured > max_width && measured > 1.0e-3F)
    {
        eff_h = std::max(min_height, pixel_height * (max_width / measured));
        eff_y = y + (pixel_height - eff_h) * 0.5F;
        eff_w = std::min(max_width, ipca_ui::MeasureIpcaTextWidth(text, eff_h, tracking));
    }
    ipca_ui::DrawIpcaTextRgba8(s, text, center_x - eff_w * 0.5F, eff_y, eff_h, color,
        tracking, false, {0U, 0U, 0U, 0U}, max_width);
}

struct MedalsLineSplit final
{
    std::string_view first{};
    std::string_view second{};
};

[[nodiscard]] constexpr MedalsLineSplit SplitMedalsLineTwoRows(
    const std::string_view text) noexcept
{
    if (text.size() <= 1U)
        return {.first = text, .second = {}};
    const std::size_t mid = text.size() / 2U;
    std::size_t best_comma = std::string_view::npos;
    std::size_t best_comma_dist = text.size();
    for (std::size_t i = 0U; i + 1U < text.size(); ++i)
    {
        if (text[i] == ',')
        {
            const std::size_t split = i + 1U;
            const std::size_t dist = (split > mid) ? (split - mid) : (mid - split);
            if (dist < best_comma_dist)
            {
                best_comma_dist = dist;
                best_comma = split;
            }
        }
    }
    if (best_comma != std::string_view::npos)
    {
        const std::string_view first = text.substr(0U, best_comma);
        std::string_view second = text.substr(best_comma);
        while (!second.empty() && second.front() == ' ')
            second.remove_prefix(1U);
        if (!first.empty() && !second.empty())
            return {.first = first, .second = second};
    }

    std::size_t best_space = std::string_view::npos;
    std::size_t best_space_dist = text.size();
    for (std::size_t i = 1U; i + 1U < text.size(); ++i)
    {
        if (text[i] == ' ')
        {
            const std::size_t dist = (i > mid) ? (i - mid) : (mid - i);
            if (dist < best_space_dist)
            {
                best_space_dist = dist;
                best_space = i;
            }
        }
    }
    if (best_space != std::string_view::npos)
    {
        std::string_view first = text.substr(0U, best_space);
        while (!first.empty() && first.back() == ' ')
            first.remove_suffix(1U);
        std::string_view second = text.substr(best_space);
        while (!second.empty() && second.front() == ' ')
            second.remove_prefix(1U);
        if (!first.empty() && !second.empty())
            return {.first = first, .second = second};
    }
    return {.first = text.substr(0U, mid), .second = text.substr(mid)};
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

[[nodiscard]] constexpr std::string_view VanillaAgencyRankTitle(const std::uint32_t score) noexcept
{
    if (score >= 88U)
        return "FIELD SUPERVISOR";
    if (score >= 70U)
        return "INTELLIGENCE OFFICER";
    if (score >= 50U)
        return "FIELD OFFICER";
    return "FIELD AGENT";
}

inline void DrawVanillaDebriefFooterHoverHighlight(const ipca_ui::Rgba8Surface s,
    const PcDebriefHitKind hover_kind, const bool has_next_mission,
    const bool gamepad_mode, const VanillaBitmapFontView* const vanilla_font,
    const float y, const float h, const ipca_ui::Rgba8 fill, const ipca_ui::Rgba8 border,
    const float stroke) noexcept
{
    if (hover_kind != PcDebriefHitKind::NextMission &&
        hover_kind != PcDebriefHitKind::ReplayMission &&
        hover_kind != PcDebriefHitKind::ReturnBriefing)
    {
        return;
    }
    const VanillaDebriefFooterSpans sp =
        ComputeVanillaDebriefFooterSpans(has_next_mission, gamepad_mode, vanilla_font);
    if ((hover_kind == PcDebriefHitKind::NextMission && has_next_mission) ||
        (hover_kind == PcDebriefHitKind::ReturnBriefing && !has_next_mission))
    {
        ipca_ui::FillRoundedRectAa(s, sp.x1 - 4.0F, y, sp.w1 + 8.0F, h, 2.5F, fill, border, stroke);
    }
    if (hover_kind == PcDebriefHitKind::ReplayMission)
    {
        ipca_ui::FillRoundedRectAa(s, sp.x2 - 4.0F, y, sp.w2 + 8.0F, h, 2.5F, fill, border, stroke);
    }
    if (hover_kind == PcDebriefHitKind::ReturnBriefing)
    {
        ipca_ui::FillRoundedRectAa(s, sp.x3 - 4.0F, y, sp.w3 + 8.0F, h, 2.5F, fill, border, stroke);
    }
}

inline void DrawPs2VanillaDebrief(const ipca_ui::Rgba8Surface s,
    const std::uint32_t width, const std::uint32_t height,
    const PcDebriefSummary& data, const DebriefRating& rating) noexcept
{
    using namespace ipca_ui;
    const float inv_hw = 2.0F / std::max(1.0F, static_cast<float>(width));
    const float inv_hh = 2.0F / std::max(1.0F, static_cast<float>(height));

    // 1. Translucent midnight black-teal outer vignette (preserves blue > red & 0 < alpha < 255 at (4,4)).
    for (std::uint32_t py = 0U; py < height; ++py)
    {
        const float ny = (static_cast<float>(py) + 0.5F) * inv_hh - 1.0F;
        const float ny2 = ny * ny;
        for (std::uint32_t px = 0U; px < width; ++px)
        {
            const std::size_t off =
                (static_cast<std::size_t>(py) * width + static_cast<std::size_t>(px)) * 4U;
            const float nx = (static_cast<float>(px) + 0.5F) * inv_hw - 1.0F;
            const float edge_t = std::clamp(0.5F * (nx * nx + ny2), 0.0F, 1.0F);
            s.data[off + 0U] = 3U;
            s.data[off + 1U] = 10U;
            s.data[off + 2U] = 19U;
            s.data[off + 3U] = ClampByte(126.0F + edge_t * 62.0F);
        }
    }

    const Rgba8 ps2_white{238U, 246U, 255U, 255U};
    const Rgba8 ps2_ice{148U, 214U, 252U, 255U};
    const Rgba8 ps2_silver{186U, 212U, 232U, 242U};
    const Rgba8 ps2_muted{128U, 162U, 192U, 232U};
    const Rgba8 ps2_gold{248U, 214U, 96U, 255U};
    const Rgba8 ps2_green{92U, 218U, 148U, 255U};
    const Rgba8 ps2_armor{54U, 154U, 238U, 255U};
    const Rgba8 ps2_life{206U, 26U, 34U, 255U};
    const Rgba8 ps2_glow{54U, 152U, 238U, 108U};
    const Rgba8 ps2_hairline{122U, 160U, 194U, 118U};

    const auto measure_txt = [&](const std::string_view sv, const float h) noexcept {
        return MeasureVanillaBitmapTextWidth(data.vanilla_font, sv, h, 1.0F);
    };

    // 2. Main translucent dark black-teal IPCA PDA Mission Summary panel (manual_n28/n29).
    constexpr int kPanelX = 22;
    constexpr int kPanelY = 16;
    constexpr int kPanelW = 596;
    constexpr int kPanelH = 416;
    vanilla_fnt_detail::DrawPs2PdaBackdropRgba8(s, kPanelX, kPanelY, kPanelW, kPanelH, 224U, false);
    vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 17.5F);
    vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 430.5F);
    vanilla_fnt_detail::DrawPs2MetallicVerticalRule(s, 22.5F, 18.0F, 430.0F);
    vanilla_fnt_detail::DrawPs2MetallicVerticalRule(s, 617.5F, 18.0F, 430.0F);

    // 3. Header: "MISSION SUMMARY" + active sector + status.
    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "MISSION SUMMARY", 38.0F, 26.0F, 13.5F,
        ps2_white, true, ps2_glow, 340.0F);

    const bool is_new_record =
        data.offline_callsign.empty() && data.elapsed_ms > 0U &&
        (data.best_time_ms == 0U || data.elapsed_ms <= data.best_time_ms);
    const std::string_view status_hdr = is_new_record ? "OPS COMPLETE // NEW RECORD" : "OPS COMPLETE";
    const float sh_w = std::min(220.0F, measure_txt(status_hdr, 9.0F));
    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, status_hdr, 602.0F - sh_w, 29.0F, 9.0F,
        is_new_record ? ps2_gold : ps2_ice, true, {0U, 0U, 0U, 0U}, 220.0F);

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
    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, subtitle.View(), 38.0F, 47.0F, 9.0F,
        ps2_ice, true, {0U, 0U, 0U, 0U}, 564.0F);
    vanilla_fnt_detail::DrawPs2MetallicRule(s, 30.0F, 610.0F, 66.0F);

    // 4. Mission Statistics tabular strip + interactive 01 COMPLETED / 02 FAILED tab strip.
    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "MISSION STATISTICS", 38.0F, 74.0F, 9.2F,
        ps2_ice, true, {0U, 0U, 0U, 0U}, 220.0F);
    {
        const std::string_view tab1_lbl = "01 COMPLETED";
        const std::string_view tab2_lbl = "02 FAILED";
        constexpr float kTabH = 8.4F;
        const float t1_w = std::min(110.0F, measure_txt(tab1_lbl, kTabH));
        const float t2_w = std::min(88.0F, measure_txt(tab2_lbl, kTabH));
        const float t2_x = 594.0F - t2_w;
        const float t1_x = t2_x - 24.0F - t1_w;
        const bool t1_hovered =
            data.show_failed_tab && data.hover.kind == PcDebriefHitKind::TabSummary;
        const bool t2_hovered =
            !data.show_failed_tab && data.hover.kind == PcDebriefHitKind::TabObjectives;
        if (t1_hovered)
        {
            FillRoundedRectAa(s, t1_x - 6.0F, 69.0F, t1_w + 12.0F, 16.0F, 2.0F,
                Rgba8{16U, 46U, 78U, 215U}, ps2_ice, 1.1F);
        }
        if (t2_hovered)
        {
            FillRoundedRectAa(s, t2_x - 6.0F, 69.0F, t2_w + 12.0F, 16.0F, 2.0F,
                Rgba8{16U, 46U, 78U, 215U}, ps2_ice, 1.1F);
        }
        if (!data.show_failed_tab)
            vanilla_fnt_detail::DrawPs2SelectionBrackets(s, t1_x, 73.5F, t1_w, kTabH);
        else
            vanilla_fnt_detail::DrawPs2SelectionBrackets(s, t2_x, 73.5F, t2_w, kTabH);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, tab1_lbl, t1_x, 73.5F, kTabH,
            !data.show_failed_tab ? ps2_gold : (t1_hovered ? ps2_white : ps2_muted), true,
            !data.show_failed_tab ? ps2_glow : Rgba8{0U, 0U, 0U, 0U}, 110.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, tab2_lbl, t2_x, 73.5F, kTabH,
            data.show_failed_tab ? Rgba8{255U, 152U, 108U, 255U}
                                 : (t2_hovered ? ps2_white : ps2_muted),
            true, data.show_failed_tab ? ps2_glow : Rgba8{0U, 0U, 0U, 0U}, 88.0F);
    }
    DrawLineAa(s, 38.0F, 87.5F, 602.0F, 87.5F, 0.9F, ps2_hairline);

    {
        const auto draw_stat_col = [&](const float cx, const float cw, const std::string_view lbl,
                                       const std::string_view val, const Rgba8 val_col,
                                       const bool left_sep) noexcept {
            if (left_sep)
                DrawLineAa(s, cx - 8.0F, 94.0F, cx - 8.0F, 127.0F, 0.85F, ps2_hairline);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, lbl, cx, 95.0F, 7.6F,
                ps2_muted, true, {0U, 0U, 0U, 0U}, cw);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, val, cx, 110.0F, 10.6F,
                val_col, true, {0U, 0U, 0U, 0U}, cw);
        };

        StackText elapsed_str;
        AppendDurationMs(elapsed_str, data.elapsed_ms);
        draw_stat_col(38.0F, 110.0F, "SOLO TIME", elapsed_str.View(), ps2_white, false);

        draw_stat_col(162.0F, 104.0F, "PAR TIME", "12:00.00", ps2_silver, true);
        draw_stat_col(280.0F, 96.0F, "COLLATERAL", "0", ps2_green, true);

        StackText obj_str;
        obj_str.AppendU32(data.objectives_completed);
        obj_str.Append(" / ");
        obj_str.AppendU32(data.objectives_total);
        const bool all_primary =
            data.objectives_total == 0U || data.objectives_completed >= data.objectives_total;
        draw_stat_col(390.0F, 98.0F, "OBJECTIVES", obj_str.View(),
            all_primary ? ps2_green : ps2_gold, true);

        StackText bonus_str;
        if (data.bonus_total > 0U)
        {
            bonus_str.AppendU32(data.bonus_completed);
            bonus_str.Append(" / ");
            bonus_str.AppendU32(data.bonus_total);
        }
        else
        {
            bonus_str.Append("NONE");
        }
        const bool bonus_all = data.bonus_total > 0U && data.bonus_completed >= data.bonus_total;
        draw_stat_col(502.0F, 98.0F, "BONUS", bonus_str.View(),
            bonus_all ? ps2_gold : (data.bonus_total > 0U ? ps2_ice : ps2_muted), true);
    }
    vanilla_fnt_detail::DrawPs2MetallicRule(s, 30.0F, 610.0F, 136.0F);

    // 5. Lower Split: Left Performance Breakdown + Right IPCA Agency Evaluation (NO S/A/B/C box).
    vanilla_fnt_detail::DrawPs2MetallicVerticalRule(s, 374.0F, 144.0F, 360.0F);

    // Left Column: Tab 01 Performance Breakdown OR Tab 02 Failed / Missed Objectives (x=38..360).
    {
        constexpr float kLx = 38.0F;
        constexpr float kLr = 360.0F;
        constexpr float kLw = kLr - kLx;
        if (data.show_failed_tab)
        {
            const Rgba8 ps2_coral{255U, 164U, 118U, 255U};
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "FAILED / MISSED OBJECTIVES",
                kLx, 146.0F, 9.2F, ps2_coral, true, {0U, 0U, 0U, 0U}, kLw);
            DrawLineAa(s, kLx, 159.5F, kLr, 159.5F, 0.9F, ps2_hairline);

            if (!data.failed_objectives.empty())
            {
                const std::size_t max_rows = std::min<std::size_t>(data.failed_objectives.size(), 7U);
                for (std::size_t i = 0U; i < max_rows; ++i)
                {
                    StackText line;
                    line.Append("- ");
                    line.Append(data.failed_objectives[i]);
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, line.View(),
                        kLx + 6.0F, 172.0F + static_cast<float>(i) * 24.0F, 8.8F,
                        ps2_coral, true, {0U, 0U, 0U, 0U}, kLw - 8.0F);
                }
            }
            else if (data.objectives_total > data.objectives_completed)
            {
                StackText missed_txt;
                missed_txt.Append("INCOMPLETE OBJECTIVES: ");
                missed_txt.AppendU32(data.objectives_total - data.objectives_completed);
                missed_txt.Append(" / ");
                missed_txt.AppendU32(data.objectives_total);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, missed_txt.View(),
                    kLx + 6.0F, 174.0F, 9.2F, ps2_gold, true, {0U, 0U, 0U, 0U}, kLw - 8.0F);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
                    "REPLAY SECTOR TO COMPLETE ALL PARAMETERS",
                    kLx + 6.0F, 198.0F, 8.4F, ps2_silver, true, {0U, 0U, 0U, 0U}, kLw - 8.0F);
            }
            else
            {
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
                    "NONE - ALL OBJECTIVES COMPLETED",
                    kLx + 6.0F, 174.0F, 9.2F, ps2_green, true, {0U, 0U, 0U, 0U}, kLw - 8.0F);
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
                    "ZERO FAILED OR MISSED PARAMETERS RECORDED",
                    kLx + 6.0F, 198.0F, 8.4F, ps2_silver, true, {0U, 0U, 0U, 0U}, kLw - 8.0F);
            }
        }
        else
        {
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "PERFORMANCE BREAKDOWN", kLx, 146.0F, 9.2F,
                ps2_ice, true, {0U, 0U, 0U, 0U}, kLw);
            DrawLineAa(s, kLx, 159.5F, kLr, 159.5F, 0.9F, ps2_hairline);

            const auto draw_bar_row = [&](const float ry, const std::string_view label,
                                          const std::string_view val, const float frac,
                                          const Rgba8 val_col, const Rgba8 bar_col) noexcept {
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, label, kLx + 4.0F, ry, 8.5F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 168.0F);
                const float vw = std::min(148.0F, measure_txt(val, 8.6F));
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, val, kLr - vw, ry, 8.6F,
                    val_col, true, {0U, 0U, 0U, 0U}, 148.0F);
                FillRoundedRectAa(s, kLx + 4.0F, ry + 13.5F, kLw - 4.0F, 5.5F, 0.8F,
                    Rgba8{6U, 13U, 24U, 224U}, Rgba8{146U, 172U, 196U, 205U}, 0.85F);
                const float clamped = std::clamp(frac, 0.0F, 1.0F);
                if (clamped > 0.005F)
                {
                    FillRoundedRectAa(s, kLx + 5.2F, ry + 14.7F, (kLw - 6.4F) * clamped, 3.1F, 0.5F,
                        bar_col);
                }
            };

            StackText acc_val;
            acc_val.AppendU32(rating.accuracy_percent);
            acc_val.Append("%  ");
            if (data.shots_fired == 0U)
            {
                acc_val.Append("STEALTH");
            }
            else
            {
                acc_val.AppendChar('(');
                acc_val.AppendU32(data.shots_hit);
                acc_val.AppendChar('/');
                acc_val.AppendU32(data.shots_fired);
                acc_val.AppendChar(')');
            }
            draw_bar_row(170.0F, "ACCURACY", acc_val.View(),
                static_cast<float>(rating.accuracy_percent) / 100.0F,
                rating.accuracy_percent >= 80U ? ps2_gold : ps2_white,
                rating.accuracy_percent >= 80U ? ps2_gold : ps2_armor);

            StackText npc_val;
            npc_val.AppendU32(data.npcs_neutralized);
            if (data.total_npcs > 0U)
            {
                npc_val.Append(" / ");
                npc_val.AppendU32(data.total_npcs);
            }
            const float npc_frac = data.total_npcs == 0U
                ? (data.npcs_neutralized > 0U ? 1.0F : 0.0F)
                : static_cast<float>(std::min(data.npcs_neutralized, data.total_npcs)) /
                      static_cast<float>(data.total_npcs);
            draw_bar_row(204.0F, "HOSTILES NEUTRALIZED", npc_val.View(), npc_frac, ps2_white, ps2_ice);

            StackText dmg_val;
            AppendDamagePoints(dmg_val, data.damage_taken);
            const bool untouched = data.damage_taken == 0U;
            const auto draw_kv_row = [&](const float ry, const std::string_view label,
                                         const std::string_view val, const Rgba8 val_col) noexcept {
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, label, kLx + 4.0F, ry, 8.5F,
                    ps2_muted, true, {0U, 0U, 0U, 0U}, 150.0F);
                const float vw = std::min(166.0F, measure_txt(val, 8.6F));
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, val, kLr - vw, ry, 8.6F,
                    val_col, true, {0U, 0U, 0U, 0U}, 166.0F);
            };

            draw_kv_row(238.0F, "DAMAGE TAKEN", dmg_val.View(),
                untouched ? ps2_green : (data.damage_taken <= 40U ? ps2_armor : ps2_life));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "ARMOR + HEALTH", kLx + 4.0F,
                252.0F, 7.5F, ps2_muted, true, {0U, 0U, 0U, 0U}, kLr - kLx);

            StackText best_str;
            if (!data.offline_callsign.empty())
                best_str.Append(data.offline_callsign);
            else if (!data.best_time_label.empty())
                best_str.Append(data.best_time_label);
            else if (data.best_time_ms > 0U)
                AppendDurationMs(best_str, data.best_time_ms);
            else
                best_str.Append("--:--.--");
            draw_kv_row(274.0F, data.offline_callsign.empty() ? "BEST SOLO TIME" : "AGENT",
                best_str.View(), ps2_ice);

            draw_kv_row(298.0F, "RECORD STATUS",
                !data.offline_callsign.empty() ? "OFFLINE" :
                    (is_new_record ? "NEW AGENCY RECORD" : "TIME LOGGED"),
                is_new_record ? ps2_gold : ps2_silver);

            const std::string_view contact_note = untouched
                ? "UNTOUCHED // GHOST"
                : (data.damage_taken <= 40U ? "LIGHT CONTACT" : "HEAVY RESISTANCE");
            draw_kv_row(322.0F, "CONTACT RATING", contact_note, untouched ? ps2_green : ps2_silver);
        }
    }

    // Right Column: IPCA Agency Evaluation (x=388..602) — authentic PS2 rank titles, NO S/A/B/C box.
    {
        constexpr float kRx = 388.0F;
        constexpr float kRr = 602.0F;
        constexpr float kRw = kRr - kRx;
        constexpr float kRcx = (kRx + kRr) * 0.5F;

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "IPCA AGENCY EVALUATION", kRx, 146.0F, 9.2F,
            ps2_ice, true, {0U, 0U, 0U, 0U}, kRw);
        DrawLineAa(s, kRx, 159.5F, kRr, 159.5F, 0.9F, ps2_hairline);

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "AGENT RANK", kRx + 2.0F, 174.0F, 8.0F,
            ps2_muted, true, {0U, 0U, 0U, 0U}, kRw);

        const std::string_view rank_title = !data.agency_rank_label.empty()
            ? data.agency_rank_label
            : VanillaAgencyRankTitle(rating.score);
        const Rgba8 rank_col = rating.score >= 88U
            ? ps2_gold
            : (rating.score >= 70U ? ps2_ice : ps2_white);
        constexpr float kRankH = 11.8F;
        const float rank_w = std::min(kRw - 20.0F, measure_txt(rank_title, kRankH));
        const float rank_x = kRcx - rank_w * 0.5F;
        vanilla_fnt_detail::DrawPs2SelectionBrackets(s, rank_x, 194.0F, rank_w, kRankH);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, rank_title, rank_x, 194.0F, kRankH,
            rank_col, true, ps2_glow, kRw - 20.0F);

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "AGENCY RATING", kRx + 2.0F, 232.0F, 8.0F,
            ps2_muted, true, {0U, 0U, 0U, 0U}, kRw);
        StackText score_txt;
        score_txt.AppendU32(rating.score);
        score_txt.Append(" / 100");
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, score_txt.View(), kRx + 2.0F, 246.0F, 13.5F,
            ps2_white, true, ps2_glow, kRw);

        // Sleek metallic-framed rating bar.
        FillRoundedRectAa(s, kRx + 2.0F, 267.0F, kRw - 4.0F, 7.0F, 1.0F,
            Rgba8{6U, 13U, 24U, 224U}, Rgba8{152U, 178U, 202U, 220U}, 0.9F);
        const float score_frac = std::clamp(static_cast<float>(rating.score) / 100.0F, 0.0F, 1.0F);
        if (score_frac > 0.005F)
        {
            FillRoundedRectAa(s, kRx + 3.5F, 268.5F, (kRw - 7.0F) * score_frac, 4.0F, 0.5F,
                rank_col);
        }

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "SOLO PAR CHECK", kRx + 2.0F, 290.0F, 8.0F,
            ps2_muted, true, {0U, 0U, 0U, 0U}, kRw);
        constexpr std::uint32_t kSoloParMs = 720'000U; // 12:00.00
        const std::string_view par_status = data.elapsed_ms == 0U
            ? "TIME LOGGED"
            : (data.elapsed_ms <= kSoloParMs ? "UNDER SOLO PAR" : "OVER SOLO PAR");
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, par_status, kRx + 2.0F, 304.0F, 9.0F,
            (data.elapsed_ms > 0U && data.elapsed_ms <= kSoloParMs) ? ps2_green : ps2_silver,
            true, {0U, 0U, 0U, 0U}, kRw);

        DrawLineAa(s, kRx, 326.0F, kRr, 326.0F, 0.85F, ps2_hairline);
        const std::string_view clearance_line = !data.campaign_progress_line.empty()
            ? data.campaign_progress_line
            : std::string_view{"CLEARANCE: IPCA VERIFIED"};
        if (data.agency_medals_line.empty())
        {
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, clearance_line, kRx + 2.0F, 336.5F,
                7.0F, ps2_ice, true, {0U, 0U, 0U, 0U}, kRw);
        }
        else if (measure_txt(data.agency_medals_line, 5.5F) <= (kRw - 10.0F))
        {
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, clearance_line, kRx + 2.0F, 336.5F,
                7.0F, ps2_ice, true, {0U, 0U, 0U, 0U}, kRw);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, data.agency_medals_line,
                kRx + 2.0F, 349.0F, 6.2F, ps2_gold, true, {0U, 0U, 0U, 0U}, kRw - 10.0F);
        }
        else
        {
            const MedalsLineSplit split = SplitMedalsLineTwoRows(data.agency_medals_line);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, clearance_line, kRx + 2.0F, 331.5F,
                6.8F, ps2_ice, true, {0U, 0U, 0U, 0U}, kRw - 10.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, split.first,
                kRx + 2.0F, 342.5F, 5.8F, ps2_gold, true, {0U, 0U, 0U, 0U}, kRw - 10.0F);
            if (!split.second.empty())
            {
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, split.second,
                    kRx + 2.0F, 351.5F, 5.8F, ps2_gold, true, {0U, 0U, 0U, 0U}, kRw - 10.0F);
            }
        }
    }

    // 6. Clean PS2 footer prompts below metallic rule (y=368).
    vanilla_fnt_detail::DrawPs2MetallicRule(s, 30.0F, 610.0F, 368.0F);
    DrawVanillaDebriefFooterHoverHighlight(s, data.hover.kind, data.has_next_mission,
        data.gamepad_mode, &data.vanilla_font, 385.5F, 21.0F,
        Rgba8{16U, 46U, 78U, 215U}, ps2_ice, 1.1F);
    StackText footer;
    if (data.gamepad_mode)
    {
        footer.Append("[L/R] TABS   ");
        footer.Append(data.has_next_mission ? "[SOUTH] NEXT" : "[SOUTH] BRIEFING");
        footer.Append("   [WEST] REPLAY   [EAST] BRIEFING");
    }
    else
    {
        footer.Append("[L/R] TABS   ");
        footer.Append(data.has_next_mission ? "[ENTER] NEXT" : "[ENTER] BRIEFING");
        footer.Append("   [R] REPLAY   [ESC] BRIEFING");
    }
    const float fw_txt = std::min(560.0F, measure_txt(footer.View(), 9.2F));
    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, footer.View(),
        320.0F - fw_txt * 0.5F, 392.0F, 9.2F, ps2_ice, true, {0U, 0U, 0U, 0U}, 560.0F);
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

    const pc_debrief_detail::DebriefRating rating = pc_debrief_detail::EvaluateDebriefRating(data);
    const bool hc = data.high_contrast;
    if (data.vanilla_style && !hc)
    {
        if (width > 0U && height > 0U &&
            data.disc_composed_rgba8.size() ==
                static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U)
        {
            std::copy(data.disc_composed_rgba8.begin(), data.disc_composed_rgba8.end(),
                rgba8_out.begin());
            if (data.hover.kind != PcDebriefHitKind::None)
            {
                constexpr Rgba8 kDiscHoverFill{46U, 148U, 236U, 54U};
                constexpr Rgba8 kDiscHoverBorder{148U, 214U, 252U, 215U};
                if (data.hover.kind == PcDebriefHitKind::TabSummary)
                {
                    FillRoundedRectAa(s, 368.0F, 68.0F, 126.0F, 19.0F, 2.5F,
                        kDiscHoverFill, kDiscHoverBorder, 1.4F);
                }
                else if (data.hover.kind == PcDebriefHitKind::TabObjectives)
                {
                    FillRoundedRectAa(s, 500.0F, 68.0F, 102.0F, 19.0F, 2.5F,
                        kDiscHoverFill, kDiscHoverBorder, 1.4F);
                }
                else
                {
                    pc_debrief_detail::DrawVanillaDebriefFooterHoverHighlight(
                        s, data.hover.kind, data.has_next_mission, data.gamepad_mode,
                        &data.vanilla_font, 384.0F, 24.0F,
                        kDiscHoverFill, kDiscHoverBorder, 1.4F);
                }
            }
            return;
        }
        pc_debrief_detail::DrawPs2VanillaDebrief(s, width, height, data, rating);
        return;
    }

    const IpcaPalette p = IpcaPalette::Make(hc);
    const Rgba8 ui_ink = p.ink;
    const Rgba8 ui_muted = p.muted;
    const Rgba8 ui_gold = p.gold;
    const Rgba8 ui_accent = p.cyan_bright;
    const Rgba8 ui_border = p.border;
    const Rgba8 ui_row_bg = p.row_bg;
    const Rgba8 ui_card_bg = p.card_bg;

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

    // 2. Main translucent dossier frame.
    constexpr float kPanelX = 22.0F;
    constexpr float kPanelY = 16.0F;
    constexpr float kPanelW = 596.0F;
    constexpr float kPanelH = 416.0F;
    const Rgba8 header_accent = hc ? p.gold : LerpColor(p.electric_blue, p.green_ok, 0.42F);
    const Rgba8 header_glow = WithAlpha(header_accent, hc ? 140U : 125U);

    if (!hc)
    {
        FillRoundedRectAa(s, kPanelX + 3.0F, kPanelY + 4.0F, kPanelW, kPanelH,
            7.0F, Rgba8{2U, 5U, 12U, 110U});
    }
    FillRoundedRectAa(s, kPanelX, kPanelY, kPanelW, kPanelH, 6.0F,
        hc ? Rgba8{0U, 0U, 0U, 232U} : Rgba8{9U, 20U, 36U, 174U},
        WithAlpha(p.electric_blue, hc ? 255U : 215U), 1.5F);
    DrawIpcaScanlines(s, static_cast<int>(kPanelX + 4.0F), static_cast<int>(kPanelY + 60.0F),
        static_cast<int>(kPanelW - 8.0F), static_cast<int>(kPanelH - 64.0F), hc, 4, 14U);
    DrawIpcaCornerBrackets(s, kPanelX - 2.0F, kPanelY - 2.0F, kPanelW + 4.0F, kPanelH + 4.0F,
        16.0F, p.cyan_bright, p.electric_glow, 1.8F, 2.2F);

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
                : LerpColor(Rgba8{14U, 46U, 74U, 215U}, Rgba8{9U, 22U, 38U, 204U}, v);
            for (int px = hx0; px < hx1; ++px)
                BlendPixelRgba8(s, px, py, row_col, 1.0F);
        }

        // Mission-complete ribbon at top-right of header.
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

        DrawIpcaTextRgba8(s, "MISSION ACCOMPLISHED // IPCA DEBRIEF", 42.0F, 26.5F,
            11.8F, ui_ink, 0.13F, true, WithAlpha(header_accent, 110U), 430.0F);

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
        // Keep the mission name intact beside the tabs. Drop the redundant
        // sector prefix and internal code before reducing the text height.
        auto label = subtitle.View();
        constexpr float label_width = 362.0F;
        if (!data.location_label.empty() && MeasureIpcaTextWidth(label, 9.0F, 0.15F) > label_width)
            label = data.location_label;
        const float measured = MeasureIpcaTextWidth(label, 9.0F, 0.15F);
        const float label_height = measured > label_width
            ? std::max(6.0F, 9.0F * label_width / measured) : 9.0F;
        DrawIpcaTextRgba8(s, label, 42.0F, 50.5F + (9.0F - label_height) * 0.5F,
            label_height, p.cyan_bright, 0.15F, false, {0U, 0U, 0U, 0U}, label_width);

        // Interactive 01 COMPLETED / 02 FAILED tab pills inside header right band.
        const auto draw_tab_pill = [&](const float tx, const float tw, const std::string_view lbl,
                                       const bool active, const bool failed_accent,
                                       const bool hovered) noexcept {
            const Rgba8 active_bd = failed_accent ? (hc ? p.gold : p.amber_warn)
                                                  : (hc ? p.gold : p.cyan_bright);
            const Rgba8 fill = active
                ? (hc ? Rgba8{36U, 36U, 0U, 248U}
                      : (failed_accent ? Rgba8{66U, 32U, 24U, 232U} : Rgba8{18U, 54U, 88U, 232U}))
                : (hovered ? p.row_hover
                           : (hc ? Rgba8{12U, 12U, 12U, 236U} : Rgba8{10U, 24U, 42U, 200U}));
            FillRoundedRectAa(s, tx, 47.0F, tw, 19.0F, 2.5F, fill,
                active ? active_bd : (hovered ? (hc ? p.gold : p.cyan_bright) : WithAlpha(ui_border, 165U)),
                (active || hovered) ? 1.3F : 0.9F);
            pc_debrief_detail::DrawCenteredText(s, lbl, tx + tw * 0.5F, 52.5F, 8.0F,
                active ? (failed_accent ? (hc ? p.gold : p.amber_warn) : ui_gold)
                       : (hovered ? ui_ink : ui_muted),
                0.11F, false, {0U, 0U, 0U, 0U}, false, {}, tw - 8.0F);
        };
        draw_tab_pill(412.0F, 102.0F, "01 COMPLETED", !data.show_failed_tab, false,
            data.hover.kind == PcDebriefHitKind::TabSummary);
        draw_tab_pill(520.0F, 84.0F, "02 FAILED", data.show_failed_tab, true,
            data.hover.kind == PcDebriefHitKind::TabObjectives);
    }

    // 4. Mission Timing & Record Strip.
    {
        constexpr float kTx = 36.0F;
        constexpr float kTy = 84.0F;
        constexpr float kTw = 568.0F;
        constexpr float kTh = 36.0F;
        FillRoundedRectAa(s, kTx, kTy, kTw, kTh, 3.5F, ui_row_bg, WithAlpha(ui_border, 195U), 1.0F);
        FillRectBlend(s, static_cast<int>(kTx), static_cast<int>(kTy + 4.0F), 3,
            static_cast<int>(kTh - 8.0F), p.cyan_bright);

        DrawIpcaTextRgba8(s, "MISSION TIME", kTx + 14.0F, kTy + 5.5F, 7.5F,
            ui_muted, 0.14F, false, {0U, 0U, 0U, 0U}, 170.0F);
        StackText elapsed_str;
        pc_debrief_detail::AppendDurationMs(elapsed_str, data.elapsed_ms);
        DrawIpcaTextRgba8(s, elapsed_str.View(), kTx + 14.0F, kTy + 17.0F, 12.5F,
            ui_ink, 0.14F, true, WithAlpha(p.electric_blue, 70U), 174.0F);

        DrawLineAa(s, kTx + 196.0F, kTy + 7.0F, kTx + 196.0F, kTy + kTh - 7.0F, 1.0F,
            WithAlpha(ui_border, 150U));

        const bool offline = !data.offline_callsign.empty();
        DrawIpcaTextRgba8(s, offline ? "AGENT" : "BEST TIME", kTx + 210.0F, kTy + 5.5F, 7.5F,
            ui_muted, 0.14F, false, {0U, 0U, 0U, 0U}, 170.0F);
        StackText best_str;
        if (offline)
            best_str.Append(data.offline_callsign);
        else if (!data.best_time_label.empty())
            best_str.Append(data.best_time_label);
        else if (data.best_time_ms > 0U)
            pc_debrief_detail::AppendDurationMs(best_str, data.best_time_ms);
        else
            best_str.Append("--:--.--");
        const float name_width = ipca_ui::MeasureIpcaTextWidth(best_str.View(), 12.5F, 0.14F);
        const float label_height = offline && name_width > 198.0F ? 12.5F * 198.0F / name_width : 12.5F;
        DrawIpcaTextRgba8(s, best_str.View(), kTx + 210.0F, kTy + 17.0F, label_height,
            ui_accent, 0.14F, false, {0U, 0U, 0U, 0U}, 198.0F);

        const bool is_new_record =
            data.offline_callsign.empty() && data.elapsed_ms > 0U &&
        (data.best_time_ms == 0U || data.elapsed_ms <= data.best_time_ms);
        const Rgba8 badge_fill = is_new_record
            ? (hc ? Rgba8{40U, 40U, 0U, 245U} : Rgba8{56U, 46U, 16U, 224U})
            : (hc ? Rgba8{16U, 16U, 16U, 240U} : Rgba8{14U, 34U, 54U, 220U});
        const Rgba8 badge_border = is_new_record ? ui_gold : p.electric_blue;
        FillRoundedRectAa(s, kTx + 422.0F, kTy + 8.0F, 136.0F, 20.0F, 3.0F,
            badge_fill, badge_border, 1.1F);
        pc_debrief_detail::DrawCenteredText(s,
            offline ? "OFFLINE" : (is_new_record ? "NEW RECORD" : "TIME LOGGED"),
            kTx + 490.0F, kTy + 13.5F, 8.5F, is_new_record ? ui_gold : ui_accent,
            0.14F, false, {0U, 0U, 0U, 0U}, false, {}, 126.0F);
    }

    // 5. Left Telemetry Area: Tab 01 2x2 Cards OR Tab 02 Failed / Missed Objectives Dossier.
    const auto draw_card_shell = [&](const float x, const float y, const float w, const float h,
                                     const Rgba8 accent) noexcept {
        FillRoundedRectAa(s, x, y, w, h, 4.0F, ui_card_bg, WithAlpha(ui_border, 195U), 1.0F);
        DrawLineAa(s, x + 4.0F, y + 1.0F, x + w - 4.0F, y + 1.0F, 1.2F, WithAlpha(accent, 210U));
        FillRectBlend(s, static_cast<int>(x), static_cast<int>(y + 6.0F), 3, 22, accent);
    };
    const Rgba8 bar_track = hc ? Rgba8{18U, 18U, 18U, 235U} : Rgba8{8U, 16U, 28U, 220U};

    if (data.show_failed_tab)
    {
        constexpr float fx = 36.0F;
        constexpr float fy = 128.0F;
        constexpr float fw = 392.0F;
        constexpr float fh = 230.0F;
        const bool has_missed =
            !data.failed_objectives.empty() || data.objectives_total > data.objectives_completed;
        const Rgba8 accent = has_missed ? p.amber_warn : p.green_ok;
        draw_card_shell(fx, fy, fw, fh, accent);
        DrawIpcaTextRgba8(s, "02 // FAILED & MISSED OBJECTIVES", fx + 14.0F, fy + 12.0F, 9.0F,
            accent, 0.14F, false, {0U, 0U, 0U, 0U}, fw - 28.0F);
        DrawLineAa(s, fx + 14.0F, fy + 28.0F, fx + fw - 14.0F, fy + 28.0F, 1.0F,
            WithAlpha(ui_border, 175U));

        if (!data.failed_objectives.empty())
        {
            const std::size_t max_rows = std::min<std::size_t>(data.failed_objectives.size(), 7U);
            for (std::size_t i = 0U; i < max_rows; ++i)
            {
                const float ry = fy + 38.0F + static_cast<float>(i) * 25.0F;
                FillRoundedRectAa(s, fx + 14.0F, ry, fw - 28.0F, 21.0F, 2.5F, ui_row_bg,
                    WithAlpha(p.amber_warn, 160U), 0.9F);
                StackText row;
                row.Append("- ");
                row.Append(data.failed_objectives[i]);
                DrawIpcaTextRgba8(s, row.View(), fx + 22.0F, ry + 6.0F, 9.0F, ui_ink,
                    0.12F, false, {0U, 0U, 0U, 0U}, fw - 44.0F);
            }
        }
        else if (data.objectives_total > data.objectives_completed)
        {
            StackText miss;
            miss.Append("INCOMPLETE OBJECTIVES: ");
            miss.AppendU32(data.objectives_total - data.objectives_completed);
            miss.Append(" / ");
            miss.AppendU32(data.objectives_total);
            DrawIpcaTextRgba8(s, miss.View(), fx + 16.0F, fy + 44.0F, 11.0F, p.amber_warn,
                0.13F, true, {0U, 0U, 0U, 0U}, fw - 32.0F);
            DrawIpcaTextRgba8(s, "REPLAY MISSION TO COMPLETE ALL PRIMARY PARAMETERS",
                fx + 16.0F, fy + 70.0F, 8.8F, ui_muted, 0.12F, false, {0U, 0U, 0U, 0U}, fw - 32.0F);
        }
        else
        {
            DrawIpcaTextRgba8(s, "NONE - ALL OBJECTIVES COMPLETED", fx + 16.0F, fy + 46.0F, 11.0F,
                p.green_ok, 0.13F, true, {0U, 0U, 0U, 0U}, fw - 32.0F);
            DrawIpcaTextRgba8(s, "NO FAILED OR MISSED MISSION PARAMETERS LOGGED",
                fx + 16.0F, fy + 72.0F, 8.8F, ui_muted, 0.12F, false, {0U, 0U, 0U, 0U}, fw - 32.0F);
        }
    }
    else
    {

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
        DrawIpcaTextRgba8(s, "OBJECTIVES", cx + 12.0F, cy + 10.0F, 8.5F,
            accent, 0.15F, false, {0U, 0U, 0U, 0U}, 166.0F);

        StackText obj_val;
        obj_val.AppendU32(data.objectives_completed);
        obj_val.Append(" / ");
        obj_val.AppendU32(data.objectives_total);
        DrawIpcaTextRgba8(s, obj_val.View(), cx + 12.0F, cy + 27.0F, 16.0F,
            ui_ink, 0.12F, true, {0U, 0U, 0U, 0U}, 166.0F);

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
        const Rgba8 b_border = bonus_all ? ui_gold : WithAlpha(ui_border, 190U);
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
            bonus_all ? ui_gold : ui_accent, 0.12F, false, {0U, 0U, 0U, 0U}, false, {}, 154.0F);
    }

    // Card (1,0): Accuracy % progress bar + Hits/Shots.
    {
        constexpr float cx = 238.0F;
        constexpr float cy = 128.0F;
        constexpr float cw = 190.0F;
        constexpr float ch = 110.0F;
        const Rgba8 accent = rating.accuracy_percent >= 75U ? ui_accent : p.electric_blue;
        draw_card_shell(cx, cy, cw, ch, accent);
        DrawIpcaTextRgba8(s, "ACCURACY", cx + 12.0F, cy + 10.0F, 8.5F, accent,
            0.15F, false, {0U, 0U, 0U, 0U}, 166.0F);

        StackText acc_val;
        acc_val.AppendU32(rating.accuracy_percent);
        acc_val.AppendChar('%');
        DrawIpcaTextRgba8(s, acc_val.View(), cx + 12.0F, cy + 27.0F, 16.0F,
            rating.accuracy_percent >= 80U ? ui_gold : ui_ink, 0.12F, true,
            {0U, 0U, 0U, 0U}, 166.0F);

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
        DrawIpcaTextRgba8(s, shots_txt.View(), cx + 12.0F, cy + 80.0F, 8.5F,
            data.shots_fired == 0U ? p.green_ok : ui_muted, 0.12F, false, {0U, 0U, 0U, 0U}, 168.0F);
    }

    // Card (0,1): Hostiles Neutralized.
    {
        constexpr float cx = 36.0F;
        constexpr float cy = 248.0F;
        constexpr float cw = 190.0F;
        constexpr float ch = 110.0F;
        const Rgba8 accent = p.amber_warn;
        draw_card_shell(cx, cy, cw, ch, accent);
        DrawIpcaTextRgba8(s, "NEUTRALIZED", cx + 12.0F, cy + 10.0F, 8.5F,
            accent, 0.15F, false, {0U, 0U, 0U, 0U}, 166.0F);

        StackText npc_val;
        npc_val.AppendU32(data.npcs_neutralized);
        if (data.total_npcs > 0U)
        {
            npc_val.Append(" / ");
            npc_val.AppendU32(data.total_npcs);
        }
        DrawIpcaTextRgba8(s, npc_val.View(), cx + 12.0F, cy + 27.0F, 16.0F,
            ui_ink, 0.12F, true, {0U, 0U, 0U, 0U}, 166.0F);

        const float npc_frac = data.total_npcs == 0U
            ? (data.npcs_neutralized > 0U ? 1.0F : 0.0F)
            : static_cast<float>(std::min(data.npcs_neutralized, data.total_npcs)) /
                  static_cast<float>(data.total_npcs);
        DrawAngledParallelogramBarAa(s, cx + 12.0F, cy + 54.0F, 156.0F, 9.0F, 6.0F, npc_frac,
            accent, bar_track, WithAlpha(accent, 195U));

        DrawIpcaTextRgba8(s, "HOSTILES ENGAGED", cx + 12.0F, cy + 80.0F, 8.5F,
            ui_muted, 0.12F, false, {0U, 0U, 0U, 0U}, 168.0F);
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
        DrawIpcaTextRgba8(s, "DAMAGE TAKEN", cx + 12.0F, cy + 10.0F, 8.5F,
            accent, 0.15F, false, {0U, 0U, 0U, 0U}, 166.0F);

        StackText dmg_val;
        pc_debrief_detail::AppendDamagePoints(dmg_val, data.damage_taken);
        DrawIpcaTextRgba8(s, dmg_val.View(), cx + 12.0F, cy + 27.0F, 16.0F,
            untouched ? p.green_ok : ui_ink, 0.12F, true, {0U, 0U, 0U, 0U}, 166.0F);

        DrawIpcaTextRgba8(s, "ARMOR + HEALTH", cx + 12.0F, cy + 54.0F, 8.5F,
            ui_accent, 0.12F, false, {0U, 0U, 0U, 0U}, 166.0F);

        const std::string_view dmg_note = untouched
            ? "UNTOUCHED // GHOST"
            : (data.damage_taken <= 40U ? "LIGHT CONTACT" : "HEAVY RESISTANCE");
        DrawIpcaTextRgba8(s, dmg_note, cx + 12.0F, cy + 80.0F, 8.5F,
            untouched ? p.green_ok : ui_muted, 0.12F, false, {0U, 0U, 0U, 0U}, 168.0F);
    }
    }

    // 6. Tactical Rank Medallion Card (S / A / B / C inside glowing circular arc emblem).
    {
        constexpr float rx = 440.0F;
        constexpr float ry = 128.0F;
        constexpr float rw = 164.0F;
        constexpr float rh = 230.0F;
        constexpr float mcx = rx + rw * 0.5F;
        const bool slot_medals = !data.offline_callsign.empty() && !data.agency_medals_line.empty();
        const float mcy = slot_medals ? 214.0F : 224.0F;

        Rgba8 rank_col = p.amber_warn;
        if (rating.rank_letter == 'S')
            rank_col = ui_gold;
        else if (rating.rank_letter == 'A')
            rank_col = p.green_ok;
        else if (rating.rank_letter == 'B')
            rank_col = ui_accent;
        const Rgba8 rank_glow = WithAlpha(rank_col, hc ? 175U : 155U);

        FillRoundedRectAa(s, rx, ry, rw, rh, 4.0F, ui_card_bg,
            WithAlpha(rank_col, hc ? 255U : 190U), 1.2F);
        DrawIpcaCornerBrackets(s, rx + 4.0F, ry + 4.0F, rw - 8.0F, rh - 8.0F, 10.0F,
            rank_col, WithAlpha(rank_col, 95U), 1.3F, 1.5F);
        pc_debrief_detail::DrawCenteredText(s, "TACTICAL RANK", mcx, ry + 11.0F, 8.5F,
            ui_accent, 0.16F, false, {0U, 0U, 0U, 0U}, false, {}, rw - 16.0F);

        // Recessed dark medallion core disc.
        DrawFilledCircleAa(s, mcx, mcy, 44.0F,
            hc ? Rgba8{0U, 0U, 0U, 245U} : Rgba8{6U, 14U, 26U, 224U});

        // Twin outer tactical telemetry arcs.
        const Rgba8 outer_arc = WithAlpha(p.electric_blue, hc ? 220U : 150U);
        DrawGlowingArcAa(s, mcx, mcy, 52.0F, -0.82F * kPi, -0.18F * kPi, 1.3F,
            outer_arc, WithAlpha(p.electric_blue, 70U), 1.8F);
        DrawGlowingArcAa(s, mcx, mcy, 52.0F, 0.18F * kPi, 0.82F * kPi, 1.3F,
            outer_arc, WithAlpha(p.electric_blue, 70U), 1.8F);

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
        // 6-unit glyph body on 10-unit vertical grid centers optically on mcx.
        const float visual_w = 6.0F * (letter_h / 10.0F);
        DrawIpcaTextRgba8(s, rank_sv, mcx - visual_w * 0.5F, mcy - letter_h * 0.5F,
            letter_h, rank_col, 0.0F, true, rank_glow);

        const std::string_view rank_title = !data.agency_rank_label.empty()
            ? data.agency_rank_label
            : rating.designation;
        pc_debrief_detail::DrawCenteredText(s, rank_title, mcx, slot_medals ? 278.0F : 289.0F, 9.0F,
            rank_col, 0.13F, false, {0U, 0U, 0U, 0U}, false, {}, rw - 14.0F);

        const float score_y = slot_medals ? 296.0F : 309.0F;
        FillRoundedRectAa(s, rx + 12.0F, score_y, rw - 24.0F, 22.0F, 3.0F,
            ui_row_bg, WithAlpha(rank_col, 185U), 1.0F);
        StackText score_txt;
        score_txt.Append("RATING ");
        score_txt.AppendU32(rating.score);
        score_txt.Append(" / 100");
        pc_debrief_detail::DrawCenteredText(s, score_txt.View(), mcx, score_y + 6.5F, 8.5F,
            ui_ink, 0.12F, false, {0U, 0U, 0U, 0U}, false, {}, rw - 30.0F);

        const std::string_view badge_footer = !data.campaign_progress_line.empty()
            ? data.campaign_progress_line
            : std::string_view{"IPCA VERIFIED"};
        if (slot_medals)
        {
            // The slot has no campaign line. Give medal names two full
            // rows instead of squeezing three labels against the border.
            const auto medals = ipca_ui::MeasureIpcaTextWidth(
                data.agency_medals_line, 7.5F, 0.08F) <= rw - 20.0F
                ? pc_debrief_detail::MedalsLineSplit{data.agency_medals_line, {}}
                : pc_debrief_detail::SplitMedalsLineTwoRows(data.agency_medals_line);
            pc_debrief_detail::DrawCenteredIpcaFitted(s, medals.first, mcx,
                medals.second.empty() ? 330.0F : 325.0F, 7.5F, ui_gold, rw - 20.0F, 0.08F);
            pc_debrief_detail::DrawCenteredIpcaFitted(s, medals.second, mcx,
                339.0F, 7.5F, ui_gold, rw - 20.0F, 0.08F);
        }
        else if (data.agency_medals_line.empty())
        {
            pc_debrief_detail::DrawCenteredIpcaFitted(s, badge_footer, mcx, 339.5F, 7.5F,
                !data.campaign_progress_line.empty() ? ui_accent : ui_muted,
                rw - 14.0F, 0.12F, 4.6F);
        }
        else
        {
            constexpr float kMedalsMaxW = rw - 20.0F;
            if (ipca_ui::MeasureIpcaTextWidth(data.agency_medals_line, 4.2F, 0.10F) <= kMedalsMaxW)
            {
                pc_debrief_detail::DrawCenteredIpcaFitted(s, badge_footer, mcx, 333.5F, 6.5F,
                    !data.campaign_progress_line.empty() ? ui_accent : ui_muted,
                    rw - 14.0F, 0.12F, 4.4F);
                pc_debrief_detail::DrawCenteredIpcaFitted(s, data.agency_medals_line, mcx, 344.0F,
                    6.2F, ui_gold, kMedalsMaxW, 0.10F, 4.2F);
            }
            else
            {
                const pc_debrief_detail::MedalsLineSplit split =
                    pc_debrief_detail::SplitMedalsLineTwoRows(data.agency_medals_line);
                pc_debrief_detail::DrawCenteredIpcaFitted(s, badge_footer, mcx, 333.0F, 6.2F,
                    !data.campaign_progress_line.empty() ? ui_accent : ui_muted,
                    rw - 14.0F, 0.12F, 4.2F);
                pc_debrief_detail::DrawCenteredIpcaFitted(s, split.first, mcx, 342.0F,
                    5.4F, ui_gold, kMedalsMaxW, 0.08F, 3.3F);
                if (!split.second.empty())
                {
                    pc_debrief_detail::DrawCenteredIpcaFitted(s, split.second, mcx, 348.5F,
                        5.4F, ui_gold, kMedalsMaxW, 0.08F, 3.3F);
                }
            }
        }
    }

    // 7. Footer Key-Badge Pill Bar (keyboard or gamepad).
    {
        constexpr float fx = 36.0F;
        constexpr float fy = 368.0F;
        constexpr float fw = 568.0F;
        constexpr float fh = 44.0F;
        FillRoundedRectAa(s, fx, fy, fw, fh, 4.0F, ui_row_bg,
            WithAlpha(p.electric_blue, 195U), 1.1F);

        const std::string_view primary_act =
            data.has_next_mission ? "NEXT" : "BRIEFING";
        const auto pill_advance = [](const std::string_view key,
                                     const std::string_view act) noexcept {
            constexpr float kKeyH = 8.5F;
            constexpr float kTrack = 0.14F;
            const float kw = MeasureIpcaTextWidth(key, kKeyH, kTrack);
            const float aw = MeasureIpcaTextWidth(act, kKeyH, kTrack);
            return (kw + 10.0F) + 5.0F + aw + 12.0F;
        };
        const auto draw_footer_pill = [&](const float x, const std::string_view key,
                                          const std::string_view act,
                                          const bool hovered) noexcept -> float {
            if (hovered)
            {
                const float adv = pill_advance(key, act);
                const float max_w = std::max(0.0F, (fx + fw - 4.0F) - (x - 3.0F));
                const float hl_w = std::min(max_w, adv - 6.0F);
                FillRoundedRectAa(s, x - 3.0F, fy + 10.5F, hl_w, 23.0F, 3.0F,
                    p.row_hover, hc ? p.gold : p.cyan_bright, 1.2F);
            }
            return DrawIpcaKeyLegendPill(s, x, fy + 14.5F, key, act, hc);
        };
        const bool primary_hovered =
            (data.has_next_mission && data.hover.kind == PcDebriefHitKind::NextMission) ||
            (!data.has_next_mission && data.hover.kind == PcDebriefHitKind::ReturnBriefing);
        const bool replay_hovered = data.hover.kind == PcDebriefHitKind::ReplayMission;
        const bool briefing_hovered = data.hover.kind == PcDebriefHitKind::ReturnBriefing;
        float kx = fx + 14.0F;
        if (data.gamepad_mode)
        {
            kx = DrawIpcaKeyLegendPill(s, kx, fy + 14.5F, "L/R", "TABS", hc);
            kx = draw_footer_pill(kx, "SOUTH", primary_act, primary_hovered);
            kx = draw_footer_pill(kx, "WEST", "REPLAY", replay_hovered);
            (void)draw_footer_pill(kx, "EAST", "BRIEFING", briefing_hovered);
        }
        else
        {
            kx = DrawIpcaKeyLegendPill(s, kx, fy + 14.5F, "L/R", "TABS", hc);
            kx = draw_footer_pill(kx, "ENTER", primary_act, primary_hovered);
            kx = draw_footer_pill(kx, "R", "REPLAY", replay_hovered);
            (void)draw_footer_pill(kx, "ESC", "BRIEFING", briefing_hovered);
        }
    }
}
} // namespace omega::app
