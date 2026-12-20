#include "omega/runtime/canonical_level_viewer.h"
#include "omega/runtime/scene_transform.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <utility>

namespace omega::runtime
{
namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr float kPiFloat = 3.14159265358979323846F;
constexpr double kClipPivotZ = 0.5;
// Framed vertices lie in [-0.8, 0.8] x [-0.8, 0.8] x [0.1, 0.9], whose maximum
// radius from clip pivot (0, 0, 0.5) is sqrt(0.8^2 + 0.8^2 + 0.4^2) = 1.2.
// Scaling rotated Z by (0.4 / 1.2) around 0.5 keeps every framed vertex within
// Direct3D [0.1, 0.9] depth across all yaw/pitch angles.
constexpr double kOrbitDepthScale = 0.4 / 1.2;

[[nodiscard]] bool IsValidRasterMode(const RenderMeshRasterMode mode) noexcept
{
    switch (mode)
    {
    case RenderMeshRasterMode::Fill:
    case RenderMeshRasterMode::Wireframe:
        return true;
    }
    return false;
}

[[nodiscard]] RenderMeshRasterMode ToggleRasterMode(
    const RenderMeshRasterMode mode) noexcept
{
    return mode == RenderMeshRasterMode::Fill
        ? RenderMeshRasterMode::Wireframe
        : RenderMeshRasterMode::Fill;
}

[[nodiscard]] float NormalizeZero(const float value) noexcept
{
    return value == 0.0F ? 0.0F : value;
}

[[nodiscard]] bool IsFiniteMatrix(const asset::Matrix4x4IR& matrix) noexcept
{
    for (const float element : matrix.row_major)
    {
        if (!std::isfinite(element))
            return false;
    }
    return true;
}

[[nodiscard]] bool NarrowToFloat(const double value, float& output) noexcept
{
    if (!std::isfinite(value))
        return false;
    if (std::abs(value) > static_cast<double>(std::numeric_limits<float>::max()))
        return false;
    output = static_cast<float>(value);
    return true;
}

[[nodiscard]] bool AreTightenedLimits(
    const CanonicalLevelViewerLimits& limits) noexcept
{
    const CanonicalLevelViewerLimits maxima;
    return limits.maximum_source_cells <= maxima.maximum_source_cells &&
           limits.maximum_renderable_cells <= maxima.maximum_renderable_cells &&
           limits.maximum_pages <= maxima.maximum_pages &&
           limits.maximum_meshes_per_page <= maxima.maximum_meshes_per_page &&
           limits.maximum_positions <= maxima.maximum_positions &&
           limits.maximum_triangle_indices <= maxima.maximum_triangle_indices &&
           limits.maximum_output_bytes <= maxima.maximum_output_bytes;
}

[[nodiscard]] std::expected<void, std::string> ValidateControlValues(
    const CanonicalLevelViewerCameraControl& control,
    const bool enforce_clamped_ranges)
{
    if (!std::isfinite(control.yaw_radians) ||
        !std::isfinite(control.pitch_radians) ||
        !std::isfinite(control.zoom) ||
        !std::isfinite(control.pan_x) ||
        !std::isfinite(control.pan_y))
    {
        return std::unexpected(
            std::string{"canonical level viewer camera control must be finite"});
    }
    if (control.zoom <= 0.0F)
    {
        return std::unexpected(
            std::string{"canonical level viewer camera zoom must be positive"});
    }
    if (!IsValidRasterMode(control.raster_mode))
    {
        return std::unexpected(
            std::string{"canonical level viewer raster mode is invalid"});
    }
    if (enforce_clamped_ranges)
    {
        if (control.pitch_radians < kCanonicalLevelViewerMinimumPitchRadians ||
            control.pitch_radians > kCanonicalLevelViewerMaximumPitchRadians)
        {
            return std::unexpected(
                std::string{"canonical level viewer camera pitch is out of range"});
        }
        if (control.zoom < kCanonicalLevelViewerMinimumZoom ||
            control.zoom > kCanonicalLevelViewerMaximumZoom)
        {
            return std::unexpected(
                std::string{"canonical level viewer camera zoom is out of range"});
        }
        if (control.pan_x < kCanonicalLevelViewerMinimumPan ||
            control.pan_x > kCanonicalLevelViewerMaximumPan ||
            control.pan_y < kCanonicalLevelViewerMinimumPan ||
            control.pan_y > kCanonicalLevelViewerMaximumPan)
        {
            return std::unexpected(
                std::string{"canonical level viewer camera pan is out of range"});
        }
    }
    return {};
}

[[nodiscard]] bool IsIdentityCameraTransform(
    const CanonicalLevelViewerCameraControl& control) noexcept
{
    return control.yaw_radians == 0.0F &&
           control.pitch_radians == 0.0F &&
           control.zoom == 1.0F &&
           control.pan_x == 0.0F &&
           control.pan_y == 0.0F;
}

[[nodiscard]] std::expected<void, std::string> ValidatePageComposedTransforms(
    const asset::SceneIR& scene, const asset::SceneCameraIR& camera)
{
    if (scene.render_meshes.size() != scene.mesh_instances.size())
    {
        return std::unexpected(
            std::string{"canonical level viewer page mesh/instance count mismatch"});
    }
    for (const asset::SceneMeshInstanceIR& instance : scene.mesh_instances)
    {
        if (instance.render_mesh_index >= scene.render_meshes.size())
        {
            return std::unexpected(
                std::string{"canonical level viewer page mesh index is out of range"});
        }
        const auto composed = ComposeObjectToClip(camera, instance.local_to_world);
        if (!composed)
        {
            return std::unexpected(
                std::string{"canonical level viewer page transform is non-finite"});
        }
    }
    return {};
}
} // namespace

