#pragma once

#include "omega/gameplay/spatial_bvh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

namespace omega::app
{
namespace mounted_start_detail
{
// Callers bound the search radius and reject nonfinite hints first.
[[nodiscard]] inline std::optional<asset::Float3IR> FloorCenter(
    const gameplay::SpatialBvh& bvh, const asset::Float3IR& node,
    const float radius, const float walkable_dot) noexcept
{
    const auto hit = bvh.Raycast({node.x, node.y, node.z + radius},
        {0, 0, -1}, 3.0F * radius);
    if (!hit || hit->normal.z < walkable_dot)
        return std::nullopt;
    const float floor_z = node.z + radius - hit->distance;
    const float center_z = floor_z + radius + 0.05F;
    if (!std::isfinite(center_z) || std::abs(floor_z - node.z) > 1.5F * radius ||
        bvh.Raycast({node.x, node.y, floor_z + 0.1F}, {0, 0, 1}, 2.5F * radius))
        return std::nullopt;
    return asset::Float3IR{node.x, node.y, center_z};
}

[[nodiscard]] inline double Distance(const asset::Float3IR& a, const asset::Float3IR& b) noexcept
{
    return std::hypot(static_cast<double>(a.x) - b.x,
        static_cast<double>(a.y) - b.y, static_cast<double>(a.z) - b.z);
}

template<class Actors>
[[nodiscard]] bool Crowded(const asset::Float3IR& center, const Actors& actors,
    const float radius) noexcept
{
    for (std::size_t j = 0U; j < std::min<std::size_t>(actors.size(), 128U); ++j)
        if (Distance(actors[j].position, center) < 6.0 * radius)
            return true;
    return false;
}
} // namespace mounted_start_detail

// Automatic mounted viewer starts only. Candidate positions are hints, never
// authoritative player spawns. The caller retains the original on any miss.
// [level initialization, reentrant] Immutable borrowed collision and position
// ranges. No allocations or retained data. Never called from a simulation tick.
template<class Nodes, class Actors>
[[nodiscard]] std::optional<asset::Float3IR> FindSupportedMountedStart(
    const gameplay::SpatialBvh& bvh, const asset::Float3IR& original,
    const Nodes& nodes, const Actors& actors, const float radius,
    const float walkable_dot) noexcept
{
    using Point = asset::Float3IR;
    const auto finite = [](const Point& p) {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    };
    if (bvh.empty() || !finite(original) || nodes.empty() ||
        !(radius > 0.0F && radius <= 100.0F) ||
        !(walkable_dot > 0.0F && walkable_dot <= 1.0F))
        return std::nullopt;

    constexpr Point down{0.0F, 0.0F, -1.0F};
    constexpr std::array<Point, 16U> ring{{
        {1, 0, 0}, {0.92388F, 0.382683F, 0}, {0.707107F, 0.707107F, 0}, {0.382683F, 0.92388F, 0},
        {0, 1, 0}, {-0.382683F, 0.92388F, 0}, {-0.707107F, 0.707107F, 0}, {-0.92388F, 0.382683F, 0},
        {-1, 0, 0}, {-0.92388F, -0.382683F, 0}, {-0.707107F, -0.707107F, 0}, {-0.382683F, -0.92388F, 0},
        {0, -1, 0}, {0.382683F, -0.92388F, 0}, {0.707107F, -0.707107F, 0}, {0.92388F, -0.382683F, 0},
    }};
    const auto supported = [&](const Point& p, float dx, float dy) {
        const auto hit = bvh.Raycast({p.x + dx, p.y + dy, p.z + radius},
            down, 2.5F * radius);
        return hit && hit->normal.z >= walkable_dot && hit->distance >= radius;
    };
    struct Coverage { unsigned floor{}, scenery{}; };
    const auto coverage = [&](const Point& p) {
        Coverage sample;
        for (const auto& dir : ring)
        {
            if (supported(p, dir.x * 2.0F * radius, dir.y * 2.0F * radius))
                ++sample.floor;
            if (bvh.Raycast({p.x, p.y, p.z + 0.25F * radius}, dir, 50.0F * radius))
                ++sample.scenery;
        }
        return sample;
    };
    const auto initial = coverage(original);
    // Preserve broad floors with nearby level structure. A center ray alone
    // can select a narrow ledge or the top of an isolated roof.
    if (initial.floor >= 12U && initial.scenery > 8U)
        return std::nullopt;

    using mounted_start_detail::Distance;
    std::optional<Point> best;
    double best_score = -1.0;
    for (std::size_t i = 0U; i < std::min<std::size_t>(nodes.size(), 2048U); ++i)
    {
        const auto& node = nodes[i].position;
        if (!finite(node) || Distance(node, original) > 64.0 * radius)
            continue;
        const auto point = mounted_start_detail::FloorCenter(bvh, node, radius, walkable_dot);
        if (!point)
            continue;
        const Point center = *point;
        // The default look direction is +Y. Require clear space to take
        // several steps as well as a usable space for the trailing camera.
        if (!supported(center, 0.0F, 3.0F * radius) ||
            bvh.Raycast(center, {0, 1, 0}, 4.0F * radius) ||
            bvh.Raycast({center.x, center.y, center.z + radius * 0.5F},
                {0, -0.894427F, 0.447214F}, 4.0F * radius))
            continue;
        if (mounted_start_detail::Crowded(center, actors, radius))
            continue;
        const auto alternative = coverage(center);
        if (alternative.floor < 14U || alternative.scenery <= 8U)
            continue;
        // Prefer complete support, then nearby candidates with enough
        // surrounding structure. Stable source order resolves equal scores.
        const double score = 64.0 * alternative.floor + alternative.scenery -
            Distance(center, original) / radius;
        if (score > best_score)
        {
            best_score = score;
            best = center;
        }
    }
    return best;
}

// [initialization only] The original position has no supported route.
// Consider only a distinct lower floor nearby. Try at most eight centers
// in distance order, retaining source order for ties. All inputs borrowed.
template<class Nodes, class Actors, class TryCenter>
[[nodiscard]] bool TryLowerMountedStart(const gameplay::SpatialBvh& bvh,
    const asset::Float3IR& original, const Nodes& nodes, const Actors& actors,
    const float radius, const float walkable_dot, TryCenter try_center)
{
    using mounted_start_detail::Distance;
    if (bvh.empty() || !(radius > 0.0F && radius <= 100.0F) ||
        !(walkable_dot > 0.0F && walkable_dot <= 1.0F))
        return false;
    struct Candidate { asset::Float3IR center; double distance; };
    std::array<Candidate, 8U> nearest{};
    std::size_t count = 0U;
    for (std::size_t i = 0U; i < std::min<std::size_t>(nodes.size(), 2048U); ++i)
    {
        const auto& node = nodes[i].position;
        if (!(Distance(node, original) <= 32.0 * radius))
            continue;
        const auto point = mounted_start_detail::FloorCenter(bvh, node, radius, walkable_dot);
        if (!point || !(original.z - point->z >= 4.0F * radius))
            continue;
        const double distance = Distance(*point, original);
        if (distance > 32.0 * radius || mounted_start_detail::Crowded(*point, actors, radius))
            continue;
        std::size_t at = 0U;
        while (at < count && nearest[at].distance <= distance)
            ++at;
        if (at == nearest.size())
            continue;
        count = std::min(count + 1U, nearest.size());
        for (std::size_t j = count - 1U; j > at; --j)
            nearest[j] = nearest[j - 1U];
        nearest[at] = {*point, distance};
    }
    for (std::size_t i = 0U; i < count; ++i)
        if (try_center(nearest[i].center))
            return true;
    return false;
}
} // namespace omega::app
