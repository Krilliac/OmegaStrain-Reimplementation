#pragma once

#include "agent_name.h"
#include "ipca_ui_theme.h"

namespace omega::app
{
struct NameKeyRect
{
    float x, y, width, height;
    [[nodiscard]] bool Contains(double px, double py) const noexcept
    {
        return px >= x && px < x + width && py >= y && py < y + height;
    }
};

[[nodiscard]] constexpr NameKeyRect AgentKeyRect(std::size_t i) noexcept
{
    return {27.0F + 29.0F * static_cast<float>(i % AgentNameEditor::columns),
            153.0F + 34.0F * static_cast<float>(i / AgentNameEditor::columns), 26, 28};
}

inline constexpr std::array<NameKeyRect, 3> kNameButtons{{
    {27, 337, 90, 35}, {125, 337, 90, 35}, {223, 337, 90, 35}}};

inline void CollectNameClick(AgentNameInput& input, double x, double y) noexcept
{
    for (std::size_t i = 0; i < AgentNameEditor::keys.size(); ++i)
        if (AgentKeyRect(i).Contains(x, y))
        {
            input.Push(NameAction::Type, AgentNameEditor::keys[i]);
            return;
        }
    constexpr std::array actions{NameAction::Erase, NameAction::Cancel, NameAction::Confirm};
    for (std::size_t i = 0; i < actions.size(); ++i)
        if (kNameButtons[i].Contains(x, y))
        {
            input.Push(actions[i]);
            return;
        }
}

// Compose onto the existing 640 x 448 menu before its texture is published.
// The 3D preview starts beyond x=348 and has its own depth and draw list.
inline void DrawAgentName(const std::span<std::uint8_t> pixels,
    const AgentNameEditor& editor, const bool high_contrast) noexcept
{
    using namespace ipca_ui;
    const auto s = MakeSurface(pixels, 640U, 448U);
    if (!s.valid())
        return;
    const auto p = IpcaPalette::Make(high_contrast);
    const auto text = [&](std::string_view value, float x, float y, float h, Rgba8 color) {
        DrawIpcaTextRgba8(s, value, x, y, h, color, 0.10F, false);
    };
    if (!editor.open)
    {
        if (editor.accepted.size)
        {
            FillRoundedRectAa(s, 18, 278, 310, 34, 4, p.backdrop_opaque, p.border, 1);
            text("AGENT", 30, 291, 8, p.cyan_bright);
            text(editor.accepted.View(), 85, 290, 10, p.ink);
        }
        return;
    }

    // Replace inactive menu hints for the duration of the modal.
    FillRectBlend(s, 250, 15, 390, 36, p.backdrop_opaque);
    text("TYPE, CLICK OR USE THE D-PAD", 286, 28, 10, p.cyan_bright);
    FillRectBlend(s, 0, 400, 640, 48, p.backdrop_opaque);
    DrawLineAa(s, 10, 401, 630, 401, 1, p.border);
    text("BACKSPACE / WEST   ERASE", 19, 420, 9, p.ink);
    text("ESC / EAST   CANCEL", 247, 420, 9, p.ink);
    text("ENTER / START   APPLY", 452, 420, 9, p.gold);
    FillRoundedRectAa(s, 10, 56, 324, 336, 7, p.backdrop_opaque,
        high_contrast ? p.gold : p.electric_blue, 1.5F);
    text("AGENT NAME", 29, 74, 13, p.cyan_bright);
    StackText count;
    count.AppendU32(static_cast<std::uint32_t>(editor.draft.size));
    count.Append(" / 24");
    text(count.View(), 258, 76, 9, p.ink);
    FillRoundedRectAa(s, 27, 101, 290, 37, 4, p.card_bg, p.border, 1);
    text(editor.draft.View(), 38, 113, 12, p.ink);
    if (editor.draft.size < editor.draft.bytes.size())
    {
        const float x = 39 + MeasureIpcaTextWidth(editor.draft.View(), 12, 0.10F);
        DrawLineAa(s, x, 111, x, 127, 1.5F, p.gold);
    }
    for (std::size_t i = 0; i < editor.keys.size(); ++i)
    {
        const auto [x, y, w, h] = AgentKeyRect(i);
        const bool selected = editor.cursor == i;
        FillRoundedRectAa(s, x, y, w, h, 3, selected ? p.gold : p.card_bg,
            selected ? p.ink : p.border, 1);
        const auto label = editor.keys[i] == ' ' ? std::string_view{"SP"} : editor.keys.substr(i, 1);
        text(label, x + (label.size() == 1 ? 9.0F : 5.0F), y + 9, 10,
            selected ? p.dark_ink : p.ink);
    }
    DrawLineAa(s, 28, 299, 315, 299, 1, p.border);
    text("SOUTH  ADD LETTER      SP  SPACE", 29, 312, 9, p.cyan_bright);
    constexpr std::array<std::string_view, 3> labels{"ERASE", "CANCEL", "APPLY"};
    for (std::size_t i = 0; i < labels.size(); ++i)
    {
        const auto [x, y, w, h] = kNameButtons[i];
        const bool apply = i == 2;
        FillRoundedRectAa(s, x, y, w, h, 4, apply ? p.gold : p.card_bg, p.border, 1);
        text(labels[i], x + (w - MeasureIpcaTextWidth(labels[i], 10, 0.1F)) / 2,
            y + 12, 10, apply ? p.dark_ink : p.ink);
    }
}
} // namespace omega::app
