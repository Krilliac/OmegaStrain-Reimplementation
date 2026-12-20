#pragma once

#include "briefing_controls_panel.h"
#include "ipca_ui_theme.h"
#include "vanilla_fnt_text_renderer.h"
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
inline constexpr std::size_t kPcControlsPage4SettingCount = 8U;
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
        const runtime::UiThemeStyle keep_ui_style = graphics.ui_style;
        graphics = (graphics.preset == runtime::RenderingPreset::EnhancedPc)
            ? runtime::GraphicsSettings::MakeRetailPs2()
            : runtime::GraphicsSettings::MakeEnhancedPc();
        graphics.pc_adapted_text = keep_pc_text;
        graphics.ui_style = keep_ui_style;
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
    case 7U:
        graphics.ui_style = (graphics.ui_style == runtime::UiThemeStyle::VanillaDisc)
            ? runtime::UiThemeStyle::CustomIpca
            : runtime::UiThemeStyle::VanillaDisc;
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
        const runtime::UiThemeStyle keep_ui_style = graphics.ui_style;
        graphics = kDefaultGfx;
        graphics.pc_adapted_text = keep_pc_text;
        graphics.ui_style = keep_ui_style;
        return true;
    }
    case 1U: graphics.internal_scale_percent = kDefaultGfx.internal_scale_percent; return true;
    case 2U: graphics.enhanced_lighting = kDefaultGfx.enhanced_lighting; return true;
    case 3U: graphics.actor_contact_shadows = kDefaultGfx.actor_contact_shadows; return true;
    case 4U: graphics.anisotropic_filtering = kDefaultGfx.anisotropic_filtering; return true;
    case 5U: graphics.filmic_tonemap = kDefaultGfx.filmic_tonemap; return true;
    case 6U: graphics.pc_adapted_text = kDefaultGfx.pc_adapted_text; return true;
    case 7U: graphics.ui_style = kDefaultGfx.ui_style; return true;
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
        return {24U, 102U + index * 33U, 592U, 26U};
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
        return {row.x + 360U, row.y + 3U, 222U, 20U};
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
inline constexpr std::array<std::string_view, 8U> kPage4Labels{{
    "GRAPHICS PRESET", "RENDER SCALE", "ENHANCED LIGHTING",
    "ACTOR SHADOWS", "ANISOTROPIC 8X", "FILMIC TONEMAP",
    "PC TEXT REWORDING", "UI STYLE",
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
    case 7U:
        return graphics.ui_style == runtime::UiThemeStyle::VanillaDisc
            ? "VANILLA DISC"
            : "CUSTOM IPCA";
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

// Main-thread, allocation-free opaque 640x448 RGBA8 IPCA Agency controls & graphics panel.
// Preserves exact hitboxes, full opacity (alpha=255), trailing bytes, and strict vertical
// band separation (header y < 72, action grid + status 72 <= y < 400, footer y >= 400).
template <class Glyph>
void RasterizePcControls(const std::span<std::byte> pixels,
    const runtime::InputBindingProfile& profile, const std::size_t selected,
    const bool capturing, const bool dirty, const std::string_view status, Glyph glyph,
    const bool secondary = false, const bool pad_enabled = false,
    const PcControlHit hover = {}, const bool movies_available = false,
    const std::size_t page = 0U, const bool high_contrast = false,
    const runtime::AccessibilitySettings* const accessibility = nullptr,
    const runtime::GraphicsSettings* const graphics = nullptr,
    const VanillaDiscPanelStyle& vanilla_style = {}) noexcept
{
    (void)glyph;
    using namespace pc_controls_detail;
    using namespace ipca_ui;
    const Rgba8Surface s = MakeSurface(pixels,
        static_cast<std::uint32_t>(kWidth), static_cast<std::uint32_t>(kHeight));
    if (!s.valid())
        return;

    if (vanilla_style.vanilla_disc_style && !high_contrast)
    {
        vanilla_fnt_detail::DrawPs2DiscModalBackdropRgba8(s, vanilla_style.disc_backdrop_rgba8,
            vanilla_style.disc_backdrop_width, vanilla_style.disc_backdrop_height, 255U, false);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, 626.0F, 5.0F);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 69.5F);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 363.5F);

        const Rgba8 ps2_white{238U, 246U, 255U, 255U};
        const Rgba8 ps2_ice{148U, 214U, 252U, 255U};
        const Rgba8 ps2_silver{186U, 212U, 232U, 244U};
        const Rgba8 ps2_muted{128U, 162U, 192U, 232U};
        const Rgba8 ps2_gold{248U, 214U, 96U, 255U};
        const Rgba8 ps2_amber{255U, 204U, 123U, 255U};
        const Rgba8 ps2_glow{54U, 152U, 238U, 108U};
        const Rgba8 ps2_hairline{122U, 160U, 194U, 96U};

        const auto draw_vbtn = [&](const Rect rect, const PcControlRegion region,
                                   const std::string_view label, const Rgba8 fg) {
            const bool is_hovered = hover.region == region;
            FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
                static_cast<float>(rect.width), static_cast<float>(rect.height), 2.0F,
                is_hovered ? Rgba8{18U, 52U, 86U, 235U} : Rgba8{7U, 20U, 34U, 224U},
                is_hovered ? ps2_ice : Rgba8{120U, 162U, 198U, 220U}, is_hovered ? 1.4F : 1.0F);
            const float tw = std::min(static_cast<float>(rect.width) - 10.0F,
                MeasureVanillaBitmapTextWidth(vanilla_style.vanilla_font, label, 8.8F, 1.0F));
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, label,
                static_cast<float>(rect.x) + (static_cast<float>(rect.width) - tw) * 0.5F,
                static_cast<float>(rect.y) + (static_cast<float>(rect.height) - 8.8F) * 0.5F,
                8.8F, fg, true, {0U, 0U, 0U, 0U}, static_cast<float>(rect.width) - 10.0F);
        };

        // Header band (y < 70)
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "IPCA OPTIONS",
            28.0F, 17.0F, 8.6F, ps2_ice, true, {0U, 0U, 0U, 0U}, 176.0F);
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "CONTROLS",
            28.0F, 34.0F, 14.5F, ps2_white, true, ps2_glow, 176.0F);
        if (movies_available && !capturing)
        {
            draw_vbtn(kMovies, PcControlRegion::Movies,
                pad_enabled ? "F3 / LB MOVIES" : "F3 MOVIES", ps2_ice);
        }
        draw_vbtn(kSlot, PcControlRegion::Slot,
            secondary ? "SECONDARY [TAB]" : "PRIMARY [TAB]",
            capturing ? ps2_amber : ps2_gold);
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font,
            dirty ? "UNSAVED CHANGES" : "ACTIVE BINDINGS",
            432.0F, 17.0F, 8.4F, dirty ? ps2_gold : ps2_muted, true, {0U, 0U, 0U, 0U}, 184.0F);
        const std::string_view close_hint = pad_enabled
            ? (capturing ? "ESC/F2 CANCEL" : (dirty ? "EAST DISCARD" : "EAST CLOSE"))
            : (capturing ? "ESC CANCEL" : "F2 / ESC CLOSE");
        if (!capturing)
            draw_vbtn(kClose, PcControlRegion::Close, close_hint, ps2_white);
        else
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, close_hint,
                438.0F, 43.0F, 9.0F, ps2_amber, true, {0U, 0U, 0U, 0U}, 172.0F);

        // Middle band (72 <= y < 400)
        const bool page2 = page == 1U;
        const bool page3 = page == 2U;
        const bool page4 = page == 3U;
        if (page4)
        {
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "GRAPHICS & RENDERING",
                28.0F, 82.0F, 9.0F, ps2_ice, true, {0U, 0U, 0U, 0U}, 460.0F);
        }
        else if (page3)
        {
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "INPUT TUNING",
                28.0F, 82.0F, 9.0F, ps2_ice, true, {0U, 0U, 0U, 0U}, 260.0F);
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "ACCESSIBILITY",
                336.0F, 82.0F, 9.0F, ps2_ice, true, {0U, 0U, 0U, 0U}, 170.0F);
        }
        else if (page2)
        {
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "MENU AND SYSTEM",
                28.0F, 82.0F, 9.0F, ps2_ice, true, {0U, 0U, 0U, 0U}, 460.0F);
        }
        else
        {
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "MOVEMENT AND AIM",
                28.0F, 82.0F, 9.0F, ps2_ice, true, {0U, 0U, 0U, 0U}, 260.0F);
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, "ACTIONS AND EQUIPMENT",
                336.0F, 82.0F, 9.0F, ps2_ice, true, {0U, 0U, 0U, 0U}, 172.0F);
        }
        const std::string_view page_label = page4
            ? "PAGE 4/4"
            : (page3 ? "PAGE 3/4" : (page2 ? "PAGE 2/4" : "PAGE 1/4"));
        if (!capturing)
            draw_vbtn(kPage, PcControlRegion::Page, page_label, ps2_gold);
        else
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, page_label,
                524.0F, 83.0F, 8.6F, ps2_muted, true, {0U, 0U, 0U, 0U}, 88.0F);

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
            const bool focused = i == active;
            const bool hovered = hover.action == i &&
                (hover.region == PcControlRegion::Binding || hover.region == PcControlRegion::Row);
            if (focused)
            {
                vanilla_fnt_detail::DrawPs2SelectionBrackets(s,
                    static_cast<float>(row.x) + 8.0F,
                    static_cast<float>(row.y) + 6.0F,
                    static_cast<float>(row.width) - 16.0F,
                    static_cast<float>(row.height) - 12.0F);
            }
            else if (hovered)
            {
                FillRoundedRectAa(s, static_cast<float>(row.x), static_cast<float>(row.y),
                    static_cast<float>(row.width), static_cast<float>(row.height), 2.0F,
                    Rgba8{14U, 40U, 68U, 150U}, Rgba8{108U, 178U, 232U, 165U}, 0.9F);
            }
            else
            {
                DrawLineAa(s, static_cast<float>(row.x),
                    static_cast<float>(row.y + row.height),
                    static_cast<float>(row.x + row.width),
                    static_cast<float>(row.y + row.height), 0.7F, ps2_hairline);
            }

            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, labels[i],
                static_cast<float>(row.x) + 12.0F,
                static_cast<float>(row.y) + (static_cast<float>(row.height) - 9.2F) * 0.5F,
                9.2F, focused ? ps2_gold : (hovered ? ps2_white : ps2_silver), true,
                focused ? ps2_glow : Rgba8{0U, 0U, 0U, 0U}, page4 ? 336.0F : 152.0F);

            const Rect keycap = KeycapForPage(page, row);
            const bool keycap_hovered = hovered && hover.region == PcControlRegion::Binding;
            FillRoundedRectAa(s, static_cast<float>(keycap.x), static_cast<float>(keycap.y),
                static_cast<float>(keycap.width), static_cast<float>(keycap.height), 1.5F,
                focused && capturing
                    ? Rgba8{66U, 46U, 18U, 235U}
                    : (keycap_hovered ? Rgba8{22U, 62U, 102U, 240U} : Rgba8{6U, 18U, 32U, 224U}),
                focused ? (capturing ? ps2_amber : ps2_ice)
                        : (keycap_hovered ? ps2_ice : Rgba8{108U, 146U, 180U, 185U}),
                keycap_hovered ? 1.3F : 1.0F);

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
                token = FormatBindingDisplayToken(secondary ? pair.secondary : pair.primary);
                if (token.starts_with("KEY "))
                    token.remove_prefix(4U);
                if (focused && capturing)
                    token = "...";
            }
            const float tok_h = token.size() > (page4 ? 16U : 10U) ? 8.0F : 9.0F;
            const float max_tw = static_cast<float>(keycap.width) - 8.0F;
            const float tok_w = std::min(max_tw,
                MeasureVanillaBitmapTextWidth(vanilla_style.vanilla_font, token, tok_h, 1.0F));
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, token,
                static_cast<float>(keycap.x) + (static_cast<float>(keycap.width) - tok_w) * 0.5F,
                static_cast<float>(keycap.y) + (static_cast<float>(keycap.height) - tok_h) * 0.5F,
                tok_h, focused ? (capturing ? ps2_amber : ps2_gold) : (keycap_hovered ? ps2_gold : ps2_white),
                true, {0U, 0U, 0U, 0U}, max_tw);
        }

        const bool warning = capturing || status.starts_with("IN USE") ||
            status.starts_with("SAVE FAILED") || status.starts_with("UNSUPPORTED");
        const std::string_view message = capturing ? "PRESS INPUT TO BIND" : status;
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, message,
            28.0F, 366.5F, 7.6F, warning ? ps2_gold : ps2_ice, true, {0U, 0U, 0U, 0U}, 404.0F);
        if (!capturing)
        {
            draw_vbtn(kClear, PcControlRegion::Clear, "CLEAR", ps2_white);
            draw_vbtn(kSave, PcControlRegion::Save, "SAVE", dirty ? ps2_gold : ps2_ice);
        }

        // Lift VanillaDisc footer strictly clear of y >= 396 retail PS2 controller glyphs
        // (matching Wave 59 SaveSlots / MovieBrowser / MpLobby clearance).
        const float footer_max_w = capturing ? 584.0F : 408.0F;
        const std::string_view footer_line1 = pad_enabled
            ? (capturing ? "PAD BUTTONS BIND IN CAPTURE   [ESC/F2] CANCEL"
                         : "[D-PAD] SELECT  [NORTH] SLOT  [SOUTH] REBIND  [START] SAVE")
            : (capturing ? "[ESC/F2] CANCEL INPUT"
                         : (page4 ? "[INS] QUICK TOGGLE  [ENTER] ADJUST  [F8] SAVE"
                                  : "[ARROWS] SELECT  [TAB] SLOT  [ENTER] ADJUST  [F8] SAVE"));
        DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, footer_line1,
            28.0F, 376.5F, 6.8F, ps2_silver, true, {0U, 0U, 0U, 0U}, footer_max_w);
        if (!capturing)
        {
            const std::string_view footer_line2 = pad_enabled
                ? "[WEST] CLEAR    [EAST] CLOSE/DISCARD    [F9] RESET"
                : "[DEL] CLEAR/RESET    [F9] RESET DRAFT    [ESC] DISCARD";
            DrawVanillaBitmapTextRgba8(s, vanilla_style.vanilla_font, footer_line2,
                28.0F, 385.5F, 6.4F, ps2_muted, false, {0U, 0U, 0U, 0U}, footer_max_w);
        }
        return;
    }

    const IpcaPalette p = IpcaPalette::Make(high_contrast);
    const Rgba8 btn_primary = high_contrast ? Rgba8{20U, 20U, 20U, 255U} : Rgba8{20U, 48U, 78U, 255U};
    const Rgba8 btn_secondary = high_contrast ? Rgba8{14U, 14U, 14U, 255U} : Rgba8{16U, 34U, 54U, 255U};

    const auto button = [&](const Rect rect, const PcControlRegion region, const Rgba8 background) {
        const bool is_hovered = hover.region == region;
        FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
            static_cast<float>(rect.width), static_cast<float>(rect.height), 3.0F,
            is_hovered ? p.row_hover : background,
            is_hovered ? p.cyan_bright : p.electric_blue, is_hovered ? 1.5F : 1.0F);
    };

    // Opaque deep-navy IPCA backdrop (alpha=255 across the entire 640x448 frame).
    ClearSurface(s, p.backdrop_opaque);

    // Header band strictly within y = [0..70] so pad_enabled header changes never touch y >= 72
    // and disabled kMovies [216..411) x [12..32) preserves exact {14, 27, 39 - y / 8, 255}.
    for (int y = 0; y < 70; ++y)
    {
        const Rgba8 band = high_contrast
            ? Rgba8{0U, 0U, 0U, 255U}
            : Rgba8{14U, 27U, static_cast<std::uint8_t>(39U - static_cast<unsigned>(y) / 8U), 255U};
        FillRectBlend(s, 0, y, static_cast<int>(kWidth), 1, band);
    }
    FillRectBlend(s, 24, 4, 592, 2, p.electric_blue);
    FillRectBlend(s, 24, 69, 592, 2, p.electric_blue);
    FillRectBlend(s, 24, 20, 3, 36, p.cyan_bright);

    DrawIpcaTextRgba8(s, "OPENOMEGA / IPCA", 36.0F, 18.0F, 8.5F, p.cyan_bright, 0.12F, false,
        {0U, 0U, 0U, 0U}, 170.0F);
    if (movies_available && !capturing)
    {
        const bool movies_hovered = hover.region == PcControlRegion::Movies;
        FillRoundedRectAa(s, static_cast<float>(kMovies.x) + 0.5F,
            static_cast<float>(kMovies.y) + 0.5F,
            static_cast<float>(kMovies.width) - 1.0F,
            static_cast<float>(kMovies.height) - 1.0F, 2.5F,
            movies_hovered ? p.row_hover : btn_primary,
            movies_hovered ? p.cyan_bright : p.electric_blue, movies_hovered ? 1.4F : 1.0F);
        DrawIpcaTextRgba8(s, pad_enabled ? "F3 / LB MOVIES" : "F3 MOVIES",
            228.0F, 17.5F, 9.0F, p.cyan_bright, 0.13F, false, {0U, 0U, 0U, 0U}, 174.0F);
    }
    DrawIpcaTextRgba8(s, "CONTROLS", 36.0F, 34.0F, 18.0F, p.ink, 0.16F, true,
        WithAlpha(p.electric_blue, 90U));

    button(kSlot, PcControlRegion::Slot, btn_primary);
    FillRectBlend(s, static_cast<int>(kSlot.x), static_cast<int>(kSlot.y), 3,
        static_cast<int>(kSlot.height), capturing ? p.amber_warn : p.cyan_bright);
    DrawIpcaTextRgba8(s, secondary ? "SECONDARY" : "PRIMARY", 226.0F, 43.0F, 10.5F,
        capturing ? p.amber_warn : p.gold, 0.14F, false);
    if (!pad_enabled)
        DrawIpcaTextRgba8(s, "TAB", 374.0F, 44.5F, 8.5F, capturing ? p.muted : p.ink, 0.12F, false);
    else if (!capturing)
        DrawIpcaTextRgba8(s, "NORTH/TAB", 332.0F, 44.5F, 8.0F, p.ink, 0.10F, false);

    DrawIpcaTextRgba8(s, dirty ? "UNSAVED CHANGES" : "ACTIVE BINDINGS", 436.0F, 18.0F, 8.5F,
        dirty ? p.gold : p.muted, 0.14F, false);
    const std::string_view close_hint = pad_enabled
        ? (capturing ? "ESC/F2 CANCEL" : (dirty ? "EAST DISCARD" : "EAST CLOSE"))
        : (capturing ? "ESC CANCEL" : "F2 / ESC CLOSE");
    if (!capturing)
        button(kClose, PcControlRegion::Close, btn_secondary);
    {
        const float cw = MeasureIpcaTextWidth(close_hint, 10.5F, 0.13F);
        DrawIpcaTextRgba8(s, close_hint,
            static_cast<float>(kClose.x) + (static_cast<float>(kClose.width) - cw) * 0.5F,
            static_cast<float>(kClose.y) + 8.5F, 10.5F, p.ink, 0.13F, false);
    }

    // Middle action grid & status band: strictly within y = [72..398] and independent of pad_enabled!
    const bool page2 = page == 1U;
    const bool page3 = page == 2U;
    const bool page4 = page == 3U;
    if (page4)
    {
        DrawIpcaTextRgba8(s, "GRAPHICS & RENDERING", 30.0F, 83.0F, 9.5F, p.cyan_bright, 0.15F, false);
    }
    else if (page3)
    {
        DrawIpcaTextRgba8(s, "INPUT TUNING", 30.0F, 83.0F, 9.5F, p.cyan_bright, 0.15F, false);
        DrawIpcaTextRgba8(s, "ACCESSIBILITY", 338.0F, 83.0F, 9.5F, p.cyan_bright, 0.15F, false);
    }
    else if (page2)
    {
        DrawIpcaTextRgba8(s, "MENU AND SYSTEM", 30.0F, 83.0F, 9.5F, p.cyan_bright, 0.15F, false);
    }
    else
    {
        DrawIpcaTextRgba8(s, "MOVEMENT AND AIM", 30.0F, 83.0F, 9.5F, p.cyan_bright, 0.15F, false);
        const std::string_view right_hdr = "ACTIONS AND EQUIPMENT";
        constexpr float kRightHdrMaxW = 164.0F;
        const float right_hdr_w = MeasureIpcaTextWidth(right_hdr, 9.5F, 0.12F);
        const float right_hdr_h = (right_hdr_w > kRightHdrMaxW && right_hdr_w > 1.0e-3F)
            ? std::max(7.2F, 9.5F * (kRightHdrMaxW / right_hdr_w))
            : 9.5F;
        const float right_hdr_y = 83.0F + (9.5F - right_hdr_h) * 0.5F;
        DrawIpcaTextRgba8(s, right_hdr, 338.0F, right_hdr_y, right_hdr_h, p.cyan_bright, 0.12F,
            false, {0U, 0U, 0U, 0U}, kRightHdrMaxW);
    }
    if (!capturing)
        button(kPage, PcControlRegion::Page, btn_secondary);
    const std::string_view page_label = page4
        ? "PAGE 4/4"
        : (page3 ? "PAGE 3/4" : (page2 ? "PAGE 2/4" : "PAGE 1/4"));
    {
        const float pw = MeasureIpcaTextWidth(page_label, 9.0F, 0.14F);
        DrawIpcaTextRgba8(s, page_label,
            static_cast<float>(kPage.x) + (static_cast<float>(kPage.width) - pw) * 0.5F,
            static_cast<float>(kPage.y) + 5.5F, 9.0F, capturing ? p.muted : p.gold, 0.14F, false);
    }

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
        const bool focused = i == active;
        const bool hovered = hover.action == i &&
            (hover.region == PcControlRegion::Binding || hover.region == PcControlRegion::Row);
        const Rgba8 accent = capturing && focused ? p.amber_warn : p.cyan_bright;

        if (focused)
        {
            DrawIpcaSelectionBrackets(s, static_cast<float>(row.x), static_cast<float>(row.y),
                static_cast<float>(row.width), static_cast<float>(row.height), high_contrast);
        }
        else
        {
            FillRoundedRectAa(s, static_cast<float>(row.x), static_cast<float>(row.y),
                static_cast<float>(row.width), static_cast<float>(row.height), 2.5F,
                hovered ? p.row_hover : p.row_bg, WithAlpha(p.border, 160U), 1.0F);
        }

        DrawIpcaTextRgba8(s, labels[i], static_cast<float>(row.x) + 12.0F,
            static_cast<float>(row.y) + (static_cast<float>(row.height) - 10.0F) * 0.5F, 10.0F,
            focused ? p.gold : (hovered ? p.ink : p.muted), 0.13F, false, {0U, 0U, 0U, 0U},
            page4 ? 336.0F : 152.0F);

        const Rect keycap = KeycapForPage(page, row);
        const Rgba8 keycap_bg = high_contrast
            ? (focused && capturing ? Rgba8{48U, 40U, 0U, 255U}
                                    : (hovered && hover.region == PcControlRegion::Binding
                                           ? Rgba8{40U, 40U, 40U, 255U}
                                           : Rgba8{0U, 0U, 0U, 255U}))
            : (focused && capturing ? Rgba8{72U, 52U, 24U, 255U}
                                    : (hovered && hover.region == PcControlRegion::Binding
                                           ? Rgba8{36U, 78U, 114U, 255U}
                                           : Rgba8{14U, 30U, 50U, 255U}));
        FillRoundedRectAa(s, static_cast<float>(keycap.x), static_cast<float>(keycap.y),
            static_cast<float>(keycap.width), static_cast<float>(keycap.height), 2.5F,
            keycap_bg, focused ? accent : WithAlpha(p.border, 180U), 1.0F);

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
            token = FormatBindingDisplayToken(secondary ? pair.secondary : pair.primary);
            if (token.starts_with("KEY "))
                token.remove_prefix(4U);
            if (focused && capturing)
                token = "...";
        }
        const float tok_h = token.size() > (page4 ? 16U : 10U) ? 8.5F : 10.0F;
        const float tok_w = MeasureIpcaTextWidth(token, tok_h, 0.12F);
        const float tok_x = std::max(static_cast<float>(keycap.x) + 4.0F,
            static_cast<float>(keycap.x) + (static_cast<float>(keycap.width) - tok_w) * 0.5F);
        DrawIpcaTextRgba8(s, token, tok_x,
            static_cast<float>(keycap.y) + (static_cast<float>(keycap.height) - tok_h) * 0.5F,
            tok_h, focused ? (capturing ? p.amber_warn : p.gold) : p.ink, 0.12F, false,
            {0U, 0U, 0U, 0U}, static_cast<float>(keycap.width) - 8.0F);
    }

    // Status row strictly inside y = [369..398] (note: capture hint in status band is kept
    // pad-independent so rows 72..399 remain identical when toggling pad_enabled!).
    FillRectBlend(s, 24, 369, 592, 1, p.electric_blue);
    const bool warning = capturing || status.starts_with("IN USE") ||
        status.starts_with("SAVE FAILED") || status.starts_with("UNSUPPORTED");
    FillRectBlend(s, 24, 378, 3, 17, warning ? p.amber_warn : p.cyan_bright);
    const std::string_view message = capturing ? "PRESS INPUT TO BIND" : status;
    DrawIpcaTextRgba8(s, message, 36.0F, 381.0F, 10.5F, warning ? p.gold : p.cyan_bright, 0.13F,
        false, {0U, 0U, 0U, 0U}, 398.0F);
    if (!capturing)
    {
        button(kClear, PcControlRegion::Clear,
            high_contrast ? Rgba8{20U, 20U, 20U, 255U} : Rgba8{20U, 42U, 64U, 255U});
        button(kSave, PcControlRegion::Save,
            high_contrast ? (dirty ? Rgba8{48U, 40U, 0U, 255U} : Rgba8{20U, 20U, 20U, 255U})
                          : (dirty ? Rgba8{72U, 52U, 22U, 255U} : Rgba8{18U, 52U, 78U, 255U}));
        const float clw = MeasureIpcaTextWidth("CLEAR", 10.0F, 0.14F);
        DrawIpcaTextRgba8(s, "CLEAR",
            static_cast<float>(kClear.x) + (static_cast<float>(kClear.width) - clw) * 0.5F,
            static_cast<float>(kClear.y) + 7.0F, 10.0F, p.ink, 0.14F, false);
        const float svw = MeasureIpcaTextWidth("SAVE", 10.0F, 0.14F);
        DrawIpcaTextRgba8(s, "SAVE",
            static_cast<float>(kSave.x) + (static_cast<float>(kSave.width) - svw) * 0.5F,
            static_cast<float>(kSave.y) + 7.0F, 10.0F, dirty ? p.gold : p.cyan_bright, 0.14F, false);
    }

    // Footer band strictly at y >= 402 (so pad_enabled / capturing changes stay below row 399!).
    if (pad_enabled && capturing)
    {
        DrawIpcaTextRgba8(s, "PAD BUTTONS BIND IN CAPTURE", 24.0F, 406.0F, 10.5F, p.gold, 0.14F, false);
        (void)DrawIpcaKeyLegendPill(s, 24.0F, 425.0F, "ESC/F2", "CANCEL INPUT", high_contrast);
    }
    else if (pad_enabled)
    {
        float kx = 24.0F;
        kx = DrawIpcaKeyLegendPill(s, kx, 404.0F, "D-PAD", "SELECT", high_contrast);
        kx = DrawIpcaKeyLegendPill(s, kx, 404.0F, "NORTH", "SLOT", high_contrast);
        kx = DrawIpcaKeyLegendPill(s, kx, 404.0F, "SOUTH", "REBIND", high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx, 404.0F, "START", "SAVE", high_contrast);
        float kx2 = 24.0F;
        kx2 = DrawIpcaKeyLegendPill(s, kx2, 424.0F, "WEST", "CLEAR", high_contrast);
        kx2 = DrawIpcaKeyLegendPill(s, kx2, 424.0F, "EAST", "CLOSE/DISCARD", high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx2, 424.0F, "F9", "RESET", high_contrast);
    }
    else if (capturing)
    {
        (void)DrawIpcaKeyLegendPill(s, 24.0F, 412.0F, "ESC/F2", "CANCEL INPUT", high_contrast);
    }
    else if (page4)
    {
        float kx = 24.0F;
        kx = DrawIpcaKeyLegendPill(s, kx, 404.0F, "INS", "QUICK TOGGLE", high_contrast);
        kx = DrawIpcaKeyLegendPill(s, kx, 404.0F, "ENTER", "ADJUST", high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx, 404.0F, "F8", "SAVE", high_contrast);
        float kx2 = 24.0F;
        kx2 = DrawIpcaKeyLegendPill(s, kx2, 424.0F, "F9", "RESET DRAFT", high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx2, 424.0F, "ESC", "DISCARD", high_contrast);
    }
    else if (page3)
    {
        float kx = 24.0F;
        kx = DrawIpcaKeyLegendPill(s, kx, 404.0F, "ARROWS", "SELECT", high_contrast);
        kx = DrawIpcaKeyLegendPill(s, kx, 404.0F, "ENTER", "ADJUST", high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx, 404.0F, "DEL", "RESET", high_contrast);
        float kx2 = 24.0F;
        kx2 = DrawIpcaKeyLegendPill(s, kx2, 424.0F, "F8", "SAVE", high_contrast);
        kx2 = DrawIpcaKeyLegendPill(s, kx2, 424.0F, "F9", "RESET DRAFT", high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx2, 424.0F, "ESC", "DISCARD", high_contrast);
    }
    else
    {
        float kx = 24.0F;
        kx = DrawIpcaKeyLegendPill(s, kx, 404.0F, "ARROWS", "SELECT", high_contrast);
        kx = DrawIpcaKeyLegendPill(s, kx, 404.0F, "TAB", "SLOT", high_contrast);
        kx = DrawIpcaKeyLegendPill(s, kx, 404.0F, "ENTER", "REBIND", high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx, 404.0F, "DEL", "CLEAR", high_contrast);
        float kx2 = 24.0F;
        kx2 = DrawIpcaKeyLegendPill(s, kx2, 424.0F, "F8", "SAVE", high_contrast);
        kx2 = DrawIpcaKeyLegendPill(s, kx2, 424.0F, "F9", "RESET DRAFT", high_contrast);
        (void)DrawIpcaKeyLegendPill(s, kx2, 424.0F, "ESC", "DISCARD", high_contrast);
    }
}
} // namespace omega::app