std::expected<CanonicalLevelViewerCameraControl, std::string>
StepCanonicalLevelViewerCameraControl(
    const CanonicalLevelViewerCameraControl& current,
    const CanonicalLevelViewerCameraDelta& delta)
{
    if (auto valid_current = ValidateControlValues(current, false); !valid_current)
        return std::unexpected(std::move(valid_current.error()));

    if (!std::isfinite(delta.yaw_delta_radians) ||
        !std::isfinite(delta.pitch_delta_radians) ||
        !std::isfinite(delta.zoom_factor) ||
        !std::isfinite(delta.pan_x_delta) ||
        !std::isfinite(delta.pan_y_delta))
    {
        return std::unexpected(
            std::string{"canonical level viewer camera delta must be finite"});
    }
    if (delta.zoom_factor <= 0.0F)
    {
        return std::unexpected(
            std::string{"canonical level viewer camera zoom factor must be positive"});
    }

    if (delta.reset)
    {
        CanonicalLevelViewerCameraControl reset_control{};
        if (delta.toggle_raster_mode)
            reset_control.raster_mode = ToggleRasterMode(reset_control.raster_mode);
        return reset_control;
    }

    const double raw_yaw =
        static_cast<double>(current.yaw_radians) +
        static_cast<double>(delta.yaw_delta_radians);
    if (!std::isfinite(raw_yaw))
    {
        return std::unexpected(
            std::string{"canonical level viewer camera yaw is non-finite"});
    }
    const double wrapped_yaw = std::remainder(raw_yaw, kTwoPi);
    if (!std::isfinite(wrapped_yaw))
    {
        return std::unexpected(
            std::string{"canonical level viewer camera yaw is non-finite"});
    }

    const double raw_pitch =
        static_cast<double>(current.pitch_radians) +
        static_cast<double>(delta.pitch_delta_radians);
    const double raw_zoom =
        static_cast<double>(current.zoom) *
        static_cast<double>(delta.zoom_factor);
    const double raw_pan_x =
        static_cast<double>(current.pan_x) +
        static_cast<double>(delta.pan_x_delta);
    const double raw_pan_y =
        static_cast<double>(current.pan_y) +
        static_cast<double>(delta.pan_y_delta);
    if (!std::isfinite(raw_pitch) || !std::isfinite(raw_zoom) ||
        !std::isfinite(raw_pan_x) || !std::isfinite(raw_pan_y))
    {
        return std::unexpected(
            std::string{"canonical level viewer camera step overflowed"});
    }

    CanonicalLevelViewerCameraControl next{};
    next.yaw_radians = NormalizeZero(std::clamp(
        static_cast<float>(wrapped_yaw), -kPiFloat, kPiFloat));
    next.pitch_radians = NormalizeZero(static_cast<float>(std::clamp(
        raw_pitch,
        static_cast<double>(kCanonicalLevelViewerMinimumPitchRadians),
        static_cast<double>(kCanonicalLevelViewerMaximumPitchRadians))));
    next.zoom = static_cast<float>(std::clamp(
        raw_zoom,
        static_cast<double>(kCanonicalLevelViewerMinimumZoom),
        static_cast<double>(kCanonicalLevelViewerMaximumZoom)));
    next.pan_x = NormalizeZero(static_cast<float>(std::clamp(
        raw_pan_x,
        static_cast<double>(kCanonicalLevelViewerMinimumPan),
        static_cast<double>(kCanonicalLevelViewerMaximumPan))));
    next.pan_y = NormalizeZero(static_cast<float>(std::clamp(
        raw_pan_y,
        static_cast<double>(kCanonicalLevelViewerMinimumPan),
        static_cast<double>(kCanonicalLevelViewerMaximumPan))));
    next.raster_mode = delta.toggle_raster_mode
        ? ToggleRasterMode(current.raster_mode)
        : current.raster_mode;
    return next;
}

