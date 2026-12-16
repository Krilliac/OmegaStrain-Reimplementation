#include "omega/runtime/canonical_level_viewer.h"
#include "omega/runtime/scene_transform.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

[[nodiscard]] bool NearlyEqual(const float lhs, const float rhs,
                               const float tolerance = 1.0e-5F) noexcept
{
    return std::abs(lhs - rhs) <= tolerance * std::max({1.0F, std::abs(lhs), std::abs(rhs)});
}

[[nodiscard]] omega::asset::SpatialMeshIR MakeTriangleCell(
    const float offset_x, const float offset_y, const float offset_z)
{
    return omega::asset::SpatialMeshIR{
        .vertices = {
            {.x = offset_x, .y = offset_y, .z = offset_z},
            {.x = offset_x + 1.0F, .y = offset_y, .z = offset_z},
            {.x = offset_x, .y = offset_y + 1.0F, .z = offset_z + 0.5F},
        },
        .triangles = {
            {.vertex_indices = {0U, 1U, 2U}},
        },
    };
}

[[nodiscard]] std::array<float, 4U> MultiplyMatrixPoint(
    const omega::asset::Matrix4x4IR& matrix, const omega::asset::Float3IR& point) noexcept
{
    std::array<float, 4U> out{};
    for (std::size_t row = 0U; row < 4U; ++row)
    {
        out[row] = matrix.row_major[row * 4U + 0U] * point.x +
                   matrix.row_major[row * 4U + 1U] * point.y +
                   matrix.row_major[row * 4U + 2U] * point.z +
                   matrix.row_major[row * 4U + 3U];
    }
    return out;
}
} // namespace

