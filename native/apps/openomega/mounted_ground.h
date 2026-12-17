#pragma once

#include "omega/gameplay/spatial_bvh.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace omega::app
{
// [simulation thread, reentrant] A Z-up mounted walk can outrun gravity
// downhill for several frames. Only follow a shallow surface directly below
// the moving body, and only from an existing ground contact. No heap work.
[[nodiscard]] inline gameplay::CharacterState KeepMountedGroundContact(
    const gameplay::SpatialBvh& bvh, const gameplay::CharacterState& before,
    const gameplay::CharacterState& stepped, const gameplay::CharacterInput& input,
    const gameplay::CharacterControllerParams& params,
    const std::span<const gameplay::CollisionTriangle> nearby) noexcept
{
    if (!before.grounded || stepped.grounded || input.jump_requested ||
        !(stepped.velocity.z <= 0.0F) || !(before.velocity.z <= 0.0F) ||
        !(stepped.position.z <= before.position.z) ||
        !(params.radius > 0.0F) || !std::isfinite(params.radius) ||
        params.up != asset::Float3IR{0.0F, 0.0F, 1.0F} ||
        !std::isfinite(input.move.x) || !std::isfinite(input.move.y) ||
        (input.move.x == 0.0F && input.move.y == 0.0F) || nearby.empty())
        return stepped;
    const float travel = std::hypot(stepped.position.x - before.position.x,
        stepped.position.y - before.position.y);
    if (!std::isfinite(travel) || travel <= 0.0F)
        return stepped;
    const float drop = std::min(params.radius * 0.075F, travel * 0.30F);
    if (before.position.z - stepped.position.z > drop)
        return stepped;

    // Reject cliff edges even if the side of the sphere is near the old
    // floor. The ray is only a guard: validate the actual sphere against the
    // nearby triangles so sloped faces and their shared edges remain solid.
    constexpr float min_normal = 0.90F;
    const auto floor = bvh.Raycast(stepped.position, {0.0F, 0.0F, -1.0F},
        params.radius / min_normal + drop);
    if (!floor || !(floor->normal.z >= std::max(min_normal, params.walkable_normal_dot)))
        return stepped;

    // Zero-time queries on copies never advance input, gravity or the live
    // simulation. Resolve only the first downward contact, with a bounded
    // search across at most 7.5% of the radius.
    const auto probe = [&](const float amount) {
        auto trial = stepped;
        trial.position.z -= amount;
        return gameplay::StepCharacter(trial, {}, params, nearby, 0.0F);
    };
    auto contact = probe(drop);
    if (!contact.grounded)
        return stepped;
    float low = 0.0F;
    float high = drop;
    for (int iteration = 0; iteration < 12; ++iteration)
    {
        const float mid = low + (high - low) * 0.5F;
        const auto candidate = probe(mid);
        if (candidate.grounded)
        {
            contact = candidate;
            high = mid;
        }
        else
            low = mid;
    }
    if (contact.position.x != stepped.position.x || contact.position.y != stepped.position.y ||
        !(contact.position.z <= stepped.position.z && contact.position.z >= stepped.position.z - drop))
        return stepped;
    contact.velocity = stepped.velocity;
    contact.velocity.z = 0.0F;
    return contact;
}
} // namespace omega::app
