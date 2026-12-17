#pragma once

#include "briefing_controls_panel.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace omega::app
{
inline constexpr std::array<runtime::LogicalInputAction, 16U> kPcControlsActions{{
    runtime::LogicalInputAction::MoveForward, runtime::LogicalInputAction::MoveBack,
    runtime::LogicalInputAction::MoveLeft, runtime::LogicalInputAction::MoveRight,
    runtime::LogicalInputAction::PrimaryFire, runtime::LogicalInputAction::SecondaryTarget,
    runtime::LogicalInputAction::ToggleCamera, runtime::LogicalInputAction::Jump,
    runtime::LogicalInputAction::Sprint, runtime::LogicalInputAction::Crouch,
    runtime::LogicalInputAction::Reload, runtime::LogicalInputAction::ToggleCover,
    runtime::LogicalInputAction::ThrowProjectile, runtime::LogicalInputAction::ToggleMouseLook,
    runtime::LogicalInputAction::SelectPrimary, runtime::LogicalInputAction::SelectSidearm,
}};

namespace pc_controls_detail
{
using Color = std::array<std::uint8_t, 4U>;
inline constexpr std::size_t kWidth = 640U;
inline constexpr std::size_t kHeight = 448U;
inline constexpr Color kInk{229U, 240U, 246U, 255U};
inline constexpr Color kMuted{137U, 163U, 183U, 255U};
inline constexpr Color kIce{126U, 219U, 235U, 255U};
inline constexpr Color kAmber{255U, 204U, 123U, 255U};
inline constexpr std::array<std::string_view, 16U> kLabels{{
    "MOVE FORWARD", "MOVE BACK", "MOVE LEFT", "MOVE RIGHT",
    "FIRE", "TARGET / AIM", "CAMERA", "JUMP",
    "SPRINT", "CROUCH", "RELOAD", "COVER",
    "THROW", "MOUSE LOOK", "PRIMARY SLOT", "SIDEARM SLOT",
}};

inline void Rectangle(const std::span<std::byte> pixels, const std::size_t x,
    const std::size_t y, const std::size_t width, const std::size_t height,
    const Color color) noexcept
{
    if (x >= kWidth || y >= kHeight)
        return;
    const auto end_x = x + std::min(width, kWidth - x);
    const auto end_y = y + std::min(height, kHeight - y);
    for (std::size_t py = y; py < end_y; ++py)
        for (std::size_t px = x; px < end_x; ++px)
        {
            const auto offset = (py * kWidth + px) * 4U;
            for (std::size_t channel = 0U; channel < 4U; ++channel)
                pixels[offset + channel] = static_cast<std::byte>(color[channel]);
        }
}

template <class Glyph>
void Text(const std::span<std::byte> pixels, const std::string_view text,
    const std::size_t x, const std::size_t y, const Color color, const std::size_t scale,
    const std::size_t max_chars, Glyph& glyph) noexcept
{
    std::size_t cursor = x;
    for (char ch : text.substr(0U, max_chars))
    {
        if (cursor >= kWidth || 5U * scale > kWidth - cursor)
            break;
        if (ch >= 'a' && ch <= 'z')
            ch = static_cast<char>(ch - ('a' - 'A'));
        const auto rows = glyph(ch);
        for (std::size_t gy = 0U; gy < 7U; ++gy)
            for (std::size_t gx = 0U; gx < 5U; ++gx)
                if ((rows[gy] & (1U << (4U - gx))) != 0U)
                    Rectangle(pixels, cursor + gx * scale, y + gy * scale,
                        scale, scale, color);
        cursor += 6U * scale;
    }
}
} // namespace pc_controls_detail

// Main-thread, allocation-free RGBA8 panel. Only the first 640x448 pixels are
// written. Selected is an index into kPcControlsActions, with outliers clamped.
// Glyph supplies seven rows of five-bit uppercase glyphs. Status is caller-owned.
// Secondary selects the displayed and edited binding slot. Pad-enabled adds
// browsing and capture guidance; supported device tokens come from the profile.
template <class Glyph>
void RasterizePcControls(const std::span<std::byte> pixels,
    const runtime::InputBindingProfile& profile, const std::size_t selected,
    const bool capturing, const bool dirty, const std::string_view status, Glyph glyph,
    const bool secondary = false, const bool pad_enabled = false) noexcept
{
    using namespace pc_controls_detail;
    if (pixels.size() < kWidth * kHeight * 4U)
        return;
    Rectangle(pixels, 0U, 0U, kWidth, kHeight, {9U, 16U, 25U, 255U});
    // Quiet blue depth and a single bright edge keep the controls readable over
    // every scene without requiring alpha compositing or another draw pass.
    for (std::size_t y = 0U; y < 72U; ++y)
    {
        const auto blue = static_cast<std::uint8_t>(39U - y / 8U);
        Rectangle(pixels, 0U, y, kWidth, 1U, {14U, 27U, blue, 255U});
    }
    Rectangle(pixels, 24U, 22U, 3U, 34U, kIce);
    Text(pixels, "OPENOMEGA  /  PC INPUT", 38U, 21U, kIce, 1U, 32U, glyph);
    Text(pixels, "CONTROLS", 36U, 35U, kInk, 3U, 20U, glyph);
    Rectangle(pixels, 216U, 36U, 195U, 25U, {27U, 53U, 70U, 255U});
    Rectangle(pixels, 216U, 36U, 3U, 25U, capturing ? kAmber : kIce);
    Text(pixels, secondary ? "SECONDARY" : "PRIMARY", 227U, 42U,
        capturing ? kAmber : kIce, 2U, 9U, glyph);
    if (!pad_enabled)
        Text(pixels, "TAB", 377U, 45U, capturing ? kMuted : kInk, 1U, 3U, glyph);
    else if (!capturing)
        Text(pixels, "NORTH/TAB", 347U, 45U, kInk, 1U, 9U, glyph);
    Text(pixels, dirty ? "UNSAVED CHANGES" : "ACTIVE BINDINGS", 438U, 21U,
        dirty ? kAmber : kMuted, 1U, 25U, glyph);
    const std::string_view close_hint = pad_enabled
        ? (capturing ? "ESC/F2 CANCEL" : (dirty ? "EAST DISCARD" : "EAST CLOSE"))
        : (capturing ? "ESC  CANCEL" : "F2 / ESC  CLOSE");
    Text(pixels, close_hint,
        438U, 39U, kInk, 2U, 15U, glyph);
    Rectangle(pixels, 24U, 71U, 592U, 1U, {44U, 68U, 87U, 255U});
    Text(pixels, "MOVEMENT AND AIM", 30U, 86U, kMuted, 1U, 25U, glyph);
    Text(pixels, "ACTIONS AND EQUIPMENT", 338U, 86U, kMuted, 1U, 32U, glyph);
    const auto active = std::min(selected, kPcControlsActions.size() - 1U);
    for (std::size_t i = 0U; i < kPcControlsActions.size(); ++i)
    {
        const auto x = 24U + (i / 8U) * 308U;
        const auto y = 104U + (i % 8U) * 32U;
        const bool focused = i == active;
        const Color accent = capturing && focused ? kAmber : kIce;
        Rectangle(pixels, x, y, 284U, 28U, focused
            ? Color{27U, 53U, 70U, 255U} : Color{15U, 27U, 39U, 255U});
        Rectangle(pixels, x, y, 3U, 28U, focused ? accent : Color{33U, 49U, 65U, 255U});
        if (focused)
        {
            Rectangle(pixels, x + 3U, y, 281U, 1U, {55U, 89U, 108U, 255U});
            Rectangle(pixels, x + 3U, y + 27U, 281U, 1U, {55U, 89U, 108U, 255U});
        }
        Text(pixels, kLabels[i], x + 13U, y + 7U, focused ? kInk : kMuted,
            2U, 13U, glyph);
        Rectangle(pixels, x + 171U, y + 3U, 106U, 22U, focused && capturing
            ? Color{79U, 59U, 35U, 255U} : Color{22U, 40U, 55U, 255U});
        const auto& pair = profile.actions[static_cast<std::size_t>(kPcControlsActions[i])];
        // Existing GP SOUTH / GP LT / GP RIGHT tokens fit the keycap at 2x.
        // Keep their device marker visible when browsing controller bindings.
        auto token = FormatBindingDisplayToken(secondary ? pair.secondary : pair.primary);
        if (token.starts_with("KEY "))
            token.remove_prefix(4U);
        if (focused && capturing)
            token = "...";
        const std::size_t scale = token.size() <= 8U ? 2U : 1U;
        Text(pixels, token, x + 224U - std::min(token.size(), std::size_t{16U}) * 3U * scale,
            y + (scale == 2U ? 7U : 11U), focused ? accent : kInk, scale, 16U, glyph);
    }
    Rectangle(pixels, 24U, 369U, 592U, 1U, {44U, 68U, 87U, 255U});
    const bool warning = capturing || status.starts_with("IN USE") ||
        status.starts_with("SAVE FAILED") || status.starts_with("UNSUPPORTED");
    Rectangle(pixels, 24U, 380U, 3U, 17U, warning ? kAmber : kIce);
    const std::string_view capture_hint = pad_enabled
        ? "PRESS KEY / MOUSE / PAD BUTTON / TRIGGER"
        : "PRESS A KEY OR MOUSE BUTTON";
    Text(pixels, capturing ? capture_hint : status,
        37U, 381U, warning ? kAmber : kIce, 2U, 40U, glyph);
    if (pad_enabled && capturing)
    {
        Text(pixels, "PAD BUTTONS BIND IN CAPTURE", 24U, 407U, kAmber, 2U, 48U, glyph);
        Text(pixels, "ESC / F2  CANCEL INPUT", 24U, 429U, kInk, 2U, 48U, glyph);
    }
    else if (pad_enabled)
    {
        Text(pixels, "D-PAD SELECT  NORTH SLOT  SOUTH REBIND",
            24U, 400U, kIce, 2U, 48U, glyph);
        Text(pixels, "WEST CLEAR  START SAVE  EAST CLOSE / DISCARD",
            24U, 420U, kInk, 2U, 48U, glyph);
        Text(pixels, "KEYS  ARROWS SELECT  TAB SLOT  ENTER REBIND  DEL CLEAR  F8 SAVE  F9 RESET DRAFT  ESC/F2 DISCARD",
            24U, 439U, kMuted, 1U, 98U, glyph);
    }
    else if (capturing)
    {
        Text(pixels, "ESC / F2  CANCEL INPUT", 24U, 414U, kInk, 2U, 48U, glyph);
    }
    else
    {
        Text(pixels, "ARROWS SELECT  TAB SLOT  ENTER REBIND  DEL CLEAR",
            24U, 404U, kMuted, 2U, 48U, glyph);
        Text(pixels, "F8  SAVE     F9  RESET DRAFT     ESC  DISCARD",
            24U, 426U, kInk, 2U, 48U, glyph);
    }
}
} // namespace omega::app
