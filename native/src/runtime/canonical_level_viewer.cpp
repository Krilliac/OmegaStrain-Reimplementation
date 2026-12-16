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
    return mode == RenderMeshRasterMode::Fill ||
           mode == RenderMeshRasterMode::Wireframe;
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
} // namespace omega::runtime
