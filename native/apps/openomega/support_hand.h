#pragma once

#include "omega/runtime/model_pose_evaluation.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>

namespace omega::app::support_hand
{
using Point = asset::Float3IR;

inline Point Add(Point a, Point b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Point Sub(Point a, Point b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Point Scale(Point a, float s) noexcept { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(Point a, Point b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Point Cross(Point a, Point b) noexcept
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float Length(Point a) noexcept { return std::sqrt(Dot(a, a)); }

// Only exact, X-forward long guns reach this path. Intersect the mesh once at
// upload, within the overlap of the two player presets' palm reach. Stock,
// magazine and muzzle bounds are poor estimates of the fore-end cross section.
[[nodiscard]] inline std::optional<Point> ForeEnd(
    std::span<const Point> positions, std::span<const std::uint32_t> indices) noexcept
{
    constexpr float plane = 1.10F;
    float bottom = 10.0F, top = -10.0F, left = 10.0F, right = -10.0F;
    if (indices.size() % 3U != 0U)
        return {};
    for (std::size_t i = 0; i < indices.size(); i += 3U)
    {
        for (std::size_t j = 0; j < 3U; ++j)
        {
            const auto ai = indices[i + j], bi = indices[i + (j + 1U) % 3U];
            if (ai >= positions.size() || bi >= positions.size())
                return {};
            const auto a = positions[ai], b = positions[bi];
            if ((a.x < plane) == (b.x < plane))
                continue;
            const auto p = Add(a, Scale(Sub(b, a), (plane - a.x) / (b.x - a.x)));
            if (!std::isfinite(p.y) || !std::isfinite(p.z))
                return {};
            bottom = std::min(bottom, p.y);
            top = std::max(top, p.y);
            left = std::min(left, p.z);
            right = std::max(right, p.z);
        }
    }
    if (!(bottom > 0.0F && top < 0.6F && top > bottom && left > -0.4F &&
          right < 0.3F && right > left))
        return {};
    // The measured palm center is inside the hand, below its contact surface.
    return Point{plane, bottom - 0.065F, (left + right) * 0.5F};
}

// The hand correction follows the same blend as the skeleton. Two rifle
// poses keep full support throughout a stance transition.
[[nodiscard]] inline float BlendWeight(bool from, bool to, float alpha) noexcept
{
    if (!std::isfinite(alpha))
        return 0.0F;
    const float t = std::clamp(alpha, 0.0F, 1.0F);
    return (from ? 1.0F - t : 0.0F) + (to ? t : 0.0F);
}

// Shortest-arc rotation between two equal-length bone directions.
struct Bend
{
    Point axis;
    float factor;
    [[nodiscard]] Point Rotate(Point v) const noexcept
    {
        const Point first = Cross(axis, v);
        return Add(Add(v, first), Scale(Cross(axis, first), factor));
    }
};

// In the player rig, -X runs from the support wrist to the fingertips
// and +Y across the knuckles. Bring the fingers under the barrel toward
// weapon +Z with the knuckles along the fore-end (+X). The palm then
// faces weapon +Y. Rotate the whole hand, preserving finger spacing.
[[nodiscard]] inline std::optional<Bend> Cradle(
    const asset::Matrix4x4IR& hand, const asset::Matrix4x4IR& weapon, float weight) noexcept
{
    if (!(weight > 0.0F && weight <= 1.0F))
        return {};
    const auto axis = [](const asset::Matrix4x4IR& m, std::size_t col) {
        return Point{m.row_major[col], m.row_major[col + 4U], m.row_major[col + 8U]};
    };
    Point spin{};
    float trace = 0;
    for (std::size_t col = 0; col < 3; ++col)
    {
        const auto from = axis(hand, col);
        const auto to = Scale(axis(weapon, (col + 2U) % 3U), col == 1 ? 1.0F : -1.0F);
        const float scale = Length(from) * Length(to);
        if (!(scale > 1.0e-6F && std::isfinite(scale)))
            return {};
        spin = Add(spin, Scale(Cross(from, to), 1.0F / scale));
        trace += Dot(from, to) / scale;
    }
    // The skew part of the relative rotation is 2 sin(angle) times
    // its axis. Reject ambiguous half turns and negligible corrections.
    const float length = Length(spin);
    if (!(length > 1.0e-5F && std::isfinite(length) && std::isfinite(trace)))
        return {};
    // Fade before the shortest arc can reverse at a half turn.
    const float stable = std::clamp((trace + 1.0F) / 0.25F, 0.0F, 1.0F);
    const float angle = weight * stable * std::atan2(length, trace - 1.0F);
    const float cosine = std::cos(angle);
    return Bend{Scale(spin, std::sin(angle) / length), 1.0F / (1.0F + cosine)};
}

// Swivel the right elbow toward gravity around the shoulder-to-wrist
// line. This leaves both endpoints fixed and preserves the forearm length.
[[nodiscard]] inline std::optional<Bend> TuckElbow(
    Point shoulder, Point elbow, Point wrist, float weight) noexcept
{
    const Point reach = Sub(wrist, shoulder);
    const float length = Length(reach);
    if (!(length > 0.001F && std::isfinite(length) && weight > 0.0F && weight <= 1.0F))
        return {};
    const Point axis = Scale(reach, 1.0F / length);
    const Point upper = Sub(elbow, shoulder);
    const Point radial = Sub(upper, Scale(axis, Dot(upper, axis)));
    const Point tangent = Cross(axis, radial);
    // A straight arm or vertical axis has no useful downward rotation.
    const float amplitude = std::hypot(radial.z, tangent.z);
    if (!(amplitude > 0.001F && std::isfinite(amplitude)))
        return {};
    constexpr float max_angle = 0.58F;
    const float angle = weight * std::clamp(
        std::atan2(-tangent.z, -radial.z), -max_angle, max_angle);
    if (std::fabs(angle) < 1.0e-5F)
        return {};
    return Bend{Scale(axis, std::sin(angle)), 1.0F / (1.0F + std::cos(angle))};
}

struct Muzzle
{
    Point center{};
    float radius = 0.0F;
};

// Center on the whole rim so vertex order cannot shift the aim point. The
// radius encloses the terminal section even as the wrist rolls or yaws.
[[nodiscard]] inline std::optional<Muzzle> MeasureMuzzle(
    std::span<const Point> points, float forward_end) noexcept
{
    if (!std::isfinite(forward_end))
        return {};
    constexpr float band = 0.08F;
    Point lo{}, hi{};
    bool found = false;
    for (const auto& p : points)
    {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            return {};
        if (p.x < forward_end - band)
            continue;
        if (!found)
            lo = hi = p;
        found = true;
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    if (!found || hi.x != forward_end)
        return {};
    const Point center{forward_end, (lo.y + hi.y) * 0.5F, (lo.z + hi.z) * 0.5F};
    const float radius = Length(Sub(center, lo));
    if (!std::isfinite(radius))
        return {};
    return Muzzle{center, radius};
}

// Plane expressed in player axes: forward + lateral*x + vertical*z.
// Stance input changes before the animation settles. Protect the span
// between the ray height and the last displayed tip, and maintain the
// same perpendicular clearance on both square and oblique surfaces.
[[nodiscard]] inline float MuzzleForwardLimit(float distance, float side,
    float ray_height, float tip_height, float lateral, float vertical, float radius) noexcept
{
    constexpr float minimum_gap = 0.12F;
    const float height_adjust = std::min(0.0F, (ray_height - tip_height) * vertical);
    const float padding = std::max(minimum_gap, radius) * std::hypot(1.0F, lateral, vertical);
    return distance + lateral * side + height_adjust - padding;
}

struct Clearance
{
    Point tip{}; // Wrist space
    float forward_limit = 0.0F; // Actor units relative to the animated root
    float lateral = 0.0F; // Local wall plane: y + lateral*x <= forward_limit
    float previous_turn = 0.0F;
    float elapsed_seconds = 0.0F;
    bool tuck_elbow = false;
};

// Turn the torso toward the open side of a wall. Unlike pitching the arms
// about the shoulders, this keeps the muzzle at its animated height and
// both wrists fixed relative to the upper body throughout a crouch.
[[nodiscard]] inline std::optional<Bend> TurnRifle(
    Point pivot, Point tip, float limit, float lateral, float weight,
    float previous_turn = 0.0F, float elapsed_seconds = 0.0F) noexcept
{
    if (!(weight > 0.0F && weight <= 1.0F && std::isfinite(previous_turn) &&
            std::isfinite(limit) && std::isfinite(lateral)))
        return {};
    const auto radial = Sub(tip, pivot);
    const float extent = limit - pivot.y - lateral * pivot.x;
    const float reach = radial.y + lateral * radial.x;
    const float tangent = radial.x - lateral * radial.y;
    const float radius = std::hypot(reach, tangent);
    if (!std::isfinite(radius))
        return {};
    // The projected reach after yaw a is reach*cos(a) + tangent*sin(a).
    // Select the nearer side on entry and keep it until the torso unwinds.
    const float side = std::copysign(1.0F, previous_turn == 0.0F ? -tangent : previous_turn);
    float angle = 0.0F;
    if (extent > 0.0F && reach > extent && radius > 0.01F)
        angle = weight * std::clamp(std::acos(extent / radius) +
            std::atan2(side * tangent, reach), 0.0F, 1.25F);
    // Respond immediately to an obstruction but unwind over up to 125 ms.
    // This also covers a retained turn whose tangent changed sign.
    if (previous_turn != 0.0F && elapsed_seconds > 0.0F)
    {
        const float prior = std::asin(std::min(1.0F, std::fabs(previous_turn)));
        angle = std::max(angle, prior - 10.0F * elapsed_seconds);
    }
    if (!(angle > 0.0F))
        return {};
    return Bend{{0.0F, 0.0F, side * std::sin(angle)}, 1.0F / (1.0F + std::cos(angle))};
}

struct Solution
{
    Point elbow;
    Point shift;
    Bend upper, lower;
};

[[nodiscard]] inline std::optional<Solution> Solve(
    Point shoulder, Point elbow, Point wrist, Point shift) noexcept
{
    const Point a = Sub(elbow, shoulder), b = Sub(wrist, elbow);
    const float l1 = Length(a), l2 = Length(b);
    const Point target = Add(wrist, shift);
    const Point reach = Sub(target, shoulder);
    const float d = Length(reach);
    if (!(l1 > 0.01F && l2 > 0.01F && d > std::fabs(l1 - l2) + 0.001F &&
          d < l1 + l2 - 0.001F && Length(shift) <= 0.5F))
        return {};
    const Point direction = Scale(reach, 1.0F / d);
    // Choose the solution closest to the source elbow, retaining the bend side.
    const Point pole = Sub(a, Scale(direction, Dot(a, direction)));
    const float radius = Length(pole);
    if (!(radius > 0.001F))
        return {};
    const float along = (l1 * l1 - l2 * l2 + d * d) / (2.0F * d);
    const float height = std::sqrt(std::max(0.0F, l1 * l1 - along * along));
    const Point next = Add(shoulder, Add(Scale(direction, along), Scale(pole, height / radius)));
    const auto bend = [](Point old_axis, Point new_axis, float len) {
        const float inverse = 1.0F / (len * len);
        return Bend{Scale(Cross(old_axis, new_axis), inverse),
            1.0F / (1.0F + Dot(old_axis, new_axis) * inverse)};
    };
    if (!(Dot(a, Sub(next, shoulder)) > 0.0F && Dot(b, Sub(target, next)) > 0.0F))
        return {};
    return Solution{next, shift, bend(a, Sub(next, shoulder), l1), bend(b, Sub(target, next), l2)};
}

// During a transition the full palm displacement can temporarily
// overextend an otherwise valid arm. Approach the reachable boundary
// instead of dropping the entire shift for one or two frames.
[[nodiscard]] inline std::optional<Solution> Approach(
    Point shoulder, Point elbow, Point wrist, Point shift) noexcept
{
    if (auto full = Solve(shoulder, elbow, wrist, shift))
        return full;
    float lo = 0.0F, hi = 1.0F;
    std::optional<Solution> best;
    for (int i = 0; i < 8; ++i)
    {
        const float mid = (lo + hi) * 0.5F;
        if (auto partial = Solve(shoulder, elbow, wrist, Scale(shift, mid)))
        {
            lo = mid;
            best = partial;
        }
        else
            hi = mid;
    }
    return best;
}

struct Arm
{
    Point shoulder, elbow;
    Solution solution;

    // Apply the pose correction after measuring the original root and feet.
    // Only the support chain moves. Preserve the authored wrist rotation.
    void Apply(Point& p, Point& normal, const asset::SkinInfluenceIR& inf) const noexcept
    {
        Point dp{}, dn{};
        const auto count = std::min<std::size_t>(inf.used_influences, inf.weights.size());
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto joint = inf.joint_indices[i];
            const float w = inf.weights[i];
            if (!(w > 0.0F && w <= 1.0F))
                continue;
            if (joint == 19U)
                dp = Add(dp, Scale(solution.shift, w));
            if (joint != 13U && joint != 17U)
                continue;
            const auto& bend = joint == 13U ? solution.upper : solution.lower;
            const Point src = joint == 13U ? shoulder : elbow;
            const Point dst = joint == 13U ? shoulder : solution.elbow;
            dp = Add(dp, Scale(Sub(Add(dst, bend.Rotate(Sub(p, src))), p), w));
            dn = Add(dn, Scale(Sub(bend.Rotate(normal), normal), w));
        }
        p = Add(p, dp);
        if (Dot(dn, dn) > 0.0F)
        {
            const Point n = Add(normal, dn);
            const float len = Length(n);
            if (len > 1.0e-5F)
                normal = Scale(n, 1.0F / len);
        }
    }
};
} // namespace omega::app::support_hand
