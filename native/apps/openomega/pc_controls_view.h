#pragma once

#include "briefing_controls_panel.h"
#include "omega/runtime/runtime_settings.h"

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

inline constexpr std::size_t kPcControlsPageCount = 4U;
inline constexpr std::size_t kPcControlsPage3SettingCount = 12U;
inline constexpr std::size_t kPcControlsPage4SettingCount = 7U;
static_assert(kPcControlsActions.size() + kPcControlsPage2Actions.size() ==
    runtime::kLogicalInputActionCount);

[[nodiscard]] constexpr std::span<const runtime::LogicalInputAction>
PcControlsActionsForPage(const std::size_t page) noexcept
{
    if (page == 1U)
        return std::span<const runtime::LogicalInputAction>{kPcControlsPage2Actions};
    if (page >= 2U)
        return {};
    return std::span<const runtime::LogicalInputAction>{kPcControlsActions};
}

[[nodiscard]] constexpr std::size_t PcControlsRowCountForPage(
    const std::size_t page) noexcept
{
    if (page == 1U)
        return kPcControlsPage2Actions.size();
    if (page == 2U)
        return kPcControlsPage3SettingCount;
    if (page == 3U)
        return kPcControlsPage4SettingCount;
    return kPcControlsActions.size();
}

// Steps (wrapping at bounds) or toggles one Page 3 tuning/accessibility setting.
constexpr bool AdjustPcControlsPage3Setting(const std::size_t index,
    runtime::InputTuningProfile& tuning,
    runtime::AccessibilitySettings& accessibility,
    const bool increase = true) noexcept
{
    const auto step_wrap = [increase](const std::uint32_t current,
                                      const std::uint32_t min_val,
                                      const std::uint32_t max_val,
                                      const std::uint32_t step) noexcept -> std::uint32_t {
        const auto cur = static_cast<std::int64_t>(current);
        const auto lo = static_cast<std::int64_t>(min_val);
        const auto hi = static_cast<std::int64_t>(max_val);
        const auto delta = static_cast<std::int64_t>(step);
        if (cur < lo || cur > hi)
            return min_val;
        if (increase)
            return static_cast<std::uint32_t>((cur + delta > hi) ? lo : (cur + delta));
        return static_cast<std::uint32_t>((cur - delta < lo) ? hi : (cur - delta));
    };
    switch (index)
    {
    case 0U:
        tuning.gamepad_deadzone_percent = static_cast<std::uint16_t>(step_wrap(
            tuning.gamepad_deadzone_percent,
            runtime::kMinGamepadDeadzonePercent, runtime::kMaxGamepadDeadzonePercent, 5U));
        return true;
    case 1U:
        tuning.gamepad_look_sensitivity_percent = static_cast<std::uint16_t>(step_wrap(
            tuning.gamepad_look_sensitivity_percent,
            runtime::kMinSensitivityPercent, runtime::kMaxSensitivityPercent, 25U));
        return true;
    case 2U:
        tuning.gamepad_invert_y = !tuning.gamepad_invert_y;
        return true;
    case 3U:
        tuning.gamepad_swap_sticks = !tuning.gamepad_swap_sticks;
        return true;
    case 4U:
        tuning.mouse_sensitivity_percent = static_cast<std::uint16_t>(step_wrap(
            tuning.mouse_sensitivity_percent,
            runtime::kMinSensitivityPercent, runtime::kMaxSensitivityPercent, 25U));
        return true;
    case 5U:
        tuning.mouse_invert_y = !tuning.mouse_invert_y;
        return true;
    case 6U:
        accessibility.ui_scale_percent = step_wrap(accessibility.ui_scale_percent,
            runtime::kMinAccessibilityUiScalePercent,
            runtime::kMaxAccessibilityUiScalePercent, 25U);
        return true;
    case 7U:
        accessibility.high_contrast_hud = !accessibility.high_contrast_hud;
        return true;
    case 8U:
        accessibility.toggle_aim = !accessibility.toggle_aim;
        return true;
    case 9U:
        accessibility.toggle_crouch = !accessibility.toggle_crouch;
        return true;
    case 10U:
        accessibility.toggle_sprint = !accessibility.toggle_sprint;
        return true;
    case 11U:
        accessibility.audio_cue_captions = !accessibility.audio_cue_captions;
        return true;
    default:
        return false;
    }
}