int main()
{
    // 1. Empty level produces identity view, zero pages, complete accounting,
    //    fail-closed page stepping, and an empty active page scene.
    {
        omega::asset::LevelSpatialIR empty;
        auto model = omega::runtime::BuildCanonicalLevelViewerModel(empty);
        Check(model.has_value(), "an empty level builds a canonical viewer model");
        if (model)
        {
            const auto accounting = omega::runtime::DescribeCanonicalLevelViewer(*model);
            Check(accounting.total_source_cells == 0U &&
                      accounting.renderable_cells == 0U &&
                      accounting.non_renderable_cells == 0U &&
                      accounting.page_count == 0U &&
                      accounting.active_page_index == 0U &&
                      accounting.active_page_mesh_count == 0U &&
                      accounting.framed_positions == 0U &&
                      accounting.source_axes == std::array<std::uint8_t, 3>{0U, 1U, 2U},
                  "empty level accounting reports exact zeros and identity axis order");
            Check(model->base_view.camera.world_to_view == omega::asset::kIdentityMatrix4x4IR &&
                      model->base_view.camera.view_to_clip == omega::asset::kIdentityMatrix4x4IR,
                  "empty level keeps the identity base camera");
            Check(!omega::runtime::SelectCanonicalLevelViewerPage(*model, 0U),
                  "selecting page 0 fails closed when there are no renderable pages");
            Check(!omega::runtime::StepCanonicalLevelViewerPage(*model, 1),
                  "stepping pages fails closed when there are no renderable pages");
            auto active_scene =
                omega::runtime::BuildActiveCanonicalLevelViewerPageScene(*model);
            Check(active_scene && active_scene->render_meshes.empty() &&
                      active_scene->mesh_instances.empty() &&
                      active_scene->camera == model->base_view.camera,
                  "empty level builds an empty active page scene with the identity camera");
            Check(!omega::runtime::BuildCanonicalLevelViewerPageScene(
                      *model, 1U, model->camera_control),
                  "empty level rejects nonzero page indices");
        }
    }

    // 2. Non-renderable-only cells are accounted accurately with zero pages.
    {
        omega::asset::LevelSpatialIR spatial;
        spatial.terrain_cells.push_back(omega::asset::SpatialMeshIR{});
        spatial.terrain_cells.push_back(omega::asset::SpatialMeshIR{
            .vertices = {{.x = 1.0F, .y = 2.0F, .z = 3.0F}},
            .triangles = {},
        });
        auto model = omega::runtime::BuildCanonicalLevelViewerModel(spatial);
        Check(model.has_value(), "non-renderable-only cells build cleanly");
        if (model)
        {
            const auto accounting = omega::runtime::DescribeCanonicalLevelViewer(*model);
            Check(accounting.total_source_cells == 2U &&
                      accounting.renderable_cells == 0U &&
                      accounting.non_renderable_cells == 2U &&
                      accounting.renderable_cells + accounting.non_renderable_cells ==
                          accounting.total_source_cells &&
                      accounting.page_count == 0U &&
                      accounting.active_page_mesh_count == 0U &&
                      accounting.framed_positions == 0U,
                  "non-renderable-only level preserves total and non-renderable counts");
            Check(model->render_pages.non_renderable_source_cells.size() == 2U &&
                      model->render_pages.non_renderable_source_cells[0] ==
                          omega::runtime::SourceCellOrdinal{.value = 0U} &&
                      model->render_pages.non_renderable_source_cells[1] ==
                          omega::runtime::SourceCellOrdinal{.value = 1U},
                  "non-renderable-only cells retain exact source ordinals");
            Check(!omega::runtime::SelectCanonicalLevelViewerPage(*model, 0U),
                  "non-renderable-only level fails closed on page selection");
        }
    }

    // 3. >63 renderable cells: 65 renderable + 3 empty interleaved = 68 source cells
    //    -> 2 pages (63 + 2), exact SourceCellOrdinal preservation, verbatim coordinates,
    //    and page selection / stepping / wrap / fail-closed checks.
    {
        omega::asset::LevelSpatialIR spatial;
        std::vector<std::uint32_t> expected_renderable_ordinals;
        std::vector<std::uint32_t> expected_non_renderable_ordinals;
        constexpr std::array<std::uint32_t, 3U> kEmptyOrdinals{0U, 34U, 67U};
        for (std::uint32_t ordinal = 0U; ordinal < 68U; ++ordinal)
        {
            const bool is_empty = std::ranges::find(kEmptyOrdinals, ordinal) != kEmptyOrdinals.end();
            if (is_empty)
            {
                spatial.terrain_cells.push_back(omega::asset::SpatialMeshIR{});
                expected_non_renderable_ordinals.push_back(ordinal);
            }
            else
            {
                const float offset = static_cast<float>(ordinal) * 2.0F;
                spatial.terrain_cells.push_back(
                    MakeTriangleCell(offset, offset * 0.5F, static_cast<float>(ordinal % 5U)));
                expected_renderable_ordinals.push_back(ordinal);
            }
        }
        Check(expected_renderable_ordinals.size() == 65U &&
                  expected_non_renderable_ordinals.size() == 3U,
              "test fixture contains exactly 65 renderable and 3 empty source cells");

        auto model = omega::runtime::BuildCanonicalLevelViewerModel(spatial);
        Check(model.has_value(), "68-cell level builds a 2-page canonical viewer model");
        if (model)
        {
            const auto accounting0 = omega::runtime::DescribeCanonicalLevelViewer(*model);
            Check(accounting0.total_source_cells == 68U &&
                      accounting0.renderable_cells == 65U &&
                      accounting0.non_renderable_cells == 3U &&
                      accounting0.renderable_cells + accounting0.non_renderable_cells ==
                          accounting0.total_source_cells &&
                      accounting0.page_count == 2U &&
                      accounting0.active_page_index == 0U &&
                      accounting0.active_page_mesh_count == 63U &&
                      accounting0.framed_positions == 65U * 3U,
                  "68-cell level splits into 2 pages (63 + 2) with exact accounting and no truncation");

            // Verify sum of page meshes == renderable_cells and base camera applied to every page.
            std::uint64_t page_mesh_sum = 0U;
            std::vector<std::uint32_t> actual_renderable_ordinals;
            bool cameras_match = true;
            bool coordinates_verbatim = true;
            for (const auto& page : model->render_pages.pages)
            {
                page_mesh_sum += page.scene.render_meshes.size();
                cameras_match = cameras_match && (page.scene.camera == model->base_view.camera);
                for (const auto& mapping : page.mesh_mappings)
                {
                    actual_renderable_ordinals.push_back(mapping.source_cell_ordinal.value);
                    const auto& source_mesh =
                        spatial.terrain_cells[mapping.source_cell_ordinal.value];
                    const auto& page_mesh =
                        page.scene.render_meshes[mapping.render_mesh_index];
                    std::vector<std::uint32_t> expected_indices;
                    expected_indices.reserve(source_mesh.triangles.size() * 3U);
                    for (const auto& tri : source_mesh.triangles)
                    {
                        expected_indices.push_back(tri.vertex_indices[0]);
                        expected_indices.push_back(tri.vertex_indices[1]);
                        expected_indices.push_back(tri.vertex_indices[2]);
                    }
                    coordinates_verbatim = coordinates_verbatim &&
                                           page_mesh.positions == source_mesh.vertices &&
                                           page_mesh.triangle_indices == expected_indices;
                }
            }
            Check(page_mesh_sum == 65U &&
                      model->render_pages.pages[0].scene.render_meshes.size() == 63U &&
                      model->render_pages.pages[1].scene.render_meshes.size() == 2U,
                  "page mesh counts are 63 and 2 summing to all 65 renderable cells");
            Check(cameras_match, "base diagnostic view camera is applied to every page");
            Check(actual_renderable_ordinals == expected_renderable_ordinals,
                  "renderable SourceCellOrdinal values are preserved in exact source order across pages");
            Check(coordinates_verbatim,
                  "every page retains verbatim decoded coordinates and triangle indices");

            std::vector<std::uint32_t> actual_non_renderable_ordinals;
            for (const auto& ordinal : model->render_pages.non_renderable_source_cells)
                actual_non_renderable_ordinals.push_back(ordinal.value);
            Check(actual_non_renderable_ordinals == expected_non_renderable_ordinals,
                  "interleaved empty source cells retain exact non-renderable ordinals");

            // Page selection, stepping, wrapping, and out-of-range fail-closed.
            Check(!omega::runtime::SelectCanonicalLevelViewerPage(*model, 2U) &&
                      model->active_page_index == 0U,
                  "selecting out-of-range page index fails closed without mutating active page");
            Check(omega::runtime::SelectCanonicalLevelViewerPage(*model, 1U).has_value() &&
                      model->active_page_index == 1U,
                  "selecting page 1 succeeds");
            const auto accounting1 = omega::runtime::DescribeCanonicalLevelViewer(*model);
            Check(accounting1.active_page_index == 1U && accounting1.active_page_mesh_count == 2U,
                  "accounting updates active page index and mesh count after selecting page 1");

            auto step_wrap_forward = omega::runtime::StepCanonicalLevelViewerPage(*model, 1);
            Check(step_wrap_forward && *step_wrap_forward == 0U && model->active_page_index == 0U,
                  "stepping +1 from last page wraps to page 0");
            auto step_wrap_backward = omega::runtime::StepCanonicalLevelViewerPage(*model, -1);
            Check(step_wrap_backward && *step_wrap_backward == 1U && model->active_page_index == 1U,
                  "stepping -1 from page 0 wraps to last page");
            auto step_zero = omega::runtime::StepCanonicalLevelViewerPage(*model, 0);
            Check(step_zero && *step_zero == 1U && model->active_page_index == 1U,
                  "stepping 0 keeps active page unchanged");
            auto step_large_negative = omega::runtime::StepCanonicalLevelViewerPage(
                *model, std::numeric_limits<std::ptrdiff_t>::min());
            Check(step_large_negative.has_value() &&
                      model->active_page_index < model->render_pages.pages.size(),
                  "stepping by PTRDIFF_MIN wraps cleanly without signed overflow");

            // Active page scene reflects active page and composed camera.
            Check(omega::runtime::SelectCanonicalLevelViewerPage(*model, 1U).has_value(),
                  "re-selecting page 1 succeeds");
            auto page1_scene =
                omega::runtime::BuildActiveCanonicalLevelViewerPageScene(*model);
            Check(page1_scene && page1_scene->render_meshes.size() == 2U &&
                      page1_scene->camera == model->base_view.camera,
                  "active page scene for page 1 contains 2 meshes and the base camera at defaults");

            // Corrupted active page index fails closed.
            auto corrupted = *model;
            corrupted.active_page_index = 99U;
            Check(!omega::runtime::StepCanonicalLevelViewerPage(corrupted, 1) &&
                      corrupted.active_page_index == 99U,
                  "stepping with corrupted active page index fails closed");
            Check(!omega::runtime::BuildActiveCanonicalLevelViewerPageScene(corrupted),
                  "building active scene with corrupted active page index fails closed");
        }
    }

    // 4. Camera control stepping: wrapping, clamping, reset, raster toggle, and invalid rejections.
    {
        omega::runtime::CanonicalLevelViewerCameraControl control{};
        auto yaw_wrapped = omega::runtime::StepCanonicalLevelViewerCameraControl(
            control, {.yaw_delta_radians = 4.0F});
        Check(yaw_wrapped && yaw_wrapped->yaw_radians < 0.0F &&
                  yaw_wrapped->yaw_radians >= -3.1415927F,
              "yaw wraps into [-pi, pi] when stepping past +pi");

        auto yaw_wrapped_neg = omega::runtime::StepCanonicalLevelViewerCameraControl(
            control, {.yaw_delta_radians = -4.0F});
        Check(yaw_wrapped_neg && yaw_wrapped_neg->yaw_radians > 0.0F &&
                  yaw_wrapped_neg->yaw_radians <= 3.1415927F,
              "yaw wraps into [-pi, pi] when stepping past -pi");

        auto pitch_high = omega::runtime::StepCanonicalLevelViewerCameraControl(
            control, {.pitch_delta_radians = 10.0F});
        Check(pitch_high &&
                  pitch_high->pitch_radians == omega::runtime::kCanonicalLevelViewerMaximumPitchRadians,
              "pitch clamps at +1.3962634 rad");
        auto pitch_low = omega::runtime::StepCanonicalLevelViewerCameraControl(
            control, {.pitch_delta_radians = -10.0F});
        Check(pitch_low &&
                  pitch_low->pitch_radians == omega::runtime::kCanonicalLevelViewerMinimumPitchRadians,
              "pitch clamps at -1.3962634 rad");

        auto zoom_high = omega::runtime::StepCanonicalLevelViewerCameraControl(
            control, {.zoom_factor = 100.0F});
        Check(zoom_high && zoom_high->zoom == omega::runtime::kCanonicalLevelViewerMaximumZoom,
              "zoom clamps at 16.0");
        auto zoom_low = omega::runtime::StepCanonicalLevelViewerCameraControl(
            control, {.zoom_factor = 0.01F});
        Check(zoom_low && zoom_low->zoom == omega::runtime::kCanonicalLevelViewerMinimumZoom,
              "zoom clamps at 0.25");

        auto pan_clamped = omega::runtime::StepCanonicalLevelViewerCameraControl(
            control, {.pan_x_delta = 25.0F, .pan_y_delta = -25.0F});
        Check(pan_clamped &&
                  pan_clamped->pan_x == omega::runtime::kCanonicalLevelViewerMaximumPan &&
                  pan_clamped->pan_y == omega::runtime::kCanonicalLevelViewerMinimumPan,
              "pan_x and pan_y clamp to [-4.0, 4.0]");

        auto toggled_wire = omega::runtime::StepCanonicalLevelViewerCameraControl(
            *pan_clamped, {.toggle_raster_mode = true});
        Check(toggled_wire &&
                  toggled_wire->raster_mode == omega::runtime::RenderMeshRasterMode::Wireframe,
              "raster toggle switches Fill -> Wireframe");
        auto toggled_fill = omega::runtime::StepCanonicalLevelViewerCameraControl(
            *toggled_wire, {.toggle_raster_mode = true});
        Check(toggled_fill &&
                  toggled_fill->raster_mode == omega::runtime::RenderMeshRasterMode::Fill,
              "raster toggle switches Wireframe -> Fill");

        auto reset = omega::runtime::StepCanonicalLevelViewerCameraControl(
            *toggled_wire, {.yaw_delta_radians = 1.0F, .reset = true});
        Check(reset && *reset == omega::runtime::CanonicalLevelViewerCameraControl{},
              "reset restores default identity camera control");

        // Invalid rejections.
        const float quiet_nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        Check(!omega::runtime::StepCanonicalLevelViewerCameraControl(
                  control, {.yaw_delta_radians = quiet_nan}),
              "NaN yaw delta is rejected");
        Check(!omega::runtime::StepCanonicalLevelViewerCameraControl(
                  control, {.pitch_delta_radians = inf}),
              "infinite pitch delta is rejected");
        Check(!omega::runtime::StepCanonicalLevelViewerCameraControl(
                  control, {.zoom_factor = 0.0F}),
              "zero zoom factor is rejected");
        Check(!omega::runtime::StepCanonicalLevelViewerCameraControl(
                  control, {.zoom_factor = -1.0F}),
              "negative zoom factor is rejected");
        Check(!omega::runtime::StepCanonicalLevelViewerCameraControl(
                  control, {.zoom_factor = quiet_nan}),
              "NaN zoom factor is rejected");
        Check(!omega::runtime::StepCanonicalLevelViewerCameraControl(
                  control, {.pan_x_delta = inf}),
              "infinite pan_x delta is rejected");
        Check(!omega::runtime::StepCanonicalLevelViewerCameraControl(
                  control, {.pan_y_delta = quiet_nan}),
              "NaN pan_y delta is rejected");

        omega::runtime::CanonicalLevelViewerCameraControl bad_enum = control;
        bad_enum.raster_mode = static_cast<omega::runtime::RenderMeshRasterMode>(99U);
        Check(!omega::runtime::StepCanonicalLevelViewerCameraControl(bad_enum, {}),
              "invalid raster mode enum is rejected");
        omega::runtime::CanonicalLevelViewerCameraControl bad_zoom = control;
        bad_zoom.zoom = 0.0F;
        Check(!omega::runtime::StepCanonicalLevelViewerCameraControl(bad_zoom, {}),
              "non-positive current zoom is rejected");
    }

    // 5. Camera composition: identity returns verbatim base_view.camera; extreme orbit/zoom/pan
    //    keeps all framed vertices strictly inside Direct3D [0.1, 0.9] depth range.
    {
        omega::asset::LevelSpatialIR box_level;
        // Full 3D bounding box spanning [-100, 100] x [-100, 100] x [-50, 50]
        // so corners hit the exact worst-case base clip corners (+-0.8, +-0.8, 0.1/0.9).
        box_level.terrain_cells.push_back(omega::asset::SpatialMeshIR{
            .vertices = {
                {.x = -100.0F, .y = -100.0F, .z = -50.0F},
                {.x = 100.0F, .y = -100.0F, .z = -50.0F},
                {.x = 100.0F, .y = 100.0F, .z = -50.0F},
                {.x = -100.0F, .y = 100.0F, .z = -50.0F},
                {.x = -100.0F, .y = -100.0F, .z = 50.0F},
                {.x = 100.0F, .y = -100.0F, .z = 50.0F},
                {.x = 100.0F, .y = 100.0F, .z = 50.0F},
                {.x = -100.0F, .y = 100.0F, .z = 50.0F},
            },
            .triangles = {
                {.vertex_indices = {0U, 1U, 2U}},
                {.vertex_indices = {0U, 2U, 3U}},
                {.vertex_indices = {4U, 5U, 6U}},
                {.vertex_indices = {4U, 6U, 7U}},
            },
        });
        auto model = omega::runtime::BuildCanonicalLevelViewerModel(box_level);
        Check(model.has_value(), "3D corner box level builds a canonical viewer model");
        if (model)
        {
            // Identity defaults return base_view.camera verbatim (both Fill and Wireframe).
            auto id_fill = omega::runtime::ComposeCanonicalLevelViewerCamera(
                model->base_view, omega::runtime::CanonicalLevelViewerCameraControl{});
            Check(id_fill && *id_fill == model->base_view.camera,
                  "identity camera control returns base_view.camera verbatim");
            omega::runtime::CanonicalLevelViewerCameraControl id_wire_ctrl{};
            id_wire_ctrl.raster_mode = omega::runtime::RenderMeshRasterMode::Wireframe;
            auto id_wire = omega::runtime::ComposeCanonicalLevelViewerCamera(
                model->base_view, id_wire_ctrl);
            Check(id_wire && *id_wire == model->base_view.camera,
                  "identity camera control with wireframe raster returns base_view.camera verbatim");

            // Sweep extreme angles including +-pi yaw, +-max pitch, diagonal corner alignment,
            // min/max zoom, and min/max pan.
            constexpr std::array<float, 9U> kYaws{
                -3.1415926F, -2.3561945F, -1.5707963F, -0.7853982F, 0.0F,
                0.7853982F, 1.5707963F, 2.3561945F, 3.1415926F,
            };
            constexpr std::array<float, 7U> kPitches{
                omega::runtime::kCanonicalLevelViewerMinimumPitchRadians,
                -0.7297277F, -0.5F, 0.0F, 0.5F, 0.7297277F,
                omega::runtime::kCanonicalLevelViewerMaximumPitchRadians,
            };
            constexpr std::array<float, 3U> kZooms{0.25F, 1.0F, 16.0F};
            constexpr std::array<float, 3U> kPans{-4.0F, 0.0F, 4.0F};

            bool all_composed_valid = true;
            bool all_depths_in_range = true;
            float observed_min_z = 1.0F;
            float observed_max_z = 0.0F;
            for (const float yaw : kYaws)
            {
                for (const float pitch : kPitches)
                {
                    for (const float zoom : kZooms)
                    {
                        for (const float pan : kPans)
                        {
                            const omega::runtime::CanonicalLevelViewerCameraControl ctrl{
                                .yaw_radians = yaw,
                                .pitch_radians = pitch,
                                .zoom = zoom,
                                .pan_x = pan,
                                .pan_y = -pan,
                                .raster_mode = omega::runtime::RenderMeshRasterMode::Fill,
                            };
                            auto cam = omega::runtime::ComposeCanonicalLevelViewerCamera(
                                model->base_view, ctrl);
                            if (!cam)
                            {
                                all_composed_valid = false;
                                continue;
                            }
                            auto obj_to_clip = omega::runtime::ComposeObjectToClip(
                                *cam, omega::asset::kIdentityMatrix4x4IR);
                            if (!obj_to_clip)
                            {
                                all_composed_valid = false;
                                continue;
                            }
                            for (const auto& vertex : box_level.terrain_cells[0].vertices)
                            {
                                const auto clip = MultiplyMatrixPoint(*obj_to_clip, vertex);
                                if (!std::isfinite(clip[0]) || !std::isfinite(clip[1]) ||
                                    !std::isfinite(clip[2]) || !NearlyEqual(clip[3], 1.0F))
                                {
                                    all_composed_valid = false;
                                    continue;
                                }
                                observed_min_z = std::min(observed_min_z, clip[2]);
                                observed_max_z = std::max(observed_max_z, clip[2]);
                                // Allow tiny float32 rounding epsilon around exact [0.1, 0.9]
                                // boundary; strictly inside Direct3D [0, 1] with wide margin.
                                if (clip[2] < 0.1F - 1.0e-4F || clip[2] > 0.9F + 1.0e-4F)
                                    all_depths_in_range = false;
                            }
                        }
                    }
                }
            }
            Check(all_composed_valid,
                  "every yaw/pitch/zoom/pan combination produces finite object-to-clip matrices");
            Check(all_depths_in_range && observed_min_z >= 0.0999F && observed_max_z <= 0.9001F,
                  "all 8 extreme box corners remain within Direct3D [0.1, 0.9] depth across all angles");

            // Reject non-finite base camera and out-of-range control directly passed to composer.
            auto bad_base = model->base_view;
            bad_base.camera.view_to_clip.row_major[0] = std::numeric_limits<float>::quiet_NaN();
            Check(!omega::runtime::ComposeCanonicalLevelViewerCamera(bad_base, {}),
                  "non-finite base camera is rejected");

            omega::runtime::CanonicalLevelViewerCameraControl out_of_range_pitch{};
            out_of_range_pitch.pitch_radians = 2.0F;
            Check(!omega::runtime::ComposeCanonicalLevelViewerCamera(
                      model->base_view, out_of_range_pitch),
                  "out-of-range pitch control is rejected by camera composer");

            omega::runtime::CanonicalLevelViewerCameraControl out_of_range_zoom{};
            out_of_range_zoom.zoom = 32.0F;
            Check(!omega::runtime::ComposeCanonicalLevelViewerCamera(
                      model->base_view, out_of_range_zoom),
                  "out-of-range zoom control is rejected by camera composer");
        }
    }

    // 6. Tighten-only limit rejections and non-finite / bad-index spatial rejections.
    {
        omega::asset::LevelSpatialIR single;
        single.terrain_cells.push_back(MakeTriangleCell(0.0F, 0.0F, 0.0F));

        omega::runtime::CanonicalLevelViewerLimits zero_per_page;
        zero_per_page.maximum_meshes_per_page = 0U;
        Check(!omega::runtime::BuildCanonicalLevelViewerModel(single, zero_per_page),
              "zero maximum_meshes_per_page is rejected");

        omega::runtime::CanonicalLevelViewerLimits widened_per_page;
        widened_per_page.maximum_meshes_per_page = 64U;
        Check(!omega::runtime::BuildCanonicalLevelViewerModel(single, widened_per_page),
              "maximum_meshes_per_page > 63 is rejected as limit widening");

        omega::runtime::CanonicalLevelViewerLimits widened_cells;
        widened_cells.maximum_source_cells = 4097U;
        Check(!omega::runtime::BuildCanonicalLevelViewerModel(single, widened_cells),
              "widening maximum_source_cells above default safety maximum is rejected");

        omega::runtime::CanonicalLevelViewerLimits widened_pages;
        widened_pages.maximum_pages = 4097U;
        Check(!omega::runtime::BuildCanonicalLevelViewerModel(single, widened_pages),
              "widening maximum_pages above default safety maximum is rejected");

        omega::runtime::CanonicalLevelViewerLimits tightened_ok;
        tightened_ok.maximum_meshes_per_page = 1U;
        auto single_tight =
            omega::runtime::BuildCanonicalLevelViewerModel(single, tightened_ok);
        Check(single_tight && single_tight->render_pages.pages.size() == 1U,
              "tightened valid limits succeed");

        omega::asset::LevelSpatialIR non_finite;
        non_finite.terrain_cells.push_back(omega::asset::SpatialMeshIR{
            .vertices = {
                {.x = std::numeric_limits<float>::quiet_NaN(), .y = 0.0F, .z = 0.0F},
                {.x = 1.0F, .y = 0.0F, .z = 0.0F},
                {.x = 0.0F, .y = 1.0F, .z = 0.0F},
            },
            .triangles = {
                {.vertex_indices = {0U, 1U, 2U}},
            },
        });
        Check(!omega::runtime::BuildCanonicalLevelViewerModel(non_finite),
              "non-finite coordinates are rejected");

        omega::asset::LevelSpatialIR bad_index;
        bad_index.terrain_cells.push_back(omega::asset::SpatialMeshIR{
            .vertices = {
                {.x = 0.0F, .y = 0.0F, .z = 0.0F},
                {.x = 1.0F, .y = 0.0F, .z = 0.0F},
                {.x = 0.0F, .y = 1.0F, .z = 0.0F},
            },
            .triangles = {
                {.vertex_indices = {0U, 1U, 3U}},
            },
        });
        Check(!omega::runtime::BuildCanonicalLevelViewerModel(bad_index),
              "out-of-range triangle indices are rejected");
    }

    return failures == 0 ? 0 : 1;
}
