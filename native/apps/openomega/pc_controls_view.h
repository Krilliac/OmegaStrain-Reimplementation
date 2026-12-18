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

inline constexpr std::array<runtime::LogicalInputAction, 6U> kPcControlsPage2Actions{{
    runtime::LogicalInputAction::Confirm, runtime::LogicalInputAction::CancelBack,
    runtime::LogicalInputAction::NextPage, runtime::LogicalInputAction::PrevPage,
    runtime::LogicalInputAction::ToggleWireframe, runtime::LogicalInputAction::PauseQuit,
}};

inline constexpr std::size_t kPcControlsPageCount = 2U;
static_assert(kPcControlsActions.size() + kPcControlsPage2Actions.size() ==
    runtime::kLogicalInputActionCount);

[[nodiscard]] constexpr std::span<const runtime::LogicalInputAction>
PcControlsActionsForPage(const std::size_t page) noexcept
{
    return page == 1U ? std::span<const runtime::LogicalInputAction>{kPcControlsPage2Actions}
                      : std::span<const runtime::LogicalInputAction>{kPcControlsActions};
}

enum class PcControlRegion { None, Row, Binding, Slot, Clear, Save, Close, Movies, Page };

struct PcControlHit final
{
    PcControlRegion region = PcControlRegion::None;
    std::size_t action = 0U;
    bool operator==(const PcControlHit&) const = default;
};

namespace pc_controls_detail
{
struct Rect final
{
    std::size_t x, y, width, height;