// Resets one Page 3 tuning/accessibility setting back to its project default.
constexpr bool ResetPcControlsPage3Setting(const std::size_t index,
    runtime::InputTuningProfile& tuning,
    runtime::AccessibilitySettings& accessibility) noexcept
{
    constexpr runtime::InputTuningProfile kDefaultTuning{};
    constexpr runtime::AccessibilitySettings kDefaultA11y{};
    switch (index)
    {
    case 0U: tuning.gamepad_deadzone_percent = kDefaultTuning.gamepad_deadzone_percent; return true;
    case 1U: tuning.gamepad_look_sensitivity_percent = kDefaultTuning.gamepad_look_sensitivity_percent; return true;
    case 2U: tuning.gamepad_invert_y = kDefaultTuning.gamepad_invert_y; return true;
    case 3U: tuning.gamepad_swap_sticks = kDefaultTuning.gamepad_swap_sticks; return true;
    case 4U: tuning.mouse_sensitivity_percent = kDefaultTuning.mouse_sensitivity_percent; return true;
    case 5U: tuning.mouse_invert_y = kDefaultTuning.mouse_invert_y; return true;
    case 6U: accessibility.ui_scale_percent = kDefaultA11y.ui_scale_percent; return true;
    case 7U: accessibility.high_contrast_hud = kDefaultA11y.high_contrast_hud; return true;
    case 8U: accessibility.toggle_aim = kDefaultA11y.toggle_aim; return true;
    case 9U: accessibility.toggle_crouch = kDefaultA11y.toggle_crouch; return true;
    case 10U: accessibility.toggle_sprint = kDefaultA11y.toggle_sprint; return true;
    case 11U: accessibility.audio_cue_captions = kDefaultA11y.audio_cue_captions; return true;
    default: return false;
    }
}

// Steps or toggles one Page 4 graphics/rendering setting.
constexpr bool AdjustPcControlsPage4Setting(const std::size_t index,
    runtime::GraphicsSettings& graphics,
    const bool increase = true) noexcept
{
    (void)increase;
    switch (index)
    {
    case 0U:
    {
        const bool keep_pc_text = graphics.pc_adapted_text;
        graphics = (graphics.preset == runtime::RenderingPreset::EnhancedPc)
            ? runtime::GraphicsSettings::MakeRetailPs2()
            : runtime::GraphicsSettings::MakeEnhancedPc();
        graphics.pc_adapted_text = keep_pc_text;
        return true;
    }
    case 1U:
        graphics.internal_scale_percent =
            (graphics.internal_scale_percent >= runtime::kMaxRenderScalePercent)
                ? runtime::kMinRenderScalePercent
                : runtime::kMaxRenderScalePercent;
        return true;
    case 2U:
        graphics.enhanced_lighting = !graphics.enhanced_lighting;
        return true;
    case 3U:
        graphics.actor_contact_shadows = !graphics.actor_contact_shadows;
        return true;
    case 4U:
        graphics.anisotropic_filtering = !graphics.anisotropic_filtering;
        return true;
    case 5U:
        graphics.filmic_tonemap = !graphics.filmic_tonemap;
        return true;
    case 6U:
        graphics.pc_adapted_text = !graphics.pc_adapted_text;
        return true;
    default:
        return false;
    }
}

