#pragma once

#include "ipca_ui_theme.h"
#include "omega/persistence/pc_save_slot_store.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace omega::app
{
inline constexpr std::uint32_t kSaveSlotsWidth = 640U;
inline constexpr std::uint32_t kSaveSlotsHeight = 448U;

struct PcSaveSlotsRenderData
{
    std::span<const persistence::PcSaveSlotSummary> slots{};
    std::size_t selected_slot = 0U;
    std::string_view status_line{};
    bool high_contrast = false;
    std::uint32_t active_agent_variant_index = 0U;
};
using PcSaveSlotsViewData = PcSaveSlotsRenderData;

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

    const IpcaPalette p = IpcaPalette::Make(data.high_contrast);
    // Preserve exact HC pixel (0,0) = {0, 0, 0, 245} and translucent standard glass {8, 16, 29, 216}.
    const Rgba8 outer_bg =
        data.high_contrast ? Rgba8{0U, 0U, 0U, 245U} : p.backdrop_glass;
    ClearSurface(s, outer_bg);

    FillRoundedRectAa(s, 12.0F, 12.0F, static_cast<float>(kSaveSlotsWidth - 24U),
        static_cast<float>(kSaveSlotsHeight - 24U), 5.0F, p.panel_glass, p.electric_blue, 1.5F);

    const std::string_view status = data.status_line.empty()
        ? std::string_view{"SELECT A SLOT TO SAVE, LOAD, OR CLEAR"}
        : data.status_line;
    DrawIpcaHeaderBanner(s, 14.0F, 14.0F, static_cast<float>(kSaveSlotsWidth - 28U), 52.0F,
        "NATIVE PC SAVE SLOTS", status, data.high_contrast);

    // Top-right Agent Style glowing badge inside header.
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
    FillRoundedRectAa(s, badge_x, 22.0F, badge_w, 22.0F, 3.0F,
        data.high_contrast ? Rgba8{20U, 20U, 20U, 255U} : Rgba8{18U, 48U, 82U, 232U},
        p.cyan_bright, 1.1F);
    DrawIpcaTextRgba8(s, agent_badge.View(), badge_x + 9.0F, 28.0F, 10.0F, p.gold, 0.14F, false);

    const std::size_t slot_count = std::min<std::size_t>(
        persistence::kMaxPcSaveSlots,
        std::max<std::size_t>(data.slots.size(), persistence::kMaxPcSaveSlots));
    for (std::size_t i = 0U; i < slot_count; ++i)
    {
        const float row_y = 74.0F + static_cast<float>(i) * 39.5F;
        const bool selected = (i == data.selected_slot);
        if (selected)
        {
            DrawIpcaSelectionBrackets(s, 24.0F, row_y, 592.0F, 34.0F, data.high_contrast);
        }
        else
        {
            FillRoundedRectAa(s, 24.0F, row_y, 592.0F, 34.0F, 3.0F, p.row_bg,
                WithAlpha(p.border, 165U), 1.0F);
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
            if (!slot.agent_name.empty())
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
        const Rgba8 text_col = selected ? p.gold : (occupied ? p.ink : p.muted);
        DrawIpcaTextRgba8(s, line.View(), 38.0F, row_y + 11.0F, 11.0F, text_col, 0.13F, true,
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
