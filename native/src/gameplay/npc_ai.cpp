#include "omega/gameplay/npc_ai.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>

namespace omega::gameplay
{
namespace
{
[[nodiscard]] asset::Float3IR Sub(
    const asset::Float3IR& a, const asset::Float3IR& b) noexcept
{
    return asset::Float3IR{.x = a.x - b.x, .y = a.y - b.y, .z = a.z - b.z};
}

[[nodiscard]] asset::Float3IR Add(
    const asset::Float3IR& a, const asset::Float3IR& b) noexcept
{
    return asset::Float3IR{.x = a.x + b.x, .y = a.y + b.y, .z = a.z + b.z};
}

[[nodiscard]] float Dot(
    const asset::Float3IR& a, const asset::Float3IR& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] asset::Float3IR Cross(
    const asset::Float3IR& a, const asset::Float3IR& b) noexcept
{
    return asset::Float3IR{
        .x = a.y * b.z - a.z * b.y,
        .y = a.z * b.x - a.x * b.z,
        .z = a.x * b.y - a.y * b.x,
    };
}

[[nodiscard]] bool Finite(const asset::Float3IR& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
} // namespace

bool SegmentIntersectsTriangle(const asset::Float3IR& a, const asset::Float3IR& b,
    const CollisionTriangle& t) noexcept
{
    if (!Finite(a) || !Finite(b) || !Finite(t.a) || !Finite(t.b) || !Finite(t.c))
        return false;

    // Any intermediate that overflows to Inf/NaN means the geometry is outside the range this
    // test can answer for: report no intersection rather than a garbage parametric position.
    const auto finite_all = [](const std::initializer_list<float> values) noexcept {
        for (const float value : values)
        {
            if (!std::isfinite(value))
                return false;
        }
        return true;
    };

    constexpr float kEpsilon = 1e-7F;
    const asset::Float3IR dir = Sub(b, a);
    const asset::Float3IR edge1 = Sub(t.b, t.a);
    const asset::Float3IR edge2 = Sub(t.c, t.a);
    const asset::Float3IR pvec = Cross(dir, edge2);
    const float det = Dot(edge1, pvec);
    if (!std::isfinite(det) || (det > -kEpsilon && det < kEpsilon))
        return false; // segment parallel to the triangle plane (or arithmetic overflowed)

    const float inv_det = 1.0F / det;
    const asset::Float3IR tvec = Sub(a, t.a);
    const float u = Dot(tvec, pvec) * inv_det;
    if (!finite_all({inv_det, u}) || u < 0.0F || u > 1.0F)
        return false;

    const asset::Float3IR qvec = Cross(tvec, edge1);
    const float v = Dot(dir, qvec) * inv_det;
    if (!finite_all({v}) || v < 0.0F || u + v > 1.0F)
        return false;

    const float s = Dot(edge2, qvec) * inv_det; // parametric position along a->b
    return finite_all({s}) && s >= 0.0F && s <= 1.0F;
}

bool NpcSeesPlayer(const asset::Float3IR& npc_pos,
    const asset::Float3IR& npc_facing, const asset::Float3IR& player_pos,
    const NpcVisionParams& params,
    std::span<const CollisionTriangle> triangles) noexcept
{
    if (!Finite(npc_pos) || !Finite(npc_facing) || !Finite(player_pos))
        return false;
    if (!(params.range > 0.0F) || !std::isfinite(params.range) ||
        !std::isfinite(params.cos_half_angle))
        return false;

    const float facing_len2 = Dot(npc_facing, npc_facing);
    if (!(facing_len2 > 0.0F) || !std::isfinite(facing_len2))
        return false;

    // Range is measured centre-to-centre, unchanged by the eye offset below:
    // the eye is a sighting detail, not extra reach.
    const asset::Float3IR to_player = Sub(player_pos, npc_pos);
    const float dist2 = Dot(to_player, to_player);
    if (dist2 > params.range * params.range)
        return false; // out of range
    if (!(dist2 > 0.0F))
        return true; // coincident: trivially seen

    // One origin for BOTH remaining gates: the eye, `eye_height` along normalized `up`
    // from the NPC's centre.
    if (!Finite(params.up) || !std::isfinite(params.eye_height))
        return false;
    const float up_max = std::max({std::abs(params.up.x), std::abs(params.up.y),
        std::abs(params.up.z)});
    asset::Float3IR unit_up{.x = 0.0F, .y = 0.0F, .z = 1.0F};
    if (up_max > 0.0F)
    {
        const asset::Float3IR scaled{
            .x = params.up.x / up_max, .y = params.up.y / up_max, .z = params.up.z / up_max};
        const float scaled_len = std::sqrt(Dot(scaled, scaled));
        if (scaled_len > 0.0F && std::isfinite(scaled_len))
        {
            unit_up = {.x = scaled.x / scaled_len, .y = scaled.y / scaled_len,
                .z = scaled.z / scaled_len};
        }
    }
    const asset::Float3IR eye = Add(npc_pos,
        asset::Float3IR{.x = unit_up.x * params.eye_height,
            .y = unit_up.y * params.eye_height,
            .z = unit_up.z * params.eye_height});
    if (!Finite(eye))
        return false; // non-finite up / eye_height: no usable sighting origin

    // ...and one target: the player's centre, which is what the kinematic
    // controller tracks. The ray used to aim at player_pos + up*eye_height,
    // which is ABOVE the player (the controller's sphere is radius-tall, so its
    // top sits well below centre + eye_height), so overhead geometry could
    // block a sight line that an eye-to-torso look clears. PROJECT decision:
    // centre-mass is chosen because it is the one point on the player this code already has.
    const asset::Float3IR to_aim = Sub(player_pos, eye);
    const float aim_dist2 = Dot(to_aim, to_aim);
    if (!(aim_dist2 > 0.0F))
        return true; // the player's centre sits exactly at the eye: seen

    // cos(angle) between the facing and the eye->player-centre direction.
    const float cos_angle = Dot(to_aim, npc_facing) /
        (std::sqrt(aim_dist2) * std::sqrt(facing_len2));
    // Negated `>=` so a NaN cosine (overflowed operands) fails closed instead of passing the
    // cone gate.
    if (!(cos_angle >= params.cos_half_angle))
        return false; // outside the vision cone

    // Line of sight along the very segment the cone just accepted. Blocked if
    // any triangle intersects it.
    return std::ranges::none_of(triangles, [&](const CollisionTriangle& triangle) {
        return SegmentIntersectsTriangle(eye, player_pos, triangle); // occluded
    });
}

NpcAwareness StepNpcAwareness(const NpcAwareness prev, const bool sees_player) noexcept
{
    if (prev == NpcAwareness::Alerted)
        return NpcAwareness::Alerted; // latch
    return sees_player ? NpcAwareness::Alerted : NpcAwareness::Patrol;
}

NpcAwarenessState StepNpcAwarenessLoop(NpcAwarenessState prev,
    const bool sees_player, const asset::Float3IR& player_pos,
    const NpcAwarenessParams& params, const float dt) noexcept
{
    NpcAwarenessState next = prev;
    const float step = std::isfinite(dt) && dt > 0.0F ? dt : 0.0F;
    // Corrupt retained time and invalid thresholds are replaced rather than left to stall the
    // state machine (a NaN threshold would never be reached).
    const NpcAwarenessParams defaults{};
    const auto sane = [](const float value, const float fallback) noexcept {
        return std::isfinite(value) && value >= 0.0F ? value : fallback;
    };
    const float alerted_seconds = sane(params.alerted_seconds, defaults.alerted_seconds);
    const float lose_sight_seconds = sane(params.lose_sight_seconds, defaults.lose_sight_seconds);
    const float search_seconds = sane(params.search_seconds, defaults.search_seconds);
    const float prev_timer = sane(prev.timer, 0.0F);
    next.timer = prev_timer;
    if (sees_player && Finite(player_pos))
    {
        next.last_seen_player_pos = player_pos;
        next.has_last_seen = true;
    }

    switch (prev.state)
    {
    case NpcState::Patrol:
        if (sees_player)
        {
            next.state = NpcState::Alerted;
            next.timer = 0.0F;
        }
        break;
    case NpcState::Alerted:
        if (!sees_player)
        {
            // Lost the target during the reaction: pursue its last-seen spot.
            next.state = NpcState::Chasing;
            next.timer = 0.0F;
        }
        else
        {
            next.timer = prev_timer + step;
            if (next.timer >= alerted_seconds)
            {
                next.state = NpcState::Chasing;
                next.timer = 0.0F;
            }
        }
        break;
    case NpcState::Chasing:
        if (sees_player)
        {
            next.timer = 0.0F; // sight fresh; keep chasing the live position
        }
        else
        {
            next.timer = prev_timer + step;
            if (next.timer >= lose_sight_seconds)
            {
                next.state = NpcState::Searching;
                next.timer = 0.0F;
            }
        }
        break;
    case NpcState::Searching:
        if (sees_player)
        {
            next.state = NpcState::Chasing;
            next.timer = 0.0F;
        }
        else
        {
            next.timer = prev_timer + step;
            if (next.timer >= search_seconds)
            {
                next.state = NpcState::Patrol;
                next.timer = 0.0F;
            }
        }
        break;
    }
    return next;
}

bool NpcPursuing(const NpcState state) noexcept
{
    return state == NpcState::Chasing || state == NpcState::Searching;
}

bool NpcHoldsPositionToAim(const NpcState state, const bool sees_player) noexcept
{
    if (!sees_player)
        return false; // no target in sight: keep patrolling / re-acquiring
    return state == NpcState::Alerted || state == NpcState::Chasing;
}

NpcPatrolPlan PlanNpcPursuit(const asset::Float3IR& pos,
    const asset::Float3IR& target, const float arrive_radius,
    const asset::Float3IR& default_facing) noexcept
{
    NpcPatrolPlan plan{.facing = default_facing, .waypoint = 0U};
    if (!Finite(pos) || !Finite(target))
        return plan;
    const asset::Float3IR delta{
        .x = target.x - pos.x, .y = target.y - pos.y, .z = 0.0F};
    const float len = std::sqrt(delta.x * delta.x + delta.y * delta.y);
    constexpr float kEpsilon = 1e-4F;
    if (!std::isfinite(len) || len <= arrive_radius || len <= kEpsilon)
        return plan;
    const asset::Float3IR unit{.x = delta.x / len, .y = delta.y / len, .z = 0.0F};
    plan.move = unit;
    plan.facing = unit;
    return plan;
}

NpcPatrolPlan PlanNpcPatrol(const asset::Float3IR& pos,
    std::span<const asset::Float3IR> waypoints, std::uint32_t current,
    const float arrive_radius, const asset::Float3IR& default_facing) noexcept
{
    NpcPatrolPlan plan{.facing = default_facing, .waypoint = current};
    // Waypoint indices are 32-bit; a longer span is only ever addressed through its first 2^32-1
    // entries.
    const std::size_t count = std::min<std::size_t>(
        waypoints.size(), std::numeric_limits<std::uint32_t>::max());
    if (count == 0U || !Finite(pos))
    {
        plan.waypoint = 0U;
        return plan;
    }
    if (current >= count)
        current = 0U;

    // A non-finite waypoint is unreachable: skip forward (wrapping) to the next finite one, and
    // give up with a zero move if there is none.
    const auto next_finite = [&](std::uint32_t from) noexcept -> std::optional<std::uint32_t> {
        for (std::size_t tried = 0U; tried < count; ++tried)
        {
            if (Finite(waypoints[from]))
                return from;
            from = static_cast<std::uint32_t>((static_cast<std::size_t>(from) + 1U) % count);
        }
        return std::nullopt;
    };
    const auto first = next_finite(current);
    if (!first)
    {
        plan.waypoint = 0U;
        return plan;
    }
    current = *first;

    // Horizontal distance to the current target (ignore the up/z component so a
    // z-climb along the path doesn't stall arrival). up is +Z here.
    const auto horizontal_delta = [](const asset::Float3IR& target,
                                      const asset::Float3IR& from) {
        return asset::Float3IR{
            .x = target.x - from.x, .y = target.y - from.y, .z = 0.0F};
    };
    asset::Float3IR delta = horizontal_delta(waypoints[current], pos);
    float len = std::sqrt(delta.x * delta.x + delta.y * delta.y);
    if (len <= arrive_radius)
    {
        const auto advanced = next_finite(static_cast<std::uint32_t>(
            (static_cast<std::size_t>(current) + 1U) % count));
        if (advanced)
            current = *advanced;
        delta = horizontal_delta(waypoints[current], pos);
        len = std::sqrt(delta.x * delta.x + delta.y * delta.y);
    }
    plan.waypoint = current;
    constexpr float kEpsilon = 1e-4F;
    if (std::isfinite(len) && len > kEpsilon)
    {
        const asset::Float3IR unit{
            .x = delta.x / len, .y = delta.y / len, .z = 0.0F};
        plan.move = unit;
        plan.facing = unit;
    }
    return plan;
}
} // namespace omega::gameplay