std::expected<asset::SceneCameraIR, std::string>
ComposeCanonicalLevelViewerCamera(
    const CanonicalLevelViewCamera& base_view,
    const CanonicalLevelViewerCameraControl& control)
{
    if (auto valid_control = ValidateControlValues(control, true); !valid_control)
        return std::unexpected(std::move(valid_control.error()));

    if (!IsFiniteMatrix(base_view.camera.world_to_view) ||
        !IsFiniteMatrix(base_view.camera.view_to_clip))
    {
        return std::unexpected(
            std::string{"canonical level viewer base camera is non-finite"});
    }

    if (IsIdentityCameraTransform(control))
    {
        const auto verified =
            ComposeObjectToClip(base_view.camera, asset::kIdentityMatrix4x4IR);
        if (!verified)
        {
            return std::unexpected(
                std::string{"canonical level viewer camera composition is non-finite"});
        }
        return base_view.camera;
    }

    const double yaw = static_cast<double>(control.yaw_radians);
    const double pitch = static_cast<double>(control.pitch_radians);
    const double zoom = static_cast<double>(control.zoom);
    const double pan_x = static_cast<double>(control.pan_x);
    const double pan_y = static_cast<double>(control.pan_y);

    const double cy = std::cos(yaw);
    const double sy = std::sin(yaw);
    const double cp = std::cos(pitch);
    const double sp = std::sin(pitch);

    // R = R_x(pitch) * R_y(yaw), orthonormal post-framing orbit in clip space
    // around pivot (0, 0, 0.5).
    const double r00 = cy;
    const double r01 = 0.0;
    const double r02 = sy;
    const double r10 = sp * sy;
    const double r11 = cp;
    const double r12 = -sp * cy;
    const double r20 = -cp * sy;
    const double r21 = sp;
    const double r22 = cp * cy;

    // Post-framing transform:
    //   x' = zoom * (R0 * (p - pivot)) + pan_x
    //   y' = zoom * (R1 * (p - pivot)) + pan_y
    //   z' = kOrbitDepthScale * (R2 * (p - pivot)) + 0.5
    //   w' = 1
    const std::array<double, 16U> post_clip{
        zoom * r00, zoom * r01, zoom * r02, pan_x - kClipPivotZ * zoom * r02,
        zoom * r10, zoom * r11, zoom * r12, pan_y - kClipPivotZ * zoom * r12,
        kOrbitDepthScale * r20, kOrbitDepthScale * r21, kOrbitDepthScale * r22,
        kClipPivotZ - kClipPivotZ * kOrbitDepthScale * r22,
        0.0, 0.0, 0.0, 1.0,
    };

    asset::SceneCameraIR composed;
    composed.world_to_view = base_view.camera.world_to_view;
    for (std::size_t row = 0U; row < 4U; ++row)
    {
        for (std::size_t col = 0U; col < 4U; ++col)
        {
            double value = 0.0;
            for (std::size_t inner = 0U; inner < 4U; ++inner)
            {
                value += post_clip[row * 4U + inner] *
                         static_cast<double>(
                             base_view.camera.view_to_clip.row_major[inner * 4U + col]);
            }
            float narrowed = 0.0F;
            if (!NarrowToFloat(value, narrowed))
            {
                return std::unexpected(
                    std::string{"canonical level viewer camera composition overflowed"});
            }
            composed.view_to_clip.row_major[row * 4U + col] = narrowed;
        }
    }

    const auto verified =
        ComposeObjectToClip(composed, asset::kIdentityMatrix4x4IR);
    if (!verified)
    {
        return std::unexpected(
            std::string{"canonical level viewer camera composition is non-finite"});
    }
    return composed;
}