    [[nodiscard]] constexpr bool Contains(double px, double py) const noexcept
    {
        return px >= static_cast<double>(x) && py >= static_cast<double>(y) &&
            px < static_cast<double>(x + width) && py < static_cast<double>(y + height);
    }
};

inline constexpr Rect kSlot{216U, 36U, 195U, 25U};
inline constexpr Rect kMovies{216U, 12U, 195U, 20U};
inline constexpr Rect kClose{430U, 34U, 186U, 28U};
inline constexpr Rect kPage{516U, 78U, 100U, 20U};
inline constexpr Rect kClear{444U, 374U, 80U, 24U};
inline constexpr Rect kSave{532U, 374U, 84U, 24U};

[[nodiscard]] constexpr Rect ActionRow(const std::size_t index) noexcept
{
    return {24U + (index / 8U) * 308U, 104U + (index % 8U) * 32U, 284U, 28U};
}

[[nodiscard]] constexpr Rect Keycap(const Rect row) noexcept
{
    return {row.x + 171U, row.y + 3U, 106U, 22U};
}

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
inline constexpr std::array<std::string_view, 6U> kPage2Labels{{
    "CONFIRM", "CANCEL / BACK", "NEXT PAGE", "PREV PAGE",
    "WIREFRAME", "PAUSE / QUIT",
}};
static_assert(kPage2Labels.size() == kPcControlsPage2Actions.size());

[[nodiscard]] constexpr std::span<const std::string_view> LabelsForPage(
    const std::size_t page) noexcept
{
    return page == 1U ? std::span<const std::string_view>{kPage2Labels}
                      : std::span<const std::string_view>{kLabels};
}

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

// Coordinates are already mapped through the same aspect-preserving blit as
// the editor. Half-open tests reject padding, gaps and non-finite positions.
[[nodiscard]] constexpr PcControlHit PcControlsHitAt(double x, double y,
    const bool movies_available = false, const std::size_t page = 0U) noexcept
{
    using namespace pc_controls_detail;
    if (movies_available && kMovies.Contains(x, y)) return {PcControlRegion::Movies};
    if (kSlot.Contains(x, y)) return {PcControlRegion::Slot};
    if (kClose.Contains(x, y)) return {PcControlRegion::Close};
    if (kPage.Contains(x, y)) return {PcControlRegion::Page};
    if (kClear.Contains(x, y)) return {PcControlRegion::Clear};
    if (kSave.Contains(x, y)) return {PcControlRegion::Save};
    const auto actions = PcControlsActionsForPage(page);
    for (std::size_t i = 0; i < actions.size(); ++i)
    {
        const auto row = ActionRow(i);
        if (row.Contains(x, y))
            return {Keycap(row).Contains(x, y) ? PcControlRegion::Binding :
                                               PcControlRegion::Row, i};
    }
    return {};
}

// Main-thread, allocation-free RGBA8 panel. Only the first 640x448 pixels are
// written. Selected is an index into kPcControlsActions, with outliers clamped.
// Glyph supplies seven rows of five-bit uppercase glyphs. Status is caller-owned.
// Secondary selects the displayed and edited binding slot. Pad-enabled adds
// browsing and capture guidance; supported device tokens come from the profile.
template <class Glyph>
void RasterizePcControls(const std::span<std::byte> pixels,
    const runtime::InputBindingProfile& profile, const std::size_t selected,
    const bool capturing, const bool dirty, const std::string_view status, Glyph glyph,
    const bool secondary = false, const bool pad_enabled = false,
    const PcControlHit hover = {}, const bool movies_available = false,
    const std::size_t page = 0U, const bool high_contrast = false) noexcept
{
    using namespace pc_controls_detail;
    if (pixels.size() < kWidth * kHeight * 4U)
        return;
    const Color ink = high_contrast ? Color{255U, 255U, 255U, 255U} : kInk;
    const Color muted = high_contrast ? Color{255U, 255U, 255U, 255U} : kMuted;
    const Color ice = high_contrast ? Color{255U, 255U, 0U, 255U} : kIce;
    const Color amber = high_contrast ? Color{255U, 255U, 0U, 255U} : kAmber;
    const Color bg = high_contrast ? Color{0U, 0U, 0U, 255U} : Color{9U, 16U, 25U, 255U};
    const Color btn_hover = high_contrast ? Color{40U, 40U, 40U, 255U} : Color{44U, 84U, 104U, 255U};
    const Color btn_primary = high_contrast ? Color{20U, 20U, 20U, 255U} : Color{27U, 53U, 70U, 255U};
    const Color btn_secondary = high_contrast ? Color{16U, 16U, 16U, 255U} : Color{22U, 40U, 55U, 255U};
    const Color rule_col = high_contrast ? Color{220U, 220U, 220U, 255U} : Color{44U, 68U, 87U, 255U};
    const auto fill = [&](const Rect rect, const Color color) {
        Rectangle(pixels, rect.x, rect.y, rect.width, rect.height, color);
    };
    const auto button = [&](const Rect rect, const PcControlRegion region,
                            const Color background) {
        fill(rect, hover.region == region ? btn_hover : background);
        if (hover.region == region)
            Rectangle(pixels, rect.x, rect.y + rect.height - 2U, rect.width, 2U, ice);
    };
    Rectangle(pixels, 0U, 0U, kWidth, kHeight, bg);
    // Quiet blue depth and a single bright edge keep the controls readable over
    // every scene without requiring alpha compositing or another draw pass.
    for (std::size_t y = 0U; y < 72U; ++y)
    {
        const auto blue = static_cast<std::uint8_t>(39U - y / 8U);
        Rectangle(pixels, 0U, y, kWidth, 1U,
            high_contrast ? Color{0U, 0U, 0U, 255U} : Color{14U, 27U, blue, 255U});
    }
    Rectangle(pixels, 24U, 22U, 3U, 34U, ice);
    Text(pixels, "OPENOMEGA  /  PC INPUT", 38U, 21U, ice, 1U, 32U, glyph);
    if (movies_available && !capturing)
    {
        button(kMovies, PcControlRegion::Movies, btn_primary);
        Text(pixels, pad_enabled ? "F3 / LB  MOVIES" : "F3  MOVIES",
            226U, 15U, ice, 2U, 15U, glyph);
    }
    Text(pixels, "CONTROLS", 36U, 35U, ink, 3U, 20U, glyph);
    button(kSlot, PcControlRegion::Slot, btn_primary);
    Rectangle(pixels, 216U, 36U, 3U, 25U, capturing ? amber : ice);
    Text(pixels, secondary ? "SECONDARY" : "PRIMARY", 227U, 42U,
        capturing ? amber : ice, 2U, 9U, glyph);
    if (!pad_enabled)
        Text(pixels, "TAB", 377U, 45U, capturing ? muted : ink, 1U, 3U, glyph);
    else if (!capturing)
        Text(pixels, "NORTH/TAB", 347U, 45U, ink, 1U, 9U, glyph);
    Text(pixels, dirty ? "UNSAVED CHANGES" : "ACTIVE BINDINGS", 438U, 21U,
        dirty ? amber : muted, 1U, 25U, glyph);
    const std::string_view close_hint = pad_enabled
        ? (capturing ? "ESC/F2 CANCEL" : (dirty ? "EAST DISCARD" : "EAST CLOSE"))
        : (capturing ? "ESC  CANCEL" : "F2 / ESC  CLOSE");
    if (!capturing)
        button(kClose, PcControlRegion::Close, btn_secondary);
    Text(pixels, close_hint, kClose.x + (kClose.width - close_hint.size() * 12U) / 2U,
        kClose.y + 7U, ink, 2U, 15U, glyph);
    Rectangle(pixels, 24U, 71U, 592U, 1U, rule_col);
    const bool page2 = page == 1U;
    if (page2)
    {
        Text(pixels, "MENU AND SYSTEM", 30U, 86U, muted, 1U, 25U, glyph);
    }
    else
    {
        Text(pixels, "MOVEMENT AND AIM", 30U, 86U, muted, 1U, 25U, glyph);
        Text(pixels, "ACTIONS AND EQUIPMENT", 338U, 86U, muted, 1U, 32U, glyph);
    }
    if (!capturing)
        button(kPage, PcControlRegion::Page, btn_secondary);
    Text(pixels, page2 ? "PAGE 2/2 [ ]" : "PAGE 1/2 [ ]",
        530U, 85U, capturing ? muted : ice, 1U, 12U, glyph);
    const auto actions = PcControlsActionsForPage(page);
    const auto labels = LabelsForPage(page);
    const auto active = std::min(selected, actions.size() - 1U);
    for (std::size_t i = 0U; i < actions.size(); ++i)
    {
        const auto row = ActionRow(i);
        const auto x = row.x;
        const auto y = row.y;
        const bool focused = i == active;
        const bool hovered = hover.action == i &&
            (hover.region == PcControlRegion::Binding || hover.region == PcControlRegion::Row);
        const Color accent = capturing && focused ? amber : ice;
        const Color row_bg = high_contrast
            ? (focused ? Color{24U, 24U, 24U, 255U}
                       : (hovered ? Color{16U, 16U, 16U, 255U} : Color{0U, 0U, 0U, 255U}))
            : (focused ? Color{27U, 53U, 70U, 255U}
                       : (hovered ? Color{21U, 41U, 55U, 255U} : Color{15U, 27U, 39U, 255U}));
        fill(row, row_bg);
        Rectangle(pixels, x, y, 3U, 28U,
            focused ? accent : (high_contrast ? Color{128U, 128U, 128U, 255U}
                                              : Color{33U, 49U, 65U, 255U}));
        if (focused)
        {
            const Color focus_edge =
                high_contrast ? Color{255U, 255U, 0U, 255U} : Color{55U, 89U, 108U, 255U};
            Rectangle(pixels, x + 3U, y, 281U, 1U, focus_edge);
            Rectangle(pixels, x + 3U, y + 27U, 281U, 1U, focus_edge);
        }
        Text(pixels, labels[i], x + 13U, y + 7U, focused || hovered ? ink : muted,
            2U, 13U, glyph);
        const Color keycap_bg = high_contrast
            ? (focused && capturing ? Color{48U, 40U, 0U, 255U}
                                    : (hovered && hover.region == PcControlRegion::Binding
                                           ? Color{40U, 40U, 40U, 255U}
                                           : Color{0U, 0U, 0U, 255U}))
            : (focused && capturing ? Color{79U, 59U, 35U, 255U}
                                    : (hovered && hover.region == PcControlRegion::Binding
                                           ? Color{44U, 84U, 104U, 255U}
                                           : Color{22U, 40U, 55U, 255U}));
        fill(Keycap(row), keycap_bg);
        const auto& pair = profile.actions[static_cast<std::size_t>(actions[i])];
        // Existing GP SOUTH / GP LT / GP RIGHT tokens fit the keycap at 2x.
        // Keep their device marker visible when browsing controller bindings.
        auto token = FormatBindingDisplayToken(secondary ? pair.secondary : pair.primary);
        if (token.starts_with("KEY "))
            token.remove_prefix(4U);
        if (focused && capturing)
            token = "...";
        const std::size_t scale = token.size() <= 8U ? 2U : 1U;
        Text(pixels, token, x + 224U - std::min(token.size(), std::size_t{16U}) * 3U * scale,
            y + (scale == 2U ? 7U : 11U), focused ? accent : ink, scale, 16U, glyph);
    }
    Rectangle(pixels, 24U, 369U, 592U, 1U, rule_col);
    const bool warning = capturing || status.starts_with("IN USE") ||
        status.starts_with("SAVE FAILED") || status.starts_with("UNSUPPORTED");
    Rectangle(pixels, 24U, 380U, 3U, 17U, warning ? amber : ice);
    const std::string_view capture_hint = pad_enabled
        ? "PRESS KEY / MOUSE / PAD BUTTON / TRIGGER"
        : "PRESS A KEY OR MOUSE BUTTON";
    const auto message = capturing ? capture_hint : status;
    const bool compact = !capturing && message.size() > 33U;
    Text(pixels, message, 37U, compact ? 384U : 380U, warning ? amber : ice,
        compact ? 1U : 2U, compact ? 66U : 40U, glyph);
    if (!capturing)
    {
        button(kClear, PcControlRegion::Clear,
            high_contrast ? Color{20U, 20U, 20U, 255U} : Color{28U, 49U, 66U, 255U});
        button(kSave, PcControlRegion::Save,
            high_contrast ? (dirty ? Color{48U, 40U, 0U, 255U} : Color{20U, 20U, 20U, 255U})
                          : (dirty ? Color{72U, 52U, 27U, 255U} : Color{23U, 56U, 72U, 255U}));
        Text(pixels, "CLEAR", kClear.x + 10U, kClear.y + 5U, ink, 2U, 5U, glyph);
        Text(pixels, "SAVE", kSave.x + 18U, kSave.y + 5U, dirty ? amber : ice,
            2U, 4U, glyph);
    }
    if (pad_enabled && capturing)
    {
        Text(pixels, "PAD BUTTONS BIND IN CAPTURE", 24U, 407U, amber, 2U, 48U, glyph);
        Text(pixels, "ESC / F2  CANCEL INPUT", 24U, 429U, ink, 2U, 48U, glyph);
    }
    else if (pad_enabled)
    {
        Text(pixels, "D-PAD SELECT  NORTH SLOT  SOUTH REBIND",
            24U, 400U, ice, 2U, 48U, glyph);
        Text(pixels, "WEST CLEAR  START SAVE  EAST CLOSE / DISCARD",
            24U, 420U, ink, 2U, 48U, glyph);
        Text(pixels, "KEYS  ARROWS SELECT  TAB SLOT  ENTER REBIND  DEL CLEAR  F8 SAVE  F9 RESET DRAFT  ESC/F2 DISCARD",
            24U, 439U, muted, 1U, 98U, glyph);
    }
    else if (capturing)
    {
        Text(pixels, "ESC / F2  CANCEL INPUT", 24U, 414U, ink, 2U, 48U, glyph);
    }
    else
    {
        Text(pixels, "ARROWS SELECT  TAB SLOT  ENTER REBIND  DEL CLEAR",
            24U, 404U, muted, 2U, 48U, glyph);
        Text(pixels, "F8  SAVE     F9  RESET DRAFT     ESC  DISCARD",
            24U, 426U, ink, 2U, 48U, glyph);
    }
}
} // namespace omega::app
