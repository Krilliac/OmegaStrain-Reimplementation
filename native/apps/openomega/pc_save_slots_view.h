#pragma once

#include "ipca_ui_theme.h"
#include "vanilla_fnt_text_renderer.h"
#include "omega/persistence/pc_save_slot_store.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace omega::app
{
inline constexpr std::uint32_t kSaveSlotsWidth = 640U;
inline constexpr std::uint32_t kSaveSlotsHeight = 448U;

enum class PcSaveSlotsHitKind : std::uint8_t
{
    None = 0U,
    SlotRow,
    AgentBadge,
};

struct PcSaveSlotsHitResult
{
    PcSaveSlotsHitKind kind = PcSaveSlotsHitKind::None;
    std::size_t slot_index = 0U;

    [[nodiscard]] constexpr bool operator==(const PcSaveSlotsHitResult&) const = default;
};

struct PcSaveSlotsRenderData
{
    std::span<const persistence::PcSaveSlotSummary> slots{};
    std::size_t selected_slot = 0U;
    std::string_view status_line{};
    bool high_contrast = false;
    std::uint32_t active_agent_variant_index = 0U;
    bool vanilla_disc_style = false;
    VanillaBitmapFontView vanilla_font{};
    const std::uint8_t* disc_backdrop_rgba8 = nullptr;
    std::uint32_t disc_backdrop_width = 0U;
    std::uint32_t disc_backdrop_height = 0U;
    PcSaveSlotsHitResult hover{};
};
using PcSaveSlotsViewData = PcSaveSlotsRenderData;

// [any thread; pure, allocation-free] Half-open hit test over the 640x448 PC Save Slots panel.
// Matches the exact Slot 1..8 row geometry and top-right AGENT badge in both CustomIpca/WCAG
// and VanillaDisc layouts. Out-of-bounds and non-finite coordinates return None.
[[nodiscard]] inline PcSaveSlotsHitResult PcSaveSlotsHitAt(
    const float x, const float y, const bool vanilla_disc_layout) noexcept
{
    if (!(std::isfinite(x) && std::isfinite(y)) || x < 0.0F || y < 0.0F ||
        x >= static_cast<float>(kSaveSlotsWidth) || y >= static_cast<float>(kSaveSlotsHeight))
    {
        return {};
    }

    if (vanilla_disc_layout)
    {
        // Top-right AGENT badge inside VanillaDisc header (x=440..618, y=17..40).
        if (x >= 440.0F && x < 618.0F && y >= 17.0F && y < 40.0F)
            return {PcSaveSlotsHitKind::AgentBadge, 0U};

        // 8 save slot rows (y = 68 + i * 37, row hit height = 30px cleanly above y=370 divider).
        if (x >= 24.0F && x < 616.0F)
        {
            for (std::size_t i = 0U; i < persistence::kMaxPcSaveSlots; ++i)
            {
                const float row_y = 68.0F + static_cast<float>(i) * 37.0F;
                if (y >= row_y && y < row_y + 30.0F)
                    return {PcSaveSlotsHitKind::SlotRow, i};
            }
        }
        return {};
    }

    // Top-right AGENT badge inside CustomIpca/WCAG header (x=476..616, y=20..46).
    if (x >= 476.0F && x < 616.0F && y >= 20.0F && y < 46.0F)
        return {PcSaveSlotsHitKind::AgentBadge, 0U};

    // 8 save slot rows in CustomIpca/WCAG (x=24..616, y = 74 + i * 39.5, height = 34px).
    if (x >= 24.0F && x < 616.0F)
    {
        for (std::size_t i = 0U; i < persistence::kMaxPcSaveSlots; ++i)
        {
            const float row_y = 74.0F + static_cast<float>(i) * 39.5F;
            if (y >= row_y && y < row_y + 34.0F)
                return {PcSaveSlotsHitKind::SlotRow, i};
        }
    }
    return {};
}

// [game/main/render thread; pure, allocation-free] Rasterizes the 640x448 IPCA Agency
// Native PC Save Slots (1..8) panel with translucent deep-navy glass (alpha=216 standard,
// alpha=245 WCAG high-contrast) into a caller-provided RGBA8 buffer.
template <typename GlyphFn>
inline void RasterizePcSaveSlotsPanelRgba8(const PcSaveSlotsRenderData& data,
    const std::span<std::byte> pixels, GlyphFn&& glyph) noexcept
{
    (void)glyph;
    using namespace ipca_ui;
    const Rgba8Surface s = MakeSurface(pixels, kSaveSlotsWidth, kSaveSlotsHeight);
    if (!s.valid())
        return;

    if (data.vanilla_disc_style && !data.high_contrast)
    {
        const bool has_disc_backdrop =
            data.disc_backdrop_rgba8 != nullptr &&
            data.disc_backdrop_width > 0U && data.disc_backdrop_height > 0U;
        vanilla_fnt_detail::DrawPs2DiscModalBackdropRgba8(s, data.disc_backdrop_rgba8,
            data.disc_backdrop_width, data.disc_backdrop_height, 236U, false);
        const float frame_bottom = has_disc_backdrop ? 391.5F : 434.5F;
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, 626.0F, 13.5F);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, 626.0F, frame_bottom);
        vanilla_fnt_detail::DrawPs2MetallicVerticalRule(s, 14.5F, 14.0F, frame_bottom - 0.5F);
        vanilla_fnt_detail::DrawPs2MetallicVerticalRule(s, 625.5F, 14.0F, frame_bottom - 0.5F);

        const Rgba8 ps2_white{238U, 246U, 255U, 255U};
        const Rgba8 ps2_ice{148U, 214U, 252U, 255U};
        const Rgba8 ps2_silver{186U, 212U, 232U, 244U};
        const Rgba8 ps2_muted{128U, 162U, 192U, 232U};
        const Rgba8 ps2_gold{248U, 214U, 96U, 255U};
        const Rgba8 ps2_glow{54U, 152U, 238U, 108U};
        const Rgba8 ps2_hairline{122U, 160U, 194U, 96U};

        const std::uint32_t body_idx = data.active_agent_variant_index & 0xFFU;
        const std::uint32_t head_idx = (data.active_agent_variant_index >> 8U) & 0xFFU;
        StackText agent_badge;
        if (head_idx == 0U)
        {
            agent_badge.Append("AGENT #");
            agent_badge.AppendU32(body_idx + 1U);
        }
        else
        {
            agent_badge.Append("AGENT B");
            agent_badge.AppendU32(body_idx + 1U);
            agent_badge.Append("/H");
            agent_badge.AppendU32(head_idx + 1U);
        }
        const float bw = std::min(156.0F,
            MeasureVanillaBitmapTextWidth(data.vanilla_font, agent_badge.View(), 9.2F, 1.0F));
        const float bx = std::max(440.0F, 610.0F - bw);
        const float header_max_w = std::max(120.0F, bx - 14.0F - 28.0F);

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "AGENT DATA / SAVE SLOTS",
            28.0F, 21.0F, 12.0F, ps2_white, true, ps2_glow, header_max_w);
        const std::string_view status = data.status_line.empty()
            ? std::string_view{"SELECT A SLOT TO SAVE, LOAD, OR CLEAR"}
            : data.status_line;
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, status,
            28.0F, 42.0F, 8.6F, ps2_ice, true, {0U, 0U, 0U, 0U}, header_max_w);

        if (data.hover.kind == PcSaveSlotsHitKind::AgentBadge)
        {
            FillRoundedRectAa(s, bx - 6.0F, 18.0F, bw + 12.0F, 19.0F, 2.0F,
                Rgba8{18U, 52U, 86U, 215U}, ps2_ice, 1.2F);
        }
        vanilla_fnt_detail::DrawPs2SelectionBrackets(s, bx, 23.0F, bw, 9.2F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, agent_badge.View(),
            bx, 23.0F, 9.2F, ps2_gold, true, {0U, 0U, 0U, 0U}, 156.0F);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 62.0F);

        const std::size_t slot_count = std::min<std::size_t>(
            persistence::kMaxPcSaveSlots,
            std::max<std::size_t>(data.slots.size(), persistence::kMaxPcSaveSlots));
        for (std::size_t i = 0U; i < slot_count; ++i)
        {
            const float row_y = 68.0F + static_cast<float>(i) * 37.0F;
            const bool selected = (i == data.selected_slot);
            const bool hovered = !selected &&
                data.hover.kind == PcSaveSlotsHitKind::SlotRow && data.hover.slot_index == i;
            if (selected)
            {
                vanilla_fnt_detail::DrawPs2SelectionBrackets(s, 32.0F, row_y + 7.0F, 576.0F, 11.5F);
            }
            else if (hovered)
            {
                FillRoundedRectAa(s, 26.0F, row_y + 1.0F, 588.0F, 26.0F, 2.0F,
                    Rgba8{14U, 42U, 72U, 155U}, Rgba8{120U, 194U, 248U, 195U}, 1.0F);
            }
            else
            {
                DrawLineAa(s, 28.0F, row_y + 27.0F, 612.0F, row_y + 27.0F, 0.75F, ps2_hairline);
            }

            StackText line;
            line.Append("SLOT ");
            line.AppendU32(static_cast<std::uint32_t>(i + 1U));
            line.Append("  -  ");
            if (i < data.slots.size() && data.slots[i].occupied)
            {
                const auto& slot = data.slots[i];
                line.Append(slot.label.empty() ? std::string_view{"SAVED"} : std::string_view{slot.label});
                if (!slot.level_code.empty())
                {
                    line.Append(" | ");
                    line.Append(slot.level_code);
                }
                line.Append(" | HP:");
                line.AppendU32(slot.player_health);
                line.Append(" AMMO:");
                line.AppendU32(slot.player_ammo);
                if (!slot.agent_name.empty() && slot.agent_name != slot.label)
                {
                    line.Append(" | ");
                    line.Append(slot.agent_name);
                }
                if (slot.imported_from_ps2_card)
                    line.Append(" [PS2]");
            }
            else
            {
                line.Append("[EMPTY SLOT]");
            }

            const bool occupied = (i < data.slots.size() && data.slots[i].occupied);
            const Rgba8 text_col = selected
                ? ps2_gold
                : (hovered ? ps2_white : (occupied ? ps2_silver : ps2_muted));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, line.View(),
                38.0F, row_y + 8.0F, 9.6F, text_col, true,
                selected ? ps2_glow : Rgba8{0U, 0U, 0U, 0U}, 564.0F);
        }

        vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 370.0F);
        const std::string_view legend =
            "[L/R] AGENT   [U/D] SLOT   [ENTER] SAVE   [L] LOAD   [DEL] CLEAR   [ESC] CLOSE";
        const float lw = std::min(584.0F,
            MeasureVanillaBitmapTextWidth(data.vanilla_font, legend, 8.2F, 1.0F));
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, legend,
            320.0F - lw * 0.5F, 378.0F, 8.2F, ps2_ice, true, {0U, 0U, 0U, 0U}, 584.0F);
        return;
    }

    const IpcaPalette p = IpcaPalette::Make(data.high_contrast);
    // Preserve exact HC pixel (0,0) = {0, 0, 0, 245} and translucent standard glass {8, 16, 29, 216}.
    const Rgba8 outer_bg =
        data.high_contrast ? Rgba8{0U, 0U, 0U, 245U} : p.backdrop_glass;
    ClearSurface(s, outer_bg);

    FillRoundedRectAa(s, 12.0F, 12.0F, static_cast<float>(kSaveSlotsWidth - 24U),
        static_cast<float>(kSaveSlotsHeight - 24U), 5.0F, p.panel_glass, p.electric_blue, 1.5F);

    // Compute top-right Agent Style badge bounds first so header subtitle clamps cleanly before it.
    const std::uint32_t body_idx = data.active_agent_variant_index & 0xFFU;
    const std::uint32_t head_idx = (data.active_agent_variant_index >> 8U) & 0xFFU;
    StackText agent_badge;
    if (head_idx == 0U)
    {
        agent_badge.Append("AGENT #");
        agent_badge.AppendU32(body_idx + 1U);
    }
    else
    {
        agent_badge.Append("AGENT B");
        agent_badge.AppendU32(body_idx + 1U);
        agent_badge.Append("/H");
        agent_badge.AppendU32(head_idx + 1U);
    }
    const float badge_w = MeasureIpcaTextWidth(agent_badge.View(), 10.0F, 0.14F) + 18.0F;
    const float badge_x = std::max(380.0F, 614.0F - badge_w);

    const std::string_view status = data.status_line.empty()
        ? std::string_view{"SELECT A SLOT TO SAVE, LOAD, OR CLEAR"}
        : data.status_line;
    DrawIpcaHeaderBanner(s, 14.0F, 14.0F, static_cast<float>(kSaveSlotsWidth - 28U), 52.0F,
        "NATIVE PC SAVE SLOTS", "", data.high_contrast);
    {
        const float sub_max_w = std::max(80.0F, badge_x - 10.0F - 34.0F);
        const float sub_measured = MeasureIpcaTextWidth(status, 9.5F, 0.18F);
        const float sub_h = (sub_measured > sub_max_w && sub_measured > 1.0e-3F)
            ? std::max(7.0F, 9.5F * (sub_max_w / sub_measured))
            : 9.5F;
        const float sub_y = 45.0F + (9.5F - sub_h) * 0.5F;
        DrawIpcaTextRgba8(s, status, 34.0F, sub_y, sub_h, p.cyan_bright, 0.18F, false,
            {0U, 0U, 0U, 0U}, sub_max_w);
    }

    const bool badge_hovered = data.hover.kind == PcSaveSlotsHitKind::AgentBadge;
    FillRoundedRectAa(s, badge_x, 22.0F, badge_w, 22.0F, 3.0F,
        badge_hovered
            ? (data.high_contrast ? Rgba8{44U, 44U, 0U, 255U} : Rgba8{30U, 76U, 124U, 248U})
            : (data.high_contrast ? Rgba8{20U, 20U, 20U, 255U} : Rgba8{18U, 48U, 82U, 232U}),
        badge_hovered ? p.gold : p.cyan_bright, badge_hovered ? 1.5F : 1.1F);
    DrawIpcaTextRgba8(s, agent_badge.View(), badge_x + 9.0F, 28.0F, 10.0F, p.gold, 0.14F, false);

    const std::size_t slot_count = std::min<std::size_t>(
        persistence::kMaxPcSaveSlots,
        std::max<std::size_t>(data.slots.size(), persistence::kMaxPcSaveSlots));
    for (std::size_t i = 0U; i < slot_count; ++i)
    {
        const float row_y = 74.0F + static_cast<float>(i) * 39.5F;
        const bool selected = (i == data.selected_slot);
        const bool hovered = !selected &&
            data.hover.kind == PcSaveSlotsHitKind::SlotRow && data.hover.slot_index == i;
        if (selected)
        {
            DrawIpcaSelectionBrackets(s, 24.0F, row_y, 592.0F, 34.0F, data.high_contrast);
        }
        else
        {
            FillRoundedRectAa(s, 24.0F, row_y, 592.0F, 34.0F, 3.0F,
                hovered ? p.row_hover : p.row_bg,
                hovered ? p.cyan_bright : WithAlpha(p.border, 165U), hovered ? 1.4F : 1.0F);
        }

        StackText line;
        line.Append("SLOT ");
        line.AppendU32(static_cast<std::uint32_t>(i + 1U));
        line.Append("  //  ");
        if (i < data.slots.size() && data.slots[i].occupied)
        {
            const auto& slot = data.slots[i];
            line.Append(slot.label.empty() ? std::string_view{"SAVED"} : std::string_view{slot.label});
            if (!slot.level_code.empty())
            {
                line.Append(" | ");
                line.Append(slot.level_code);
            }
            line.Append(" | HP:");
            line.AppendU32(slot.player_health);
            line.Append(" AMMO:");
            line.AppendU32(slot.player_ammo);
            if (!slot.agent_name.empty() && slot.agent_name != slot.label)
            {
                line.Append(" | ");
                line.Append(slot.agent_name);
            }
            if (slot.imported_from_ps2_card)
                line.Append(" [PS2]");
        }
        else
        {
            line.Append("[EMPTY SLOT]");
        }

        const bool occupied = (i < data.slots.size() && data.slots[i].occupied);
        const Rgba8 text_col = selected ? p.gold : ((occupied || hovered) ? p.ink : p.muted);
        const float row_measured = MeasureIpcaTextWidth(line.View(), 11.0F, 0.13F);
        const float row_text_h = (row_measured > 564.0F && row_measured > 1.0e-3F)
            ? std::max(7.0F, 11.0F * (564.0F / row_measured))
            : 11.0F;
        const float row_text_y = row_y + 11.0F + (11.0F - row_text_h) * 0.5F;
        DrawIpcaTextRgba8(s, line.View(), 38.0F, row_text_y, row_text_h, text_col, 0.13F, true,
            selected ? WithAlpha(p.electric_blue, 95U) : Rgba8{0U, 0U, 0U, 0U}, 564.0F);
    }

    FillRoundedRectAa(s, 24.0F, 396.0F, 592.0F, 28.0F, 3.0F, p.row_bg,
        WithAlpha(p.electric_blue, 175U), 1.0F);
    float kx = 32.0F;
    kx = DrawIpcaKeyLegendPill(s, kx, 402.5F, "L/R", "AGENT", data.high_contrast);
    kx = DrawIpcaKeyLegendPill(s, kx, 402.5F, "U/D", "SLOT", data.high_contrast);
    kx = DrawIpcaKeyLegendPill(s, kx, 402.5F, "ENTER", "SAVE", data.high_contrast);
    kx = DrawIpcaKeyLegendPill(s, kx, 402.5F, "L", "LOAD", data.high_contrast);
    kx = DrawIpcaKeyLegendPill(s, kx, 402.5F, "DEL", "CLEAR", data.high_contrast);
    (void)DrawIpcaKeyLegendPill(s, kx, 402.5F, "ESC", "CLOSE", data.high_contrast);
}
} // namespace omega::app
