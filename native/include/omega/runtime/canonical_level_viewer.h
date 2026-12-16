#pragma once

#include "omega/asset/level_spatial_ir.h"
#include "omega/asset/scene_ir.h"
#include "omega/runtime/canonical_level_render_pages.h"
#include "omega/runtime/canonical_level_scene.h"
#include "omega/runtime/canonical_level_view_camera.h"
#include "omega/runtime/render_mesh_draw_list.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace omega::runtime
{
inline constexpr float kCanonicalLevelViewerMinimumPitchRadians = -1.3962634F;
inline constexpr float kCanonicalLevelViewerMaximumPitchRadians = 1.3962634F;
inline constexpr float kCanonicalLevelViewerMinimumZoom = 0.25F;
inline constexpr float kCanonicalLevelViewerMaximumZoom = 16.0F;
inline constexpr float kCanonicalLevelViewerMinimumPan = -4.0F;
inline constexpr float kCanonicalLevelViewerMaximumPan = 4.0F;
inline constexpr std::uint64_t kMaximumBoxProjectedMeshVertices = 4ULL << 20U;
inline constexpr std::uint32_t kCanonicalLevelViewerHudMinimumWidth = 16U;
inline constexpr std::uint32_t kCanonicalLevelViewerHudMinimumHeight = 12U;
inline constexpr std::uint32_t kCanonicalLevelViewerHudMaximumWidth = 2048U;
inline constexpr std::uint32_t kCanonicalLevelViewerHudMaximumHeight = 256U;
inline constexpr std::uint64_t kCanonicalLevelViewerHudMaximumBytes =
    static_cast<std::uint64_t>(kCanonicalLevelViewerHudMaximumWidth) *
    static_cast<std::uint64_t>(kCanonicalLevelViewerHudMaximumHeight) * 4ULL;

// Tighten-only developer viewer composition budgets. These match the upstream
// canonical scene, render-page, and diagnostic view-camera maxima and establish
// no retail scene, camera, or renderer limit.
struct CanonicalLevelViewerLimits
{
    std::uint64_t maximum_source_cells = 4096U;
    std::uint64_t maximum_renderable_cells = 4096U;
    std::uint64_t maximum_pages = 4096U;
    std::uint64_t maximum_meshes_per_page = kMaximumCanonicalLevelMeshesPerPage;
    std::uint64_t maximum_positions = 1ULL << 20U;
    std::uint64_t maximum_triangle_indices = 6ULL << 20U;
    // ABI-local logical host-footprint budget for owned values and payloads.
    // This is neither a serialization size nor an exact heap-allocation cap.
    std::uint64_t maximum_output_bytes = 128ULL * 1024ULL * 1024ULL;
};

// Path-free structural totals for the developer canonical level viewer. This
// deliberately omits every decoded coordinate, extent, centre, scale, member
// name, or filesystem path so it may be logged safely.
struct CanonicalLevelViewerAccounting
{
    std::uint64_t total_source_cells = 0U;
    std::uint64_t renderable_cells = 0U;
    std::uint64_t non_renderable_cells = 0U;
    std::uint64_t page_count = 0U;
    std::uint64_t active_page_index = 0U;
    std::uint64_t active_page_mesh_count = 0U;
    std::uint64_t framed_positions = 0U;
    // Decoded source axes assigned to the clip horizontal, vertical, and depth
    // stages by `BuildCanonicalLevelDiagnosticViewCamera` (0=X, 1=Y, 2=Z).
    std::array<std::uint8_t, 3> source_axes{0U, 1U, 2U};

    bool operator==(const CanonicalLevelViewerAccounting&) const = default;
};

// Project-owned developer diagnostic inspection control. This drives post-framing
// clip-space orbit, zoom, pan, and raster fill/wireframe display only; it carries
// zero retail camera, projection, placement, or visibility claim.
struct CanonicalLevelViewerCameraControl
{
    float yaw_radians = 0.0F;
    float pitch_radians = 0.0F;
    float zoom = 1.0F;
    float pan_x = 0.0F;
    float pan_y = 0.0F;
    RenderMeshRasterMode raster_mode = RenderMeshRasterMode::Fill;

    friend constexpr bool operator==(
        const CanonicalLevelViewerCameraControl&,
        const CanonicalLevelViewerCameraControl&) noexcept = default;
};

struct CanonicalLevelViewerCameraDelta
{
    float yaw_delta_radians = 0.0F;
    float pitch_delta_radians = 0.0F;
    float zoom_factor = 1.0F;
    float pan_x_delta = 0.0F;
    float pan_y_delta = 0.0F;
    bool toggle_raster_mode = false;
    bool reset = false;

    friend constexpr bool operator==(
        const CanonicalLevelViewerCameraDelta&,
        const CanonicalLevelViewerCameraDelta&) noexcept = default;
};

// Developer-only paged canonical level viewer state. Geometry stays verbatim in
// decoded source coordinates across every render page, with explicit source-cell
// ordinals retained for both renderable and non-renderable cells.
struct CanonicalLevelViewerModel
{
    CanonicalLevelViewCamera base_view;
    CanonicalLevelRenderPages render_pages;
    std::uint64_t total_source_cells = 0U;
    std::uint64_t renderable_cells = 0U;
    std::size_t active_page_index = 0U;
    CanonicalLevelViewerCameraControl camera_control{};

    bool operator==(const CanonicalLevelViewerModel&) const = default;
};

// [any thread; reentrant] Steps developer camera control state deterministically.
// Rejects non-finite inputs, non-positive zoom_factor, and invalid raster-mode
// enums. Wraps yaw into [-pi, pi], clamps pitch to +-1.3962634 rad, clamps zoom
// to [0.25, 16.0], clamps pan_x/pan_y to [-4.0, 4.0], and supports reset and
// Fill/Wireframe raster toggling.
[[nodiscard]] std::expected<CanonicalLevelViewerCameraControl, std::string>
StepCanonicalLevelViewerCameraControl(
    const CanonicalLevelViewerCameraControl& current,
    const CanonicalLevelViewerCameraDelta& delta);

// [any thread; reentrant] Composes the developer diagnostic viewer camera from
// `base_view` and `control`. At identity defaults (yaw=0, pitch=0, zoom=1,
// pan_x=0, pan_y=0), returns `base_view.camera` verbatim. Otherwise composes a
// post-framing 3D orbit around clip pivot (0, 0, 0.5) that scales output Z by
// (0.4 / 1.2) around 0.5 so every framed vertex remains strictly inside the
// Direct3D [0.1, 0.9] depth range across all angles, then validates finite
// `ComposeObjectToClip`.
//
// This is developer diagnostic framing ONLY. It makes zero retail camera,
// projection, axis, handedness, placement, or visibility claim.
[[nodiscard]] std::expected<asset::SceneCameraIR, std::string>
ComposeCanonicalLevelViewerCamera(
    const CanonicalLevelViewCamera& base_view,
    const CanonicalLevelViewerCameraControl& control);

// [any worker thread; reentrant] Composes `BuildCanonicalLevelScene` ->
// `BuildCanonicalLevelDiagnosticViewCamera` -> `BuildCanonicalLevelRenderPages`,
// applies `base_view.camera` onto every page, validates finite composed
// object-to-clip transforms on every page, and guarantees complete structural
// accounting with zero silent truncation beyond 63 meshes.
[[nodiscard]] std::expected<CanonicalLevelViewerModel, std::string>
BuildCanonicalLevelViewerModel(
    const asset::LevelSpatialIR& spatial,
    const CanonicalLevelViewerLimits& limits = CanonicalLevelViewerLimits{});

// [any thread; reentrant] Returns path-free structural totals for `model`.
[[nodiscard]] CanonicalLevelViewerAccounting DescribeCanonicalLevelViewer(
    const CanonicalLevelViewerModel& model) noexcept;

// [any thread; reentrant] Selects an exact 0-based render page. Fails closed
// without mutating `model` when the model has no renderable pages or
// `page_index` is out of range.
[[nodiscard]] std::expected<void, std::string> SelectCanonicalLevelViewerPage(
    CanonicalLevelViewerModel& model, std::size_t page_index);

// [any thread; reentrant] Steps the active render page by `delta` with
// wrap-around across `[0, page_count)`. Fails closed without mutating `model`
// when the model has no renderable pages or its active index is out of range.
[[nodiscard]] std::expected<std::size_t, std::string> StepCanonicalLevelViewerPage(
    CanonicalLevelViewerModel& model, std::ptrdiff_t delta);

// [any thread; reentrant] Builds a renderer-facing `SceneIR` for an explicit
// page index and camera control without mutating `model` or modifying canonical
// vertex positions. When the model has no renderable pages and `page_index == 0`,
// returns an empty `SceneIR` carrying the composed camera.
[[nodiscard]] std::expected<asset::SceneIR, std::string>
BuildCanonicalLevelViewerPageScene(
    const CanonicalLevelViewerModel& model, std::size_t page_index,
    const CanonicalLevelViewerCameraControl& camera_control);

// [any thread; reentrant] Builds a renderer-facing `SceneIR` for
// `model.active_page_index` using `model.camera_control`.
[[nodiscard]] std::expected<asset::SceneIR, std::string>
BuildActiveCanonicalLevelViewerPageScene(
    const CanonicalLevelViewerModel& model);

// Tighten-only safety ceilings for `BuildBoxProjectedMeshGeometry`.
struct BoxProjectedMeshLimits
{
    std::uint64_t maximum_output_vertices = kMaximumBoxProjectedMeshVertices;
    std::uint64_t maximum_output_bytes = 128ULL * 1024ULL * 1024ULL;
};

// Unindexed triangle geometry with deterministic face-normal dominant-axis
// box-projected UVs (`|nx| -> (y, z)`, `|ny| -> (x, z)`, `|nz| -> (x, y)`),
// ready for shaded/textured developer rendering.
struct BoxProjectedMeshGeometry
{
    std::vector<asset::Float3IR> positions;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::uint32_t> triangle_indices;

    bool operator==(const BoxProjectedMeshGeometry&) const = default;
};

// [any thread; reentrant] Expands indexed triangle geometry into unindexed
// triangles with finite face-normal dominant-axis box-projected UVs and
// sequential indices. Rejects non-finite or non-positive `uv_scale`, incomplete
// triangles, out-of-range indices, non-finite coordinates, widened/zero limits,
// and budget overflows; falls back to `(x, y)` projection for degenerate zero-
// area triangles.
[[nodiscard]] std::expected<BoxProjectedMeshGeometry, std::string>
BuildBoxProjectedMeshGeometry(
    std::span<const asset::Float3IR> positions,
    std::span<const std::uint32_t> triangle_indices,
    float uv_scale = 1.0F,
    const BoxProjectedMeshLimits& limits = BoxProjectedMeshLimits{});

// Conservative Direct3D clip-volume visibility counts for one render page under
// the viewer's composed camera.
struct CanonicalLevelPageFrustumVisibility
{
    std::uint64_t total_page_meshes = 0U;
    std::uint64_t possibly_visible_meshes = 0U;
    std::uint64_t culled_meshes = 0U;

    friend constexpr bool operator==(
        const CanonicalLevelPageFrustumVisibility&,
        const CanonicalLevelPageFrustumVisibility&) noexcept = default;
};

// [any thread; reentrant] Evaluates conservative frustum visibility for every
// mesh in `page` against `ComposeCanonicalLevelViewerCamera(model.base_view,
// model.camera_control)` using `IsBoxPossiblyVisible`. Guarantees
// `possibly_visible_meshes + culled_meshes == total_page_meshes`.
[[nodiscard]] std::expected<CanonicalLevelPageFrustumVisibility, std::string>
EvaluatePageFrustumVisibility(
    const CanonicalLevelViewerModel& model,
    const CanonicalLevelRenderPage& page);

// Owned path-free RGBA8 diagnostic HUD banner rasterized in pure stdlib C++.
struct CanonicalLevelViewerHudImage
{
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::vector<std::uint8_t> rgba8;

    bool operator==(const CanonicalLevelViewerHudImage&) const = default;
};

// [any thread; reentrant] Renders a deterministic, path-free diagnostic HUD
// banner (`PAGE x/y  MESHES m  CELLS r/t  WIRE ON/OFF`) into an owned RGBA8
// buffer using an embedded 5x7 ASCII glyph table. Enforces strict width/height
// and byte ceilings and contains zero paths, coordinates, or retail text.
[[nodiscard]] std::expected<CanonicalLevelViewerHudImage, std::string>
RenderCanonicalLevelViewerHudRgba8(
    const CanonicalLevelViewerModel& model,
    std::uint32_t width,
    std::uint32_t height);
} // namespace omega::runtime
