#pragma once

#include "omega/runtime/free_fly_camera.h"
#include "omega/runtime/scene_transform.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>

namespace omega::app
{
// Pure value math for the non-sandbox mounted-level scene. It frames a finite axis-aligned
// bound with one fixed three-quarter view and asserts nothing about any retail camera,
// framing, field of view or control scheme. No allocation, no state, no platform types.
// World space is +Z up, matching the mounted level geometry the 3D sandbox shows.
struct LevelSceneBounds
{
    asset::Float3IR min{};
    asset::Float3IR max{};
    bool valid = false;

    // Grows the bound over every point. A non-finite point is rejected and leaves the
    // bound untouched. Returns false if any point was rejected.
    bool Include(const std::span<const asset::Float3IR> points) noexcept
    {
        bool all_finite = true;
        for (const asset::Float3IR& point : points)
        {
            if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
            {
                all_finite = false;
                continue;
            }
            if (!valid)
            {
                min = max = point;
                valid = true;
                continue;
            }
            min = {std::min(min.x, point.x), std::min(min.y, point.y), std::min(min.z, point.z)};
            max = {std::max(max.x, point.x), std::max(max.y, point.y), std::max(max.z, point.z)};
        }
        return all_finite;
    }
};

inline constexpr float kLevelSceneAspectRatio = 640.0F / 448.0F;
inline constexpr float kLevelSceneVerticalFov = 1.0471976F; // 60 degrees

// [any thread; reentrant] A camera that keeps the whole bound in view. nullopt when the
// bound is empty or non-finite, the orbit/zoom inputs are non-finite or non-positive, or any
// resulting matrix would not be finite. A degenerate (single point or flat) bound is framed
// as a unit-radius sphere so the result stays valid.
[[nodiscard]] inline std::optional<asset::SceneCameraIR> FrameLevelSceneCamera(
    const LevelSceneBounds& bounds, const float aspect_ratio = kLevelSceneAspectRatio,
    const float orbit_yaw_radians = 0.0F, const float distance_scale = 1.0F) noexcept
{
    if (!bounds.valid ||
        !std::isfinite(bounds.min.x) || !std::isfinite(bounds.min.y) || !std::isfinite(bounds.min.z) ||
        !std::isfinite(bounds.max.x) || !std::isfinite(bounds.max.y) || !std::isfinite(bounds.max.z) ||
        bounds.min.x > bounds.max.x || bounds.min.y > bounds.max.y || bounds.min.z > bounds.max.z ||
        !std::isfinite(aspect_ratio) || !(aspect_ratio > 0.0F) ||
        !std::isfinite(orbit_yaw_radians) || !std::isfinite(distance_scale) ||
        !(distance_scale > 0.0F))
    {
        return std::nullopt;
    }
    const double center_x = 0.5 * (static_cast<double>(bounds.min.x) + bounds.max.x);
    const double center_y = 0.5 * (static_cast<double>(bounds.min.y) + bounds.max.y);
    const double center_z = 0.5 * (static_cast<double>(bounds.min.z) + bounds.max.z);
    const double extent_x = static_cast<double>(bounds.max.x) - bounds.min.x;
    const double extent_y = static_cast<double>(bounds.max.y) - bounds.min.y;
    const double extent_z = static_cast<double>(bounds.max.z) - bounds.min.z;
    double radius = 0.5 * std::sqrt(extent_x * extent_x + extent_y * extent_y + extent_z * extent_z);
    if (!std::isfinite(radius) || radius < 1.0e-3)
        radius = 1.0;

    // The nearest the sphere's edge may come to the eye is 1.1 radii of margin beyond the
    // distance at which the sphere just fills the vertical field of view.
    const double base_distance =
        1.15 * radius / std::sin(0.5 * static_cast<double>(kLevelSceneVerticalFov));
    const double distance = base_distance * static_cast<double>(distance_scale);
    if (!std::isfinite(distance) || !(distance > 0.0))
        return std::nullopt;
    // At yaw == 0 the eye sits behind (-Y) and above (+Z) the center; non-zero yaw orbits
    // horizontally around world +Z.
    constexpr double kHorizontal = 0.75;
    constexpr double kUp = 0.65;
    const double norm = std::sqrt(kHorizontal * kHorizontal + kUp * kUp);
    const double horiz = distance * kHorizontal / norm;
    const double yaw = static_cast<double>(orbit_yaw_radians);
    const asset::Float3IR eye{
        .x = static_cast<float>(center_x + horiz * std::sin(yaw)),
        .y = static_cast<float>(center_y - horiz * std::cos(yaw)),
        .z = static_cast<float>(center_z + distance * kUp / norm),
    };
    const asset::Float3IR target{
        .x = static_cast<float>(center_x),
        .y = static_cast<float>(center_y),
        .z = static_cast<float>(center_z),
    };
    const double near_plane = std::max(distance - 1.1 * radius, 0.01 * radius);
    const double far_plane = std::max(distance + 1.1 * radius, near_plane + radius);
    const auto view = runtime::LookAtViewMatrix(
        eye, target, asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F});
    const auto projection = runtime::PerspectiveProjection(kLevelSceneVerticalFov, aspect_ratio,
        static_cast<float>(near_plane), static_cast<float>(far_plane));
    if (!view || !projection)
        return std::nullopt;
    return asset::SceneCameraIR{.world_to_view = *view, .view_to_clip = *projection};
}
} // namespace omega::app
