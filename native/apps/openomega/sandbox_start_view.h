#pragma once

#include "omega/gameplay/npc_ai.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace omega::app
{
// [initialization only, reentrant] The published visual meshes can contain
// walls absent from the collision BVH. Test the two short sight lines against
// the borrowed, world-space triangle batches already validated for upload.
// No retained copy or per-frame work. Each of at most eight camera poses
// scans the bounded batches at most once.
template <class BatchRange, class CameraAtYaw, class CanWalk>
[[nodiscard]] float ChooseSandboxStartYaw(const float original_yaw,
    const asset::Float3IR& player, const float min_distance,
    const BatchRange& batches, CameraAtYaw camera_at_yaw, CanWalk can_walk)
{
    constexpr float turn = std::numbers::pi_v<float> / 4.0F;
    constexpr std::array<int, 8U> offsets{0, 1, -1, 2, -2, 3, -3, 4};
    for (const int offset : offsets)
    {
        const float yaw = original_yaw + static_cast<float>(offset) * turn;
        if (!can_walk(yaw))
            continue;
        const auto rig = camera_at_yaw(yaw);
        const auto& eye = rig.eye;
        const auto& target = rig.target;
        if (offset != 0 && !(std::hypot(eye.x - target.x, eye.y - target.y,
                                eye.z - target.z) >= min_distance))
            continue;

        const asset::Float3IR lo{std::min({eye.x, target.x, player.x}),
            std::min({eye.y, target.y, player.y}), std::min({eye.z, target.z, player.z})};
        const asset::Float3IR hi{std::max({eye.x, target.x, player.x}),
            std::max({eye.y, target.y, player.y}), std::max({eye.z, target.z, player.z})};
        bool target_blocked = false;
        bool body_blocked = false;
        for (const auto& batch : batches)
        {
            const auto& points = batch.positions;
            const auto& indices = batch.indices;
            if (indices.size() % 3U != 0U)
                return original_yaw;
            for (std::size_t i = 0U; i < indices.size(); i += 3U)
            {
                const auto ia = indices[i];
                const auto ib = indices[i + 1U];
                const auto ic = indices[i + 2U];
                if (ia >= points.size() || ib >= points.size() || ic >= points.size())
                    return original_yaw;
                const auto& a = points[ia];
                const auto& b = points[ib];
                const auto& c = points[ic];
                if ((a.x < lo.x && b.x < lo.x && c.x < lo.x) ||
                    (a.x > hi.x && b.x > hi.x && c.x > hi.x) ||
                    (a.y < lo.y && b.y < lo.y && c.y < lo.y) ||
                    (a.y > hi.y && b.y > hi.y && c.y > hi.y) ||
                    (a.z < lo.z && b.z < lo.z && c.z < lo.z) ||
                    (a.z > hi.z && b.z > hi.z && c.z > hi.z))
                    continue;
                const gameplay::CollisionTriangle face{a, b, c};
                target_blocked = target_blocked ||
                    gameplay::SegmentIntersectsTriangle(eye, target, face);
                body_blocked = body_blocked ||
                    gameplay::SegmentIntersectsTriangle(eye, player, face);
                if (body_blocked && target_blocked)
                    break;
            }
            if (body_blocked && target_blocked)
                break;
        }
        // Keep a partly clear initial view. Require both rays to be clear
        // before accepting a replacement.
        if (offset == 0 && (!body_blocked || !target_blocked))
            return original_yaw;
        if (!body_blocked && !target_blocked)
            return yaw;
    }
    return original_yaw;
}

template <class BatchRange, class CameraAtYaw>
[[nodiscard]] float ChooseSandboxStartYaw(const float original_yaw,
    const asset::Float3IR& player, const float min_distance,
    const BatchRange& batches, CameraAtYaw camera_at_yaw)
{
    return ChooseSandboxStartYaw(original_yaw, player, min_distance, batches,
        camera_at_yaw, [](float) noexcept { return true; });
}
} // namespace omega::app