std::expected<CanonicalLevelViewerModel, std::string>
BuildCanonicalLevelViewerModel(
    const asset::LevelSpatialIR& spatial,
    const CanonicalLevelViewerLimits& limits)
{
    if (!AreTightenedLimits(limits))
    {
        return std::unexpected(
            std::string{"canonical level viewer limits may only tighten safety maxima"});
    }
    if (limits.maximum_meshes_per_page == 0U)
    {
        return std::unexpected(
            std::string{"canonical level viewer page mesh capacity must be nonzero"});
    }

    const CanonicalLevelSceneLimits scene_limits{
        .maximum_cells = limits.maximum_source_cells,
        .maximum_positions = limits.maximum_positions,
        .maximum_triangle_indices = limits.maximum_triangle_indices,
        .maximum_output_bytes = limits.maximum_output_bytes,
    };
    auto canonical_scene = BuildCanonicalLevelScene(spatial, scene_limits);
    if (!canonical_scene)
        return std::unexpected(std::move(canonical_scene.error()));

    const CanonicalLevelViewCameraLimits camera_limits{
        .maximum_cells = limits.maximum_source_cells,
        .maximum_positions = limits.maximum_positions,
        .maximum_triangle_indices = limits.maximum_triangle_indices,
    };
    auto base_view =
        BuildCanonicalLevelDiagnosticViewCamera(*canonical_scene, camera_limits);
    if (!base_view)
        return std::unexpected(std::move(base_view.error()));

    // Apply the diagnostic framing camera onto the canonical scene before
    // paging so every generated render page inherits it verbatim.
    canonical_scene->camera = base_view->camera;

    const CanonicalLevelRenderPageLimits page_limits{
        .maximum_source_cells = limits.maximum_source_cells,
        .maximum_renderable_cells = limits.maximum_renderable_cells,
        .maximum_pages = limits.maximum_pages,
        .maximum_meshes_per_page = limits.maximum_meshes_per_page,
        .maximum_positions = limits.maximum_positions,
        .maximum_triangle_indices = limits.maximum_triangle_indices,
        .maximum_output_bytes = limits.maximum_output_bytes,
    };
    auto render_pages = BuildCanonicalLevelRenderPages(*canonical_scene, page_limits);
    if (!render_pages)
        return std::unexpected(std::move(render_pages.error()));

    std::uint64_t total_page_meshes = 0U;
    for (CanonicalLevelRenderPage& page : render_pages->pages)
    {
        page.scene.camera = base_view->camera;
        if (auto valid_page = ValidatePageComposedTransforms(
                page.scene, page.scene.camera);
            !valid_page)
        {
            return std::unexpected(std::move(valid_page.error()));
        }
        const std::uint64_t page_mesh_count =
            static_cast<std::uint64_t>(page.scene.render_meshes.size());
        if (page_mesh_count >
            std::numeric_limits<std::uint64_t>::max() - total_page_meshes)
        {
            return std::unexpected(
                std::string{"canonical level viewer mesh accounting overflowed"});
        }
        total_page_meshes += page_mesh_count;
    }

    const std::uint64_t total_source_cells =
        static_cast<std::uint64_t>(canonical_scene->cells.size());
    const std::uint64_t non_renderable_cells =
        static_cast<std::uint64_t>(render_pages->non_renderable_source_cells.size());
    if (total_page_meshes != base_view->framed_cells ||
        non_renderable_cells > total_source_cells ||
        total_page_meshes != total_source_cells - non_renderable_cells)
    {
        return std::unexpected(
            std::string{"canonical level viewer accounting invariant failed"});
    }

    return CanonicalLevelViewerModel{
        .base_view = *base_view,
        .render_pages = std::move(*render_pages),
        .total_source_cells = total_source_cells,
        .renderable_cells = total_page_meshes,
        .active_page_index = 0U,
        .camera_control = CanonicalLevelViewerCameraControl{},
    };
}

CanonicalLevelViewerAccounting DescribeCanonicalLevelViewer(
    const CanonicalLevelViewerModel& model) noexcept
{
    const std::uint64_t page_count =
        static_cast<std::uint64_t>(model.render_pages.pages.size());
    const bool has_valid_active_page =
        model.active_page_index < model.render_pages.pages.size();
    return CanonicalLevelViewerAccounting{
        .total_source_cells = model.total_source_cells,
        .renderable_cells = model.renderable_cells,
        .non_renderable_cells = static_cast<std::uint64_t>(
            model.render_pages.non_renderable_source_cells.size()),
        .page_count = page_count,
        .active_page_index = has_valid_active_page
            ? static_cast<std::uint64_t>(model.active_page_index)
            : 0U,
        .active_page_mesh_count = has_valid_active_page
            ? static_cast<std::uint64_t>(
                  model.render_pages.pages[model.active_page_index]
                      .scene.render_meshes.size())
            : 0U,
        .framed_positions = model.base_view.framed_positions,
        .source_axes = model.base_view.source_axes,
    };
}

std::expected<void, std::string> SelectCanonicalLevelViewerPage(
    CanonicalLevelViewerModel& model, const std::size_t page_index)
{
    if (model.render_pages.pages.empty())
    {
        return std::unexpected(
            std::string{"canonical level viewer has no renderable pages"});
    }
    if (page_index >= model.render_pages.pages.size())
    {
        return std::unexpected(
            std::string{"canonical level viewer page index is out of range"});
    }
    model.active_page_index = page_index;
    return {};
}

std::expected<std::size_t, std::string> StepCanonicalLevelViewerPage(
    CanonicalLevelViewerModel& model, const std::ptrdiff_t delta)
{
    if (model.render_pages.pages.empty())
    {
        return std::unexpected(
            std::string{"canonical level viewer has no renderable pages"});
    }
    const std::size_t page_count = model.render_pages.pages.size();
    if (model.active_page_index >= page_count)
    {
        return std::unexpected(
            std::string{"canonical level viewer active page index is out of range"});
    }

    std::size_t next_index = model.active_page_index;
    if (delta > 0)
    {
        const std::size_t step = static_cast<std::size_t>(delta) % page_count;
        next_index = (next_index + step) % page_count;
    }
    else if (delta < 0)
    {
        const std::size_t magnitude =
            static_cast<std::size_t>(-(delta + 1)) + 1U;
        const std::size_t step = magnitude % page_count;
        next_index = (next_index + page_count - step) % page_count;
    }
    model.active_page_index = next_index;
    return next_index;
}

