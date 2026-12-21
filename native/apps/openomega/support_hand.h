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

struct Clearance
{
    Point tip{}; // Wrist space
    float forward_limit = 0.0F; // Actor units relative to the animated root
};

// Rotate both arm chains about their shared shoulder line. This preserves
// both sockets and the relative position of the two hands on the rifle.
[[nodiscard]] inline std::optional<Bend> LowerRifle(
    Point left, Point right, Point tip, float limit, float weight) noexcept
{
    const auto line = Sub(right, left);
    const float width = Length(line);
    if (!(width > 0.01F && line.x > width * 0.5F && tip.y > limit &&
            weight > 0.0F && weight <= 1.0F) || !std::isfinite(limit))
        return {};
    const auto axis = Scale(line, 1.0F / width);
    const auto center = Add(right, Scale(axis, Dot(Sub(tip, right), axis)));
    const auto radial = Sub(tip, center);
    // After lowering by angle a, forward reach is y*cos(a) + z*sin(a).
    const float y = radial.y;
    const float z = -Cross(axis, radial).y;
    const float radius = std::hypot(y, z);
    if (!(y > 0.01F && std::isfinite(radius)))
        return {};
    const float angle = weight * std::clamp(std::atan2(z, y) +
        std::acos(std::clamp((limit - center.y) / radius, -1.0F, 1.0F)), 0.0F, 1.40F);
    return Bend{Scale(axis, -std::sin(angle)), 1.0F / (1.0F + std::cos(angle))};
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
