#pragma once

#include "omega/gameplay/npc_ai.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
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

// [initialization only] Advance a copy at 60 Hz. Reject any unsupported
// step, even between distance checks. Each quarter-second sample must
// retain at least 90 percent of the expected cumulative forward distance.
// A replacement must still be moving forward in the final interval, so a
// long approach cannot hide a late collision. Keep a working original view
// even if it slows near the end. The borrowed step callback may decline if
// its collision budget is spent.
template <class Advance>
[[nodiscard]] bool HasSupportedStartWalk(gameplay::CharacterState trial,
    const asset::Float3IR& forward, const float step_length, Advance advance,
    const bool replacement = false)
{
    if (!trial.grounded || !std::isfinite(step_length) || !(step_length > 0.0F))
        return false;
    const auto start = trial.position;
    float previous = 0.0F;
    for (int i = 1; i <= 120; ++i)
    {
        if (!advance(trial) || !trial.grounded || !std::isfinite(trial.position.x) ||
            !std::isfinite(trial.position.y) || !std::isfinite(trial.position.z))
            return false;
        if (i % 15 != 0)
            continue;
        const float progress = (trial.position.x - start.x) * forward.x +
            (trial.position.y - start.y) * forward.y;
        if (!std::isfinite(progress) ||
            !(progress >= 0.9F * step_length * static_cast<float>(i)))
            return false;
        if (replacement && i == 120 && progress - previous < 0.9F * step_length * 15.0F)
            return false;
        previous = progress;
    }
    return true;
}

// [initialization only, reentrant] Test the settled view first. When a
// longer walk would run into an obstacle or leave the floor, prefer the
// smallest turn with room behind the player. A closer but still usable
// camera is a fallback only when there is no longer arm. Try the midpoints
// only if every coarse direction failed. At most 48 walks and 47 sight
// checks share the caller's existing collision budget.
template <class CanWalk, class ClearArm>
[[nodiscard]] float ChooseSupportedWalkYaw(const float settled_yaw,
    const float preferred_arm, const float minimum_arm, CanWalk can_walk, ClearArm clear_arm)
{
    if (!std::isfinite(settled_yaw) || !std::isfinite(preferred_arm) ||
        !std::isfinite(minimum_arm) || minimum_arm <= 0.0F || preferred_arm < minimum_arm ||
        can_walk(settled_yaw))
        return settled_yaw;

    constexpr float pi = std::numbers::pi_v<float>;
    constexpr float half_step = pi / 24.0F;
    for (const int first : {2, 1})
    {
        // Even steps give +/-15, +/-30, ... then a single half-turn.
        // Odd steps fill the gaps in the same nearest-first order.
        float fallback = settled_yaw;
        bool have_fallback = false;
        for (int step = first; step <= 24; step += 2)
        {
            for (const int offset : {step, -step})
            {
                if (offset == -24)
                    break;
                const float yaw = std::remainder(settled_yaw +
                    static_cast<float>(offset) * half_step, 2.0F * pi);
                const float arm = clear_arm(yaw);
                if (!std::isfinite(arm) || arm < minimum_arm ||
                    (have_fallback && arm < preferred_arm) || !can_walk(yaw))
                    continue;
                if (arm >= preferred_arm)
                    return yaw;
                fallback = yaw;
                have_fallback = true;
            }
        }
        if (have_fallback)
            return fallback;
    }
    return settled_yaw;
}
} // namespace omega::app
