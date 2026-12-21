#pragma once

#include "omega/frontend_presentation/retail_frontend_cpu_raster.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

namespace omega::content
{
class FrontEndScreenBundle;
class FrontEndTextureBinding;
struct LoadedWeaponMesh;
struct RetailArcadeHudBundle;
} // namespace omega::content

namespace omega::retail
{
struct FntV3IR;
} // namespace omega::retail

namespace omega::frontend::presentation
{
inline constexpr std::uint32_t kRetailFrontEndFrameWidth = kCanonicalRasterWidth;
inline constexpr std::uint32_t kRetailFrontEndFrameHeight = kCanonicalRasterHeight;
inline constexpr std::size_t kPcProfileLabelMaxBytes = 32U;

// Navigation and live row labels must agree on the same button ordinals.
// Both walks separately suppress the subtree of a hidden ancestor.
[[nodiscard]] constexpr bool IsSelectableRetailButton(
    const asset::FrontendWidgetIR& widget) noexcept
{
    return widget.kind == asset::FrontendWidgetKind::Button &&
        widget.visible && widget.enabled;
}

// [any thread; reentrant] Test a point in composed-frame pixels against a
// decoded GUI rectangle. Left and top are inclusive, right and bottom exclusive.
// The caller handles the host viewport, inherited visibility and button order.
[[nodiscard]] bool RetailWidgetContainsRasterPoint(
    const asset::FrontendWidgetRectangleIR& rectangle, double x, double y) noexcept;

// Identity-free failure categories. Safe to surface to a host log; they never
// carry owner paths, member names, strings, or payloads.
enum class RetailFrontEndFrameError : std::uint8_t
{
    InvalidRetailCapability = 0U,
    UnsupportedRootWidget,
    MissingRootVisualBinding,
    MissingTextureBinding,
    InvalidGeometry,
    TransformFailure,
    ProjectionFailure,
    ArithmeticFailure,
    RasterizationFailure,
    LimitExceeded,
    AllocationFailure,
};

using RetailFrontEndFrameResult =
    std::expected<OwnedRgba8Frame, RetailFrontEndFrameError>;

// Identity-free code-path/value tally for a single compose. Carries only
// aggregate counts (never owner strings, member names, or payloads); safe to
// surface to a host log. Populated when a non-null pointer is passed to
// ComposeRetailFrontEndFrame; the compositor itself does no I/O, so the caller
// decides whether/when to emit it (e.g. under an OPENOMEGA_FRONTEND_TRACE gate).
struct RetailFrontEndFrameDiagnostics final
{
    std::uint32_t visual_nodes_visited = 0U;
    std::uint32_t ie_triangles_emitted = 0U;
    std::uint32_t triangles_skipped_out_of_range = 0U;
    std::uint32_t triangles_skipped_non_finite = 0U;
    std::uint32_t triangles_skipped_degenerate = 0U;
    std::uint32_t text_widgets_seen = 0U;
    std::uint32_t strings_resolved = 0U;
    std::uint32_t strings_missing = 0U;
    std::uint32_t fonts_resolved = 0U;
    std::uint32_t fonts_missing = 0U;
    std::uint32_t text_layouts_failed = 0U;
    std::uint32_t glyph_quads_emitted = 0U;
    std::uint32_t animated_nodes = 0U;
    std::uint32_t total_triangles = 0U;
    std::uint32_t frame_width = 0U;
    std::uint32_t frame_height = 0U;
    // Subset of ie_triangles_emitted from nodes flat in the default projection.
    std::uint32_t alternate_plane_triangles = 0U;
    // Subset of IE triangles moved behind the primary screen as one group.
    std::uint32_t shared_backdrop_triangles = 0U;
    // Runtime substitutions are distinct from disc string-table matches.
    std::uint32_t pc_labels_resolved = 0U;
    // Resolved rows that also submitted an on-canvas source glyph. A missing
    // font, an empty layout or an ellipsis alone cannot count as a choice.
    std::uint32_t pc_labels_emitted = 0U;
};

// [any thread; stateless/reentrant] Composes one decoded front-end screen into a
// single fully owned 640x448 developer-preview frame. The root GUI widget
// selects the screen's visual scope and resolves the root IE node; the entire IE
// visual subtree below it is emitted in depth-first PREORDER (each node draws
// its own triangles under its accumulated world transform = parent_world * local,
// then recurses into its children). That preorder, mixed claimed/unclaimed
// sibling handling, the IE-vs-GUI lane order, and submission-ordinal painter
// depth are bounded experimental PROJECT policies; the public evidence does not
// establish the complete retail interleave or render order. The fixed IE->raster
// axis bridge is applied outermost and exactly once. By default IE Y supplies
// screen vertical. If every transformed point in a node has the same projected
// height and the other vertical plane varies, the whole node uses that plane.
// This preview policy leaves mixed geometry on the default projection.
// A leading, separate shared-scope container covering the canvas at strong
// vertex alpha is drawn behind the primary screen. Internal order is preserved
// for both groups. Later controls retain their original submission order.
// Submission order supplies depth because IE depth may exceed raster bounds.
//
// After the IE geometry, a GUI text pass (Phase 2) walks the widget tree and
// emits textured glyph quads for visible Text/Button widgets -- string resolved
// via the bundle string table, font/atlas via the bundle resolvers, glyphs laid
// out by LayoutRetailText -- appended last by the same project-owned policy so
// they carry the highest submission ordinals and draw on top. GUI action
// interaction is a later phase.
//
// `animation_tick` (Phase 3b) advances the IE animation tracks: for each visual
// node carrying tracks, the timeline is evaluated at this tick (via the retail
// timeline primitive) and the node's interpolated positions (VERTEX tracks),
// UV offset (UVOFF tracks, applied as (uv+offset-0.5)*scale+0.5 with unit scale),
// and opacity (OPACITY tracks, multiplied into vertex-colour alpha) are used in
// place of the frame-0 base values. Tick 0 (the default) reproduces the static
// frame-0 screen exactly; a node with no tracks is unaffected at any tick. The
// caller owns the live->authored tick mapping (this boundary assigns no rate);
// interactive preview uses elapsed time at the configured step duration.
// Frame-indexed captures retain one tick per render. Both are project policies.
// The walk is FAIL-SOFT: a node
// whose declared texture member is not resolvable draws untextured (vertex colors
// only); an out-of-range vertex index, a non-finite transform/projection/colour,
// or a degenerate (zero-area, kernel-rejected) triangle drops only that triangle;
// a non-finite node world transform drops only that node's subtree. Only a wholly
// empty screen, an invalid capability/root widget, a traversal/raster limit, or
// an allocation failure is a hard error.
//
// `selected_widget_identifier` names the currently-focused menu widget (Phase 3
// navigation): its text is drawn in a distinct highlight colour so the player can
// see the selection. It is a bounded project-owned affordance (the retail
// selected-button visual is not yet reverse-engineered); an empty value or an
// identifier no widget carries simply draws every label in its normal colour.
// In Create Agent controller mode, a nonempty selection also limits row
// markers to the bound, visible and enabled button. An empty selection
// retains the original diagnostic visual walk.
//
// On Load Agent only, pc_profile_labels supplies optional display text by
// visible, enabled button ordinal, matching navigation. Only buttons with an
// explicit empty reference and no matching static text can use it. A label
// must be 1 to 32 printable ASCII bytes. It may be shortened to fit the row.
// The caller retains these strings. They are never logged or stored here.
// The immutable bundle and optional synchronous raster executor are borrowed
// for this call only. The result owns its bytes independently of the caller.
[[nodiscard]] RetailFrontEndFrameResult ComposeRetailFrontEndFrame(
    const content::FrontEndScreenBundle& bundle,
    RetailFrontEndRasterLimits limits = {},
    RetailFrontEndFrameDiagnostics* diagnostics = nullptr,
    std::string_view selected_widget_identifier = {},
    std::uint32_t animation_tick = 0U,
    RetailFrontEndRasterExecutor executor = {},
    std::span<const std::string_view> pc_profile_labels = {},
    bool adapt_ps2_text_for_pc = false) noexcept;

struct RetailCommandCenterFrameParams final
{
    std::string_view level_code;
    std::string_view agent_callsign;
    std::string_view rank_label;
    std::string_view primary_title;
    std::string_view secondary_title;
    std::uint32_t animation_tick = 0U;
    bool adapt_ps2_text_for_pc = false;
    std::size_t selected_mission_index = 0U;
    std::size_t mission_count = 18U;
    std::string_view campaign_stats_line{};
    std::string_view agency_rank_label{};
    std::uint32_t completed_mission_mask = 0U;
    std::string_view agency_medals_line{};
};

// [any thread; stateless/reentrant] Composes the genuine disc Command Center
// hub from CMDCENTR.GUI / CMDCENTR.IE / SHELL.IE / CMDCENTR .TDX textures and
// measured MISSION-RING geometry into a canonical 640x448 RGBA8 frame.
[[nodiscard]] RetailFrontEndFrameResult ComposeRetailCommandCenterFrame(
    const content::FrontEndScreenBundle& command_center_bundle,
    const RetailCommandCenterFrameParams& params = {},
    RetailFrontEndRasterLimits limits = {}) noexcept;

struct RetailInGamePauseFrameParams final
{
    std::size_t selected_item_index = 0U;
    std::array<std::string_view, 7U> menu_labels_override{};
    std::string_view header_callsign;
    std::string_view panel_heading_primary;
    std::string_view panel_heading_secondary;
    std::span<const std::string_view> primary_list_lines{};
    std::span<const std::string_view> secondary_list_lines{};
    std::string_view completed_value;
    std::string_view time_value;
    std::string_view par_value;
    std::string_view footer_prompt;
    bool adapt_ps2_text_for_pc = false;
};

// [any thread; stateless/reentrant] Composes the genuine disc In-Game PDA
// Pause screen from INGAMENU + GAME (.GUI/.IE/.TDX + DEFAULT.FNT + STRINGS.DAT).
[[nodiscard]] RetailFrontEndFrameResult ComposeRetailInGamePauseFrame(
    const content::FrontEndScreenBundle& pause_bundle,
    const content::FrontEndScreenBundle& base_shell_bundle,
    const RetailInGamePauseFrameParams& params = {},
    RetailFrontEndRasterLimits limits = {}) noexcept;

struct RetailMissionSummaryFrameParams final
{
    bool show_failed_tab = false;
    std::string_view heading_override;
    std::span<const std::string_view> summary_lines{};
    std::string_view completed_value;
    std::string_view time_value;
    std::string_view par_value;
    std::string_view missed_notice;
    std::string_view continue_prompt;
    bool adapt_ps2_text_for_pc = false;
    std::span<const std::string_view> failed_lines{};
    std::string_view agency_rank_label{};
    std::string_view campaign_progress_line{};
    std::string_view agency_medals_line{};
};

// [any thread; stateless/reentrant] Composes the genuine disc Post-Mission
// Summary screen from SUMMARY + GAME (.GUI/.IE/.TDX + DEFAULT.FNT + STRINGS.DAT).
[[nodiscard]] RetailFrontEndFrameResult ComposeRetailMissionSummaryFrame(
    const content::FrontEndScreenBundle& summary_bundle,
    const content::FrontEndScreenBundle& base_shell_bundle,
    const RetailMissionSummaryFrameParams& params = {},
    RetailFrontEndRasterLimits limits = {}) noexcept;

struct RetailHudRadarBlip final
{
    float right_meters = 0.0F;
    float forward_meters = 0.0F;
    std::uint8_t kind = 0U; // 0=patrol, 1=search, 2=alert, 3=pickup, 4=ally
};

struct RetailArcadeHudFrameParams final
{
    std::uint32_t health_percent = 100U;
    std::uint32_t armor_percent = 100U;
    float danger_level = 0.0F;
    std::uint32_t ammo_in_mag = 0U;
    std::uint32_t ammo_reserve = 0U;
    float player_yaw_radians = 0.0F;
    bool flashlight_on = false;
    bool aiming = false;
    std::span<const RetailHudRadarBlip> radar_blips{};
    bool has_objective = false;
    float objective_bearing_radians = 0.0F;
    std::string_view banner_text;
    const content::LoadedWeaponMesh* active_weapon_mesh = nullptr;
    const retail::FntV3IR* hud_font = nullptr;
    const content::FrontEndTextureBinding* hud_font_atlas = nullptr;
    bool has_target_lock_screen_pos = false;
    float target_lock_screen_x = 320.0F;
    float target_lock_screen_y = 224.0F;
};

// [any thread; stateless/reentrant] Composes the genuine disc in-game HUD from
// GAMEDATA/COMMON/IARCADEN.HOG + active 3D weapon .SKM/.TDX + DEFAULT.FNT with
// straight-alpha Porter-Duff compositing onto a transparent 640x448 surface.
[[nodiscard]] RetailFrontEndFrameResult ComposeRetailArcadeHudFrame(
    const content::RetailArcadeHudBundle& hud_bundle,
    const RetailArcadeHudFrameParams& params = {},
    RetailFrontEndRasterLimits limits = {}) noexcept;

struct RetailSubViewFrameParams final
{
    std::string_view heading{};
    std::string_view subheading{};
    std::span<const std::string_view> body_lines{};
    std::string_view footer_prompt{};
    std::uint32_t animation_tick = 0U;
    bool adapt_ps2_text_for_pc = false;
    bool suppress_static_gui_text = false;
};

// [any thread; stateless/reentrant] Composes a retail disc sub-view screen
// (e.g. BRIEFING, DOSSIERS, EQSETUP, EQMODIFY, GAMEOPT2, MEDALS, RANKS, STATS)
// optionally layered over the GAME shell backdrop, with optional static GUI
// text suppression and title-safe dynamic DEFAULT.FNT text overlay.
[[nodiscard]] RetailFrontEndFrameResult ComposeRetailSubViewFrame(
    const content::FrontEndScreenBundle& sub_view_bundle,
    const content::FrontEndScreenBundle* base_shell_bundle = nullptr,
    const RetailSubViewFrameParams& params = {},
    RetailFrontEndRasterLimits limits = {}) noexcept;
} // namespace omega::frontend::presentation