std::expected<asset::SceneIR, std::string> BuildCanonicalLevelViewerPageScene(
    const CanonicalLevelViewerModel& model, const std::size_t page_index,
    const CanonicalLevelViewerCameraControl& camera_control)
{
    auto composed_camera =
        ComposeCanonicalLevelViewerCamera(model.base_view, camera_control);
    if (!composed_camera)
        return std::unexpected(std::move(composed_camera.error()));

    if (model.render_pages.pages.empty())
    {
        if (page_index != 0U)
        {
            return std::unexpected(
                std::string{"canonical level viewer page index is out of range"});
        }
        return asset::SceneIR{.camera = *composed_camera};
    }

    if (page_index >= model.render_pages.pages.size())
    {
        return std::unexpected(
            std::string{"canonical level viewer page index is out of range"});
    }

    const CanonicalLevelRenderPage& page = model.render_pages.pages[page_index];
    if (auto valid_page = ValidatePageComposedTransforms(
            page.scene, *composed_camera);
        !valid_page)
    {
        return std::unexpected(std::move(valid_page.error()));
    }

    try
    {
        asset::SceneIR scene = page.scene;
        scene.camera = *composed_camera;
        return scene;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"canonical level viewer page scene allocation failed"});
    }
}

std::expected<asset::SceneIR, std::string> BuildActiveCanonicalLevelViewerPageScene(
    const CanonicalLevelViewerModel& model)
{
    return BuildCanonicalLevelViewerPageScene(
        model, model.active_page_index, model.camera_control);
}