// Resets one Page 4 graphics/rendering setting back to its PS2 Classic default.
constexpr bool ResetPcControlsPage4Setting(const std::size_t index,
    runtime::GraphicsSettings& graphics) noexcept
{
    constexpr runtime::GraphicsSettings kDefaultGfx =
        runtime::GraphicsSettings::MakeRetailPs2();
    switch (index)
    {
    case 0U:
    {
        const bool keep_pc_text = graphics.pc_adapted_text;
        graphics = kDefaultGfx;
        graphics.pc_adapted_text = keep_pc_text;
        return true;
    }
    case 1U: graphics.internal_scale_percent = kDefaultGfx.internal_scale_percent; return true;
    case 2U: graphics.enhanced_lighting = kDefaultGfx.enhanced_lighting; return true;
    case 3U: graphics.actor_contact_shadows = kDefaultGfx.actor_contact_shadows; return true;
    case 4U: graphics.anisotropic_filtering = kDefaultGfx.anisotropic_filtering; return true;
    case 5U: graphics.filmic_tonemap = kDefaultGfx.filmic_tonemap; return true;
    case 6U: graphics.pc_adapted_text = kDefaultGfx.pc_adapted_text; return true;
    default: return false;
    }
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

[[nodiscard]] constexpr Rect ActionRowForPage(
    const std::size_t page, const std::size_t index) noexcept
{
    if (page == 2U)
    {
        const std::size_t col = index / 6U;
        const std::size_t row = index % 6U;
        return {24U + col * 308U, 104U + row * 32U, 284U, 28U};
    }
    if (page == 3U)
    {
        return {24U, 104U + index * 34U, 592U, 28U};
    }
    return ActionRow(index);
}

[[nodiscard]] constexpr Rect Keycap(const Rect row) noexcept
{
    return {row.x + 171U, row.y + 3U, 106U, 22U};
}

[[nodiscard]] constexpr Rect KeycapForPage(
    const std::size_t page, const Rect row) noexcept
{
    if (page == 3U)
        return {row.x + 360U, row.y + 3U, 222U, 22U};
    return Keycap(row);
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
inline constexpr std::array<std::string_view, 12U> kPage3Labels{{
    "PAD DEADZONE", "PAD LOOK SENS", "PAD INVERT Y", "SWAP STICKS",
    "MOUSE SENS", "MOUSE INVERT Y",
    "HUD SCALE", "HIGH CONTRAST", "TOGGLE AIM", "TOGGLE CROUCH",
    "TOGGLE SPRINT", "AUDIO CAPTIONS",
}};
inline constexpr std::array<std::string_view, 7U> kPage4Labels{{
    "GRAPHICS PRESET", "RENDER SCALE", "ENHANCED LIGHTING",
    "ACTOR SHADOWS", "ANISOTROPIC 8X", "FILMIC TONEMAP",
    "PC TEXT REWORDING",
}};
static_assert(kPage2Labels.size() == kPcControlsPage2Actions.size());
static_assert(kPage3Labels.size() == kPcControlsPage3SettingCount);
static_assert(kPage4Labels.size() == kPcControlsPage4SettingCount);

[[nodiscard]] constexpr std::span<const std::string_view> LabelsForPage(
    const std::size_t page) noexcept
{
    if (page == 1U)
        return std::span<const std::string_view>{kPage2Labels};
    if (page == 2U)
        return std::span<const std::string_view>{kPage3Labels};
    if (page == 3U)
        return std::span<const std::string_view>{kPage4Labels};
    return std::span<const std::string_view>{kLabels};
}

[[nodiscard]] inline std::string_view FormatPage4Value(const std::size_t index,
    const runtime::GraphicsSettings& graphics,
    std::array<char, 8U>& buffer) noexcept
{
    switch (index)
    {
    case 0U:
        return graphics.preset == runtime::RenderingPreset::EnhancedPc
            ? "ENHANCED PC"
            : "PS2 CLASSIC";
    case 1U:
    {
        if (graphics.internal_scale_percent <= runtime::kMinRenderScalePercent)
            return "100% (640X448)";
        if (graphics.internal_scale_percent >= runtime::kMaxRenderScalePercent)
            return "200% (2X)";
        std::uint32_t value = graphics.internal_scale_percent;
        std::size_t pos = buffer.size();
        buffer[--pos] = '%';
        do
        {
            buffer[--pos] = static_cast<char>('0' + (value % 10U));
            value /= 10U;
        } while (value != 0U && pos > 0U);
        return std::string_view{buffer.data() + pos, buffer.size() - pos};
    }
    case 2U: return graphics.enhanced_lighting ? "ON" : "OFF";
    case 3U: return graphics.actor_contact_shadows ? "ON" : "OFF";
    case 4U: return graphics.anisotropic_filtering ? "ON" : "OFF";
    case 5U: return graphics.filmic_tonemap ? "ON" : "OFF";
    case 6U: return graphics.pc_adapted_text ? "ON" : "OFF";
    default: return "";
    }
}

[[nodiscard]] inline std::string_view FormatPage3Value(const std::size_t index,
    const runtime::InputTuningProfile& tuning,
    const runtime::AccessibilitySettings& accessibility,
    std::array<char, 8U>& buffer) noexcept
{
    const auto fmt_pct = [&](std::uint32_t value) noexcept -> std::string_view {
        std::size_t pos = buffer.size();
        buffer[--pos] = '%';
        do
        {
            buffer[--pos] = static_cast<char>('0' + (value % 10U));
            value /= 10U;
        } while (value != 0U && pos > 0U);
        return std::string_view{buffer.data() + pos, buffer.size() - pos};
    };
    switch (index)
    {
    case 0U: return fmt_pct(tuning.gamepad_deadzone_percent);
    case 1U: return fmt_pct(tuning.gamepad_look_sensitivity_percent);
    case 2U: return tuning.gamepad_invert_y ? "ON" : "OFF";
    case 3U: return tuning.gamepad_swap_sticks ? "ON" : "OFF";
    case 4U: return fmt_pct(tuning.mouse_sensitivity_percent);
    case 5U: return tuning.mouse_invert_y ? "ON" : "OFF";
    case 6U: return fmt_pct(accessibility.ui_scale_percent);
    case 7U: return accessibility.high_contrast_hud ? "ON" : "OFF";
    case 8U: return accessibility.toggle_aim ? "ON" : "OFF";
    case 9U: return accessibility.toggle_crouch ? "ON" : "OFF";
    case 10U: return accessibility.toggle_sprint ? "ON" : "OFF";
    case 11U: return accessibility.audio_cue_captions ? "ON" : "OFF";
    default: return "";
    }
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
    const std::size_t row_count = PcControlsRowCountForPage(page);
    for (std::size_t i = 0U; i < row_count; ++i)
    {
        const auto row = ActionRowForPage(page, i);
        if (row.Contains(x, y))
            return {KeycapForPage(page, row).Contains(x, y) ? PcControlRegion::Binding :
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
    const std::size_t page = 0U, const bool high_contrast = false,
    const runtime::AccessibilitySettings* const accessibility = nullptr,
    const runtime::GraphicsSettings* const graphics = nullptr) noexcept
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
    const bool page3 = page == 2U;
    const bool page4 = page == 3U;
    if (page4)
    {
        Text(pixels, "GRAPHICS & RENDERING", 30U, 86U, muted, 1U, 30U, glyph);
    }
    else if (page3)
    {
        Text(pixels, "INPUT TUNING", 30U, 86U, muted, 1U, 25U, glyph);
        Text(pixels, "ACCESSIBILITY", 338U, 86U, muted, 1U, 25U, glyph);
    }
    else if (page2)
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
    const std::string_view page_label = page4
        ? "PAGE 4/4 [ ]"
        : (page3 ? "PAGE 3/4 [ ]" : (page2 ? "PAGE 2/4 [ ]" : "PAGE 1/4 [ ]"));
    Text(pixels, page_label,
        530U, 85U, capturing ? muted : ice, 1U, 12U, glyph);
    const auto actions = PcControlsActionsForPage(page);
    const auto labels = LabelsForPage(page);
    const std::size_t row_count = PcControlsRowCountForPage(page);
    const auto active = std::min(selected, row_count - 1U);
    const runtime::AccessibilitySettings a11y_view =
        accessibility != nullptr ? *accessibility : runtime::AccessibilitySettings{};
    const runtime::GraphicsSettings gfx_view =
        graphics != nullptr ? *graphics : runtime::GraphicsSettings::MakeRetailPs2();
    for (std::size_t i = 0U; i < row_count; ++i)
    {
        const auto row = ActionRowForPage(page, i);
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
            Rectangle(pixels, x + 3U, y, row.width - 3U, 1U, focus_edge);
            Rectangle(pixels, x + 3U, y + 27U, row.width - 3U, 1U, focus_edge);
        }
        Text(pixels, labels[i], x + 13U, y + 7U, focused || hovered ? ink : muted,
            2U, page4 ? 26U : 13U, glyph);
        const Color keycap_bg = high_contrast
            ? (focused && capturing ? Color{48U, 40U, 0U, 255U}
                                    : (hovered && hover.region == PcControlRegion::Binding
                                           ? Color{40U, 40U, 40U, 255U}
                                           : Color{0U, 0U, 0U, 255U}))
            : (focused && capturing ? Color{79U, 59U, 35U, 255U}
                                    : (hovered && hover.region == PcControlRegion::Binding
                                           ? Color{44U, 84U, 104U, 255U}
                                           : Color{22U, 40U, 55U, 255U}));
        const Rect keycap = KeycapForPage(page, row);
        fill(keycap, keycap_bg);
        std::array<char, 8U> value_buf{};
        std::string_view token{};
        if (page4)
        {
            token = FormatPage4Value(i, gfx_view, value_buf);
        }
        else if (page3)
        {
            token = FormatPage3Value(i, profile.tuning, a11y_view, value_buf);
        }
        else
        {
            const auto& pair = profile.actions[static_cast<std::size_t>(actions[i])];
            // Existing GP SOUTH / GP LT / GP RIGHT tokens fit the keycap at 2x.
            // Keep their device marker visible when browsing controller bindings.
            token = FormatBindingDisplayToken(secondary ? pair.secondary : pair.primary);
            if (token.starts_with("KEY "))
                token.remove_prefix(4U);
            if (focused && capturing)
                token = "...";
        }
        const std::size_t max_chars = page4 ? 18U : 16U;
        const std::size_t scale = token.size() <= (page4 ? 18U : 8U) ? 2U : 1U;
        const std::size_t keycap_center = keycap.x + keycap.width / 2U;
        Text(pixels, token, keycap_center - std::min(token.size(), max_chars) * 3U * scale,
            y + (scale == 2U ? 7U : 11U), focused ? accent : ink, scale, max_chars, glyph);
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
    else if (page4)
    {
        Text(pixels, "PAGE 4/4  INS QUICK TOGGLE  ENTER ADJUST",
            24U, 404U, muted, 2U, 48U, glyph);
        Text(pixels, "F8  SAVE     F9  RESET DRAFT     ESC  DISCARD",
            24U, 426U, ink, 2U, 48U, glyph);
    }
    else if (page3)
    {
        Text(pixels, "ARROWS SELECT  ENTER / CLICK ADJUST  DEL RESET",
            24U, 404U, muted, 2U, 48U, glyph);
        Text(pixels, "F8  SAVE     F9  RESET DRAFT     ESC  DISCARD",
            24U, 426U, ink, 2U, 48U, glyph);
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
