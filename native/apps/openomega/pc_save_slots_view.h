#pragma once

#include "omega/persistence/pc_save_slot_store.h"

#include <algorithm>
#include <array>
#include <charconv>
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

namespace pc_save_slots_detail
{
using Color = std::array<std::uint8_t, 4U>;

inline void FillRect(const std::span<std::byte> pixels, const std::uint32_t x,
    const std::uint32_t y, const std::uint32_t width, const std::uint32_t height,
    const Color color) noexcept
{
    if (x >= kSaveSlotsWidth || y >= kSaveSlotsHeight)
        return;
    const std::uint32_t end_x = x + std::min(width, kSaveSlotsWidth - x);
    const std::uint32_t end_y = y + std::min(height, kSaveSlotsHeight - y);
    for (std::uint32_t py = y; py < end_y; ++py)
    {
        for (std::uint32_t px = x; px < end_x; ++px)
        {
            const std::size_t offset =
                (static_cast<std::size_t>(py) * kSaveSlotsWidth + px) * 4U;
            for (std::size_t c = 0U; c < 4U; ++c)
                pixels[offset + c] = static_cast<std::byte>(color[c]);
        }
    }
}

inline void StrokeRect(const std::span<std::byte> pixels, const std::uint32_t x,
    const std::uint32_t y, const std::uint32_t width, const std::uint32_t height,
    const std::uint32_t thickness, const Color color) noexcept
{
    if (width == 0U || height == 0U || thickness == 0U)
        return;
    const std::uint32_t t = std::min(thickness, std::min(width, height));
    FillRect(pixels, x, y, width, t, color);
    FillRect(pixels, x, y + height - t, width, t, color);
    FillRect(pixels, x, y, t, height, color);
    FillRect(pixels, x + width - t, y, t, height, color);
}

template <typename GlyphFn>
inline void DrawText(const std::span<std::byte> pixels, const std::string_view text,
    const std::uint32_t x, const std::uint32_t y, const Color color, const std::uint32_t scale,
    const std::size_t max_chars, GlyphFn&& glyph) noexcept
{
    std::uint32_t cursor = x;
    for (char ch : text.substr(0U, max_chars))
    {
        if (cursor >= kSaveSlotsWidth || 5U * scale > kSaveSlotsWidth - cursor)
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
                    FillRect(pixels, cursor + gx * scale, y + gy * scale, scale, scale, color);
                }
            }
        }
        cursor += 6U * scale;
    }
}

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

    void AppendU32(const std::uint32_t value) noexcept
    {
        std::array<char, 16U> tmp{};
        const auto [ptr, ec] = std::to_chars(tmp.data(), tmp.data() + tmp.size(), value);
        if (ec == std::errc{})
            Append(std::string_view(tmp.data(), static_cast<std::size_t>(ptr - tmp.data())));
    }

    [[nodiscard]] std::string_view View() const noexcept
    {
        return std::string_view(buf.data(), len);
    }
};
} // namespace pc_save_slots_detail