namespace
{
[[nodiscard]] bool IsFinitePoint(const asset::Float3IR& point) noexcept
{
    return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
}

[[nodiscard]] bool AreTightenedBoxUvLimits(const BoxProjectedMeshLimits& limits) noexcept
{
    const BoxProjectedMeshLimits maxima{};
    return limits.maximum_output_vertices > 0U &&
           limits.maximum_output_vertices <= maxima.maximum_output_vertices &&
           limits.maximum_output_bytes > 0U &&
           limits.maximum_output_bytes <= maxima.maximum_output_bytes;
}

// Minimal 5x7 uppercase ASCII + digits + punctuation bitmap glyphs (5 bits wide
// per row, MSB at bit 4 on the left). Strictly project-authored diagnostic HUD.
[[nodiscard]] std::array<std::uint8_t, 7U> LookupHudGlyph5x7(const char ch) noexcept
{
    switch (ch)
    {
    case '0':
        return {0x0EU, 0x11U, 0x13U, 0x15U, 0x19U, 0x11U, 0x0EU};
    case '1':
        return {0x04U, 0x0CU, 0x04U, 0x04U, 0x04U, 0x04U, 0x0EU};
    case '2':
        return {0x0EU, 0x11U, 0x01U, 0x02U, 0x04U, 0x08U, 0x1FU};
    case '3':
        return {0x1FU, 0x02U, 0x04U, 0x02U, 0x01U, 0x11U, 0x0EU};
    case '4':
        return {0x02U, 0x06U, 0x0AU, 0x12U, 0x1FU, 0x02U, 0x02U};
    case '5':
        return {0x1FU, 0x10U, 0x1EU, 0x01U, 0x01U, 0x11U, 0x0EU};
    case '6':
        return {0x06U, 0x08U, 0x10U, 0x1EU, 0x11U, 0x11U, 0x0EU};
    case '7':
        return {0x1FU, 0x01U, 0x02U, 0x04U, 0x08U, 0x08U, 0x08U};
    case '8':
        return {0x0EU, 0x11U, 0x11U, 0x0EU, 0x11U, 0x11U, 0x0EU};
    case '9':
        return {0x0EU, 0x11U, 0x11U, 0x0FU, 0x01U, 0x02U, 0x0CU};
    case 'A':
        return {0x0EU, 0x11U, 0x11U, 0x1FU, 0x11U, 0x11U, 0x11U};
    case 'C':
        return {0x0EU, 0x11U, 0x10U, 0x10U, 0x10U, 0x11U, 0x0EU};
    case 'E':
        return {0x1FU, 0x10U, 0x10U, 0x1EU, 0x10U, 0x10U, 0x1FU};
    case 'F':
        return {0x1FU, 0x10U, 0x10U, 0x1EU, 0x10U, 0x10U, 0x10U};
    case 'G':
        return {0x0EU, 0x11U, 0x10U, 0x17U, 0x11U, 0x11U, 0x0FU};
    case 'H':
        return {0x11U, 0x11U, 0x11U, 0x1FU, 0x11U, 0x11U, 0x11U};
    case 'I':
        return {0x0EU, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x0EU};
    case 'L':
        return {0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x1FU};
    case 'M':
        return {0x11U, 0x1BU, 0x15U, 0x15U, 0x11U, 0x11U, 0x11U};
    case 'N':
        return {0x11U, 0x19U, 0x15U, 0x13U, 0x11U, 0x11U, 0x11U};
    case 'O':
        return {0x0EU, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x0EU};
    case 'P':
        return {0x1EU, 0x11U, 0x11U, 0x1EU, 0x10U, 0x10U, 0x10U};
    case 'R':
        return {0x1EU, 0x11U, 0x11U, 0x1EU, 0x14U, 0x12U, 0x11U};
    case 'S':
        return {0x0FU, 0x10U, 0x10U, 0x0EU, 0x01U, 0x01U, 0x1EU};
    case 'W':
        return {0x11U, 0x11U, 0x11U, 0x15U, 0x15U, 0x1BU, 0x11U};
    case '/':
        return {0x01U, 0x02U, 0x02U, 0x04U, 0x08U, 0x08U, 0x10U};
    case '-':
        return {0x00U, 0x00U, 0x00U, 0x1FU, 0x00U, 0x00U, 0x00U};
    case ':':
        return {0x00U, 0x04U, 0x04U, 0x00U, 0x04U, 0x04U, 0x00U};
    case ' ':
    default:
        return {0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    }
}

void PutHudPixel(
    std::vector<std::uint8_t>& rgba8,
    const std::uint32_t width,
    const std::uint32_t height,
    const std::uint32_t x,
    const std::uint32_t y,
    const std::array<std::uint8_t, 4U> color) noexcept
{
    if (x >= width || y >= height)
        return;
    const std::size_t offset =
        (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
         static_cast<std::size_t>(x)) *
        4U;
    rgba8[offset + 0U] = color[0U];
    rgba8[offset + 1U] = color[1U];
    rgba8[offset + 2U] = color[2U];
    rgba8[offset + 3U] = color[3U];
}
} // namespace

std::expected<BoxProjectedMeshGeometry, std::string>
BuildBoxProjectedMeshGeometry(
    const std::span<const asset::Float3IR> positions,
    const std::span<const std::uint32_t> triangle_indices,
    const float uv_scale,
    const BoxProjectedMeshLimits& limits)
{
    if (!AreTightenedBoxUvLimits(limits))
    {
        return std::unexpected(
            std::string{"box-projected mesh limits must be nonzero and tighten-only"});
    }
    if (!std::isfinite(uv_scale) || uv_scale <= 0.0F)
    {
        return std::unexpected(
            std::string{"box-projected mesh uv_scale must be finite and positive"});
    }
    if (triangle_indices.size() % 3U != 0U)
    {
        return std::unexpected(
            std::string{"box-projected mesh triangle_indices must be a multiple of 3"});
    }

    const std::uint64_t output_vertices =
        static_cast<std::uint64_t>(triangle_indices.size());
    if (output_vertices > limits.maximum_output_vertices ||
        output_vertices > std::numeric_limits<std::uint32_t>::max())
    {
        return std::unexpected(
            std::string{"box-projected mesh vertex budget exceeded"});
    }
    constexpr std::uint64_t kBytesPerOutputVertex =
        sizeof(asset::Float3IR) + sizeof(std::array<float, 2>) + sizeof(std::uint32_t);
    if (output_vertices > limits.maximum_output_bytes / kBytesPerOutputVertex)
    {
        return std::unexpected(
            std::string{"box-projected mesh byte budget exceeded"});
    }

    try
    {
        BoxProjectedMeshGeometry out{};
        out.positions.reserve(static_cast<std::size_t>(output_vertices));
        out.uvs.reserve(static_cast<std::size_t>(output_vertices));
        out.triangle_indices.reserve(static_cast<std::size_t>(output_vertices));

        const double scale = static_cast<double>(uv_scale);
        for (std::size_t i = 0U; i < triangle_indices.size(); i += 3U)
        {
            const std::uint32_t idx0 = triangle_indices[i + 0U];
            const std::uint32_t idx1 = triangle_indices[i + 1U];
            const std::uint32_t idx2 = triangle_indices[i + 2U];
            if (idx0 >= positions.size() || idx1 >= positions.size() || idx2 >= positions.size())
            {
                return std::unexpected(
                    std::string{"box-projected mesh triangle index is out of range"});
            }

            const std::array<asset::Float3IR, 3U> tri{
                positions[idx0], positions[idx1], positions[idx2]};
            if (!IsFinitePoint(tri[0U]) || !IsFinitePoint(tri[1U]) || !IsFinitePoint(tri[2U]))
            {
                return std::unexpected(
                    std::string{"box-projected mesh vertex position is non-finite"});
            }

            const double e1x = static_cast<double>(tri[1U].x) - static_cast<double>(tri[0U].x);
            const double e1y = static_cast<double>(tri[1U].y) - static_cast<double>(tri[0U].y);
            const double e1z = static_cast<double>(tri[1U].z) - static_cast<double>(tri[0U].z);
            const double e2x = static_cast<double>(tri[2U].x) - static_cast<double>(tri[0U].x);
            const double e2y = static_cast<double>(tri[2U].y) - static_cast<double>(tri[0U].y);
            const double e2z = static_cast<double>(tri[2U].z) - static_cast<double>(tri[0U].z);

            const double nx = e1y * e2z - e1z * e2y;
            const double ny = e1z * e2x - e1x * e2z;
            const double nz = e1x * e2y - e1y * e2x;
            const double ax = std::abs(nx);
            const double ay = std::abs(ny);
            const double az = std::abs(nz);

            // Dominant-axis plane selection; degenerate zero-area triangles fall
            // back deterministically to the (x, y) plane.
            enum class ProjectionPlane : std::uint8_t
            {
                YZ = 0U,
                XZ = 1U,
                XY = 2U,
            };
            ProjectionPlane plane = ProjectionPlane::XY;
            if (std::isfinite(ax) && std::isfinite(ay) && std::isfinite(az) &&
                (ax + ay + az) > 1.0e-24)
            {
                if (ax >= ay && ax >= az)
                    plane = ProjectionPlane::YZ;
                else if (ay >= ax && ay >= az)
                    plane = ProjectionPlane::XZ;
                else
                    plane = ProjectionPlane::XY;
            }

            const std::uint32_t base_index =
                static_cast<std::uint32_t>(out.positions.size());
            for (std::size_t corner = 0U; corner < 3U; ++corner)
            {
                const asset::Float3IR& p = tri[corner];
                double raw_u = 0.0;
                double raw_v = 0.0;
                switch (plane)
                {
                case ProjectionPlane::YZ:
                    raw_u = static_cast<double>(p.y) * scale;
                    raw_v = static_cast<double>(p.z) * scale;
                    break;
                case ProjectionPlane::XZ:
                    raw_u = static_cast<double>(p.x) * scale;
                    raw_v = static_cast<double>(p.z) * scale;
                    break;
                case ProjectionPlane::XY:
                    raw_u = static_cast<double>(p.x) * scale;
                    raw_v = static_cast<double>(p.y) * scale;
                    break;
                }

                float u = 0.0F;
                float v = 0.0F;
                if (!NarrowToFloat(raw_u, u) || !NarrowToFloat(raw_v, v))
                {
                    return std::unexpected(
                        std::string{"box-projected mesh UV overflowed float range"});
                }
                out.positions.push_back(p);
                out.uvs.push_back(std::array<float, 2>{NormalizeZero(u), NormalizeZero(v)});
                out.triangle_indices.push_back(
                    base_index + static_cast<std::uint32_t>(corner));
            }
        }
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"box-projected mesh allocation failed"});
    }
}

