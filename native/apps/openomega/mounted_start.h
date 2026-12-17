#pragma once

#include "omega/gameplay/spatial_bvh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

namespace omega::app
{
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
    constexpr Point up{0.0F, 0.0F, 1.0F};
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

    const auto distance = [](const Point& a, const Point& b) {
        return std::hypot(static_cast<double>(a.x) - b.x,
            static_cast<double>(a.y) - b.y, static_cast<double>(a.z) - b.z);
    };
    std::optional<Point> best;
    double best_score = -1.0;
    for (std::size_t i = 0U; i < std::min<std::size_t>(nodes.size(), 2048U); ++i)
    {
        const auto& node = nodes[i].position;
        if (!finite(node) || distance(node, original) > 64.0 * radius)
            continue;
        const auto hit = bvh.Raycast({node.x, node.y, node.z + radius}, down, 3.0F * radius);
        if (!hit || hit->normal.z < walkable_dot)
            continue;
        const float floor_z = node.z + radius - hit->distance;
        const Point center{node.x, node.y, floor_z + radius + 0.05F};
        if (!finite(center) || std::abs(floor_z - node.z) > 1.5F * radius ||
            bvh.Raycast({node.x, node.y, floor_z + 0.1F}, up, 2.5F * radius))
            continue;
        // The default look direction is +Y. Require clear space to take
        // several steps as well as a usable space for the trailing camera.
        if (!supported(center, 0.0F, 3.0F * radius) ||
            bvh.Raycast(center, {0, 1, 0}, 4.0F * radius) ||
            bvh.Raycast({center.x, center.y, center.z + radius * 0.5F},
                {0, -0.894427F, 0.447214F}, 4.0F * radius))
            continue;
        bool crowded = false;
        for (std::size_t j = 0U; j < std::min<std::size_t>(actors.size(), 128U); ++j)
        {
            const auto& actor = actors[j].position;
            if (finite(actor) && distance(actor, center) < 6.0 * radius)
            {
                crowded = true;
                break;
            }
        }
        if (crowded)
            continue;
        const auto alternative = coverage(center);
        if (alternative.floor < 14U || alternative.scenery <= 8U)
            continue;
        // Prefer complete support, then nearby candidates with enough
        // surrounding structure. Stable source order resolves equal scores.
        const double score = 64.0 * alternative.floor + alternative.scenery -
            distance(center, original) / radius;
        if (score > best_score)
        {
            best_score = score;
            best = center;
        }
    }
    return best;
}
} // namespace omega::app