// [game/main/render thread; pure, allocation-free] Rasterizes the 640x448 lazy
// Native PC Save Slots (1..8) panel into a caller-provided RGBA8 pixel buffer.
template <typename GlyphFn>
inline void RasterizePcSaveSlotsPanelRgba8(const PcSaveSlotsRenderData& data,
    const std::span<std::byte> pixels, GlyphFn&& glyph) noexcept
{
    constexpr std::size_t kExpectedBytes =
        static_cast<std::size_t>(kSaveSlotsWidth) * kSaveSlotsHeight * 4U;
    if (pixels.size() < kExpectedBytes)
        return;

    using namespace pc_save_slots_detail;
    const Color bg = data.high_contrast ? Color{0U, 0U, 0U, 245U} : Color{10U, 15U, 24U, 236U};
    const Color frame =
        data.high_contrast ? Color{255U, 255U, 0U, 255U} : Color{76U, 134U, 168U, 255U};
    const Color row_bg =
        data.high_contrast ? Color{14U, 14U, 14U, 255U} : Color{18U, 27U, 40U, 255U};
    const Color row_sel_bg =
        data.high_contrast ? Color{255U, 255U, 0U, 255U} : Color{32U, 66U, 96U, 255U};
    const Color row_sel_ink =
        data.high_contrast ? Color{0U, 0U, 0U, 255U} : Color{255U, 255U, 255U, 255U};
    const Color ink =
        data.high_contrast ? Color{255U, 255U, 255U, 255U} : Color{229U, 240U, 246U, 255U};
    const Color muted =
        data.high_contrast ? Color{220U, 220U, 220U, 255U} : Color{144U, 168U, 188U, 255U};
    const Color accent =
        data.high_contrast ? Color{255U, 255U, 0U, 255U} : Color{126U, 219U, 235U, 255U};

    FillRect(pixels, 0U, 0U, kSaveSlotsWidth, kSaveSlotsHeight, bg);
    StrokeRect(pixels, 12U, 12U, kSaveSlotsWidth - 24U, kSaveSlotsHeight - 24U, 2U, frame);

    DrawText(pixels, "NATIVE PC SAVE SLOTS", 28U, 24U, accent, 2U, 32U, glyph);
    DrawText(pixels, "PC SAVE STORAGE 1-8", 418U, 22U, muted, 1U, 24U, glyph);
    StackLine agent_badge;
    agent_badge.Append("AGENT STYLE: #");
    agent_badge.AppendU32(data.active_agent_variant_index + 1U);
    DrawText(pixels, agent_badge.View(), 418U, 36U, accent, 1U, 24U, glyph);

    const std::string_view status = data.status_line.empty()
        ? std::string_view{"SELECT A SLOT TO SAVE, LOAD, OR CLEAR"}
        : data.status_line;
    DrawText(pixels, status, 28U, 54U, ink, 1U, 92U, glyph);

    const std::size_t slot_count =
        std::min<std::size_t>(persistence::kMaxPcSaveSlots, std::max<std::size_t>(data.slots.size(),
            persistence::kMaxPcSaveSlots));
    for (std::size_t i = 0U; i < slot_count; ++i)
    {
        const std::uint32_t row_y = 76U + static_cast<std::uint32_t>(i) * 40U;
        const bool selected = (i == data.selected_slot);
        FillRect(pixels, 24U, row_y, 592U, 34U, selected ? row_sel_bg : row_bg);
        StrokeRect(pixels, 24U, row_y, 592U, 34U, selected ? 2U : 1U, selected ? accent : frame);

        const Color text_color = selected ? row_sel_ink : ink;
        StackLine line;
        line.Append(selected ? "> SLOT " : "  SLOT ");
        line.AppendU32(static_cast<std::uint32_t>(i + 1U));
        line.Append("  ");
        if (i < data.slots.size() && data.slots[i].occupied)
        {
            const auto& s = data.slots[i];
            line.Append(s.label.empty() ? std::string_view{"SAVED"} : std::string_view{s.label});
            if (!s.level_code.empty())
            {
                line.Append(" | ");
                line.Append(s.level_code);
            }
            line.Append(" | HP:");
            line.AppendU32(s.player_health);
            line.Append(" AMMO:");
            line.AppendU32(s.player_ammo);
            if (!s.agent_name.empty())
            {
                line.Append(" | ");
                line.Append(s.agent_name);
            }
            if (s.imported_from_ps2_card)
                line.Append(" [PS2]");
        }
        else
        {
            line.Append("[EMPTY]");
        }
        DrawText(pixels, line.View(), 34U, row_y + 12U, text_color, 1U, 90U, glyph);
    }

    FillRect(pixels, 24U, 400U, 592U, 26U, row_bg);
    StrokeRect(pixels, 24U, 400U, 592U, 26U, 1U, frame);
    DrawText(pixels, "LEFT/RIGHT AGENT  UP/DOWN SLOT  ENTER SAVE  L LOAD  DEL CLEAR  ESC CLOSE",
        34U, 409U, accent, 1U, 92U, glyph);
}
} // namespace omega::app