std::expected<CanonicalLevelPageFrustumVisibility, std::string>
EvaluatePageFrustumVisibility(
    const CanonicalLevelViewerModel& model,
    const CanonicalLevelRenderPage& page)
{
    const auto composed_camera =
        ComposeCanonicalLevelViewerCamera(model.base_view, model.camera_control);
    if (!composed_camera)
        return std::unexpected(composed_camera.error());

    if (page.scene.render_meshes.size() != page.scene.mesh_instances.size())
    {
        return std::unexpected(
            std::string{"canonical level viewer page mesh/instance count mismatch"});
    }

    CanonicalLevelPageFrustumVisibility stats{};
    stats.total_page_meshes = static_cast<std::uint64_t>(page.scene.mesh_instances.size());

    for (const asset::SceneMeshInstanceIR& instance : page.scene.mesh_instances)
    {
        if (instance.render_mesh_index >= page.scene.render_meshes.size())
        {
            return std::unexpected(
                std::string{"canonical level viewer page mesh index is out of range"});
        }
        const auto object_to_clip =
            ComposeObjectToClip(*composed_camera, instance.local_to_world);
        if (!object_to_clip)
        {
            return std::unexpected(
                std::string{"canonical level viewer page transform is non-finite"});
        }

        const asset::RenderMeshIR& mesh =
            page.scene.render_meshes[instance.render_mesh_index];
        if (mesh.positions.empty())
        {
            ++stats.culled_meshes;
            continue;
        }

        asset::Float3IR bounds_min = mesh.positions[0U];
        asset::Float3IR bounds_max = mesh.positions[0U];
        if (!IsFinitePoint(bounds_min))
        {
            return std::unexpected(
                std::string{"canonical level viewer mesh vertex is non-finite"});
        }
        for (std::size_t i = 1U; i < mesh.positions.size(); ++i)
        {
            const asset::Float3IR& p = mesh.positions[i];
            if (!IsFinitePoint(p))
            {
                return std::unexpected(
                    std::string{"canonical level viewer mesh vertex is non-finite"});
            }
            bounds_min.x = std::min(bounds_min.x, p.x);
            bounds_min.y = std::min(bounds_min.y, p.y);
            bounds_min.z = std::min(bounds_min.z, p.z);
            bounds_max.x = std::max(bounds_max.x, p.x);
            bounds_max.y = std::max(bounds_max.y, p.y);
            bounds_max.z = std::max(bounds_max.z, p.z);
        }

        if (IsBoxPossiblyVisible(*object_to_clip, bounds_min, bounds_max))
            ++stats.possibly_visible_meshes;
        else
            ++stats.culled_meshes;
    }

    return stats;
}

std::expected<CanonicalLevelViewerHudImage, std::string>
RenderCanonicalLevelViewerHudRgba8(
    const CanonicalLevelViewerModel& model,
    const std::uint32_t width,
    const std::uint32_t height)
{
    if (width < kCanonicalLevelViewerHudMinimumWidth ||
        width > kCanonicalLevelViewerHudMaximumWidth ||
        height < kCanonicalLevelViewerHudMinimumHeight ||
        height > kCanonicalLevelViewerHudMaximumHeight)
    {
        return std::unexpected(
            std::string{"canonical level viewer HUD dimensions are out of range"});
    }
    if (!IsValidRasterMode(model.camera_control.raster_mode))
    {
        return std::unexpected(
            std::string{"canonical level viewer raster mode is invalid"});
    }

    const std::uint64_t total_bytes =
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ULL;
    if (total_bytes > kCanonicalLevelViewerHudMaximumBytes)
    {
        return std::unexpected(
            std::string{"canonical level viewer HUD byte budget exceeded"});
    }

    const CanonicalLevelViewerAccounting accounting = DescribeCanonicalLevelViewer(model);
    const std::uint64_t display_page =
        accounting.page_count == 0U ? 0U : (accounting.active_page_index + 1U);
    const char* const wire_text =
        model.camera_control.raster_mode == RenderMeshRasterMode::Wireframe ? "ON" : "OFF";

    try
    {
        const std::string banner =
            "PAGE " + std::to_string(display_page) + "/" +
            std::to_string(accounting.page_count) +
            "  MESHES " + std::to_string(accounting.active_page_mesh_count) +
            "  CELLS " + std::to_string(accounting.renderable_cells) + "/" +
            std::to_string(accounting.total_source_cells) +
            "  WIRE " + wire_text;

        CanonicalLevelViewerHudImage image{};
        image.width = width;
        image.height = height;
        image.rgba8.resize(static_cast<std::size_t>(total_bytes));

        constexpr std::array<std::uint8_t, 4U> kBackground{16U, 22U, 32U, 224U};
        constexpr std::array<std::uint8_t, 4U> kTopHighlight{42U, 64U, 88U, 255U};
        constexpr std::array<std::uint8_t, 4U> kBottomAccent{64U, 180U, 220U, 255U};
        constexpr std::array<std::uint8_t, 4U> kShadow{6U, 10U, 16U, 255U};
        constexpr std::array<std::uint8_t, 4U> kForeground{236U, 246U, 255U, 255U};

        for (std::uint32_t y = 0U; y < height; ++y)
        {
            const auto row_color = (y == 0U)
                ? kTopHighlight
                : ((y + 1U == height) ? kBottomAccent : kBackground);
            for (std::uint32_t x = 0U; x < width; ++x)
                PutHudPixel(image.rgba8, width, height, x, y, row_color);
        }

        const std::uint64_t scaled2_width =
            static_cast<std::uint64_t>(banner.size()) * 12ULL + 16ULL;
        const std::uint32_t scale =
            (height >= 24U && static_cast<std::uint64_t>(width) >= scaled2_width) ? 2U : 1U;
        const std::uint32_t glyph_height = 7U * scale;
        const std::uint32_t glyph_advance = 6U * scale;
        const std::uint32_t start_x = 4U * scale;
        const std::uint32_t start_y =
            (height > glyph_height) ? ((height - glyph_height) / 2U) : 1U;

        std::uint32_t cursor_x = start_x;
        for (const char ch : banner)
        {
            if (cursor_x >= width)
                break;
            const auto rows = LookupHudGlyph5x7(ch);
            for (std::uint32_t gy = 0U; gy < 7U; ++gy)
            {
                const std::uint8_t bits = rows[gy];
                for (std::uint32_t gx = 0U; gx < 5U; ++gx)
                {
                    if ((bits & static_cast<std::uint8_t>(1U << (4U - gx))) == 0U)
                        continue;
                    for (std::uint32_t sy = 0U; sy < scale; ++sy)
                    {
                        for (std::uint32_t sx = 0U; sx < scale; ++sx)
                        {
                            const std::uint32_t px = cursor_x + gx * scale + sx;
                            const std::uint32_t py = start_y + gy * scale + sy;
                            if (px + 1U < width && py + 1U < height)
                                PutHudPixel(image.rgba8, width, height, px + 1U, py + 1U, kShadow);
                        }
                    }
                }
            }
            for (std::uint32_t gy = 0U; gy < 7U; ++gy)
            {
                const std::uint8_t bits = rows[gy];
                for (std::uint32_t gx = 0U; gx < 5U; ++gx)
                {
                    if ((bits & static_cast<std::uint8_t>(1U << (4U - gx))) == 0U)
                        continue;
                    for (std::uint32_t sy = 0U; sy < scale; ++sy)
                    {
                        for (std::uint32_t sx = 0U; sx < scale; ++sx)
                        {
                            const std::uint32_t px = cursor_x + gx * scale + sx;
                            const std::uint32_t py = start_y + gy * scale + sy;
                            PutHudPixel(image.rgba8, width, height, px, py, kForeground);
                        }
                    }
                }
            }
            cursor_x += glyph_advance;
        }

        return image;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"canonical level viewer HUD allocation failed"});
    }
}
} // namespace omega::runtime
