#pragma once

#include "camera_alpha.h"
#include "omega/gameplay/spatial_bvh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <utility>
#include <vector>

namespace omega::app
{
// Follow cameras see the uploaded visual triangles, including objects that
// are absent from player collision. This index never participates in movement,
// weapons, AI, or save identity. It owns only geometry and cutout coverage.
class MountedCameraGeometry final
{
    using Point = asset::Float3IR;
    struct Mask
    {
        std::uint32_t width{};
        std::uint32_t height{};
        std::vector<std::uint8_t> alpha;
    };
    struct Cutout
    {
        std::uint32_t face{};
        std::uint32_t material{};
        std::array<float, 2> a{}, b{}, c{};
    };

    gameplay::SpatialBvh geometry_;
    std::vector<Mask> masks_;
    // Sparse in original triangle order. Solid faces require no UV storage.
    std::vector<Cutout> cutouts_;

    [[nodiscard]] static bool Covered(const void* context, std::uint32_t face,
        float u, float v) noexcept
    {
        const auto& self = *static_cast<const MountedCameraGeometry*>(context);
        const auto it = std::lower_bound(self.cutouts_.begin(), self.cutouts_.end(), face,
            [](const Cutout& entry, std::uint32_t key) { return entry.face < key; });
        if (it == self.cutouts_.end() || it->face != face)
            return true;
        const auto& mask = self.masks_[it->material];
        const auto sample = [&](std::size_t axis) {
            return (1.0 - u - v) * it->a[axis] +
                static_cast<double>(u) * it->b[axis] + static_cast<double>(v) * it->c[axis];
        };
        return CameraAlphaCovers(mask.alpha, mask.width, mask.height, sample(0), sample(1));
    }

public:
    // Called once after upload. Keep no references to the temporary batches.
    // On any invalid batch or resource failure keep the existing collision rig.
    [[nodiscard]] static MountedCameraGeometry Build(
        const auto& batches, const auto& surfaces, std::size_t resident) noexcept
    {
        constexpr std::size_t kMaxFaces = 512U * 1024U;
        constexpr std::size_t kMaxAlphaBytes = 16U * 1024U * 1024U;
        if (resident == 0U || resident > surfaces.size() || resident > 1024U)
            return {};
        std::size_t count = 0;
        for (const auto& batch : batches)
        {
            if constexpr (requires { batch.portal_id; })
            {
                if (batch.portal_id != 0U)
                    continue;
            }
            if (batch.indices.size() % 3U != 0U || batch.indices.size() / 3U > kMaxFaces - count ||
                batch.positions.size() != batch.uvs.size())
                return {};
            count += batch.indices.size() / 3U;
        }
        if (count == 0U)
            return {};
        try
        {
            MountedCameraGeometry result;
            result.masks_.resize(resident);
            std::size_t remaining = kMaxAlphaBytes;
            for (std::size_t i = 0; i < resident; ++i)
            {
                const auto& base = surfaces[i].base;
                if (base.width == 0U || base.height == 0U || base.width > 512U || base.height > 512U)
                    return {};
                const std::size_t pixels = static_cast<std::size_t>(base.width) * base.height;
                if (base.rgba8_pixels.size() != pixels * 4U)
                    return {};
                auto& mask = result.masks_[i];
                for (std::size_t j = 3U; j < base.rgba8_pixels.size(); j += 4U)
                {
                    if (base.rgba8_pixels[j] >= 64U)
                        continue;
                    if (pixels > remaining)
                        return {};
                    remaining -= pixels;
                    mask.width = base.width;
                    mask.height = base.height;
                    mask.alpha.resize(pixels);
                    for (std::size_t k = 0U; k < pixels; ++k)
                        mask.alpha[k] = base.rgba8_pixels[4U * k + 3U];
                    break;
                }
            }
            std::vector<gameplay::CollisionTriangle> triangles;
            triangles.reserve(count);
            for (const auto& batch : batches)
            {
                if constexpr (requires { batch.portal_id; })
                {
                    if (batch.portal_id != 0U)
                        continue;
                }
                const auto slot = batch.texture_slot;
                // Missing texture slots use the opaque neutral swatch.
                const bool cutout = slot < resident && !result.masks_[slot].alpha.empty();
                for (std::size_t i = 0; i < batch.indices.size(); i += 3U)
                {
                    const auto a = batch.indices[i];
                    const auto b = batch.indices[i + 1U];
                    const auto c = batch.indices[i + 2U];
                    if (a >= batch.positions.size() || b >= batch.positions.size() ||
                        c >= batch.positions.size())
                        return {};
                    if (cutout)
                        result.cutouts_.push_back({static_cast<std::uint32_t>(triangles.size()),
                            static_cast<std::uint32_t>(slot), batch.uvs[a], batch.uvs[b], batch.uvs[c]});
                    triangles.push_back({batch.positions[a], batch.positions[b], batch.positions[c]});
                }
            }
            auto bvh = gameplay::BuildSpatialBvh(triangles, {.leaf_size = 16U});
            if (!bvh)
                return {};
            result.geometry_ = std::move(*bvh);
            return result;
        }
        catch (const std::bad_alloc&)
        {
            return {};
        }
    }

    [[nodiscard]] bool empty() const noexcept { return geometry_.empty(); }

    // [any thread, immutable] Cover the diagonal of the indexed visual
    // bounds, extended to include an inspection camera outside the scene.
    // Range stays constant inside the bounds. Coarse steps avoid changing
    // depth precision for every small camera movement. Preserve the floor
    // for a small or unavailable scene and limit the extra depth range.
    [[nodiscard]] float FarPlane(const Point& eye, const float minimum) const noexcept
    {
        const auto box = geometry_.bounds();
        if (!box || !std::isfinite(minimum) || minimum <= 0.0F ||
            !std::isfinite(eye.x) || !std::isfinite(eye.y) || !std::isfinite(eye.z))
            return minimum;
        const auto span = [](const double lo, const double hi, const double camera) {
            return std::max(hi, camera) - std::min(lo, camera);
        };
        const auto dx = span(box->minimum.x, box->maximum.x, eye.x);
        const auto dy = span(box->minimum.y, box->maximum.y, eye.y);
        const auto dz = span(box->minimum.z, box->maximum.z, eye.z);
        // Widen before subtracting finite, potentially opposite float
        // extremes. Reserve one percent to keep edge faces inside the clip.
        const double squared = (dx * dx + dy * dy + dz * dz) * 1.01 * 1.01;
        for (const float limit : {minimum, 800.0F, 1600.0F, 3200.0F})
            if (limit >= minimum && static_cast<double>(limit) * limit >= squared)
                return limit;
        return std::max(minimum, 6400.0F);
    }

    [[nodiscard]] bool IsCutout(std::size_t slot) const noexcept
    {
        return slot < masks_.size() && !masks_[slot].alpha.empty();
    }

    // [any thread, immutable] Base-plane alpha approximates GPU coverage.
    // Preserve transparent gaps and continue looking for solid surfaces behind them.
    [[nodiscard]] std::optional<float> Distance(const Point& from, const Point& to) const noexcept
    {
        if (empty())
            return std::nullopt;
        const Point ray{to.x - from.x, to.y - from.y, to.z - from.z};
        const float length = std::hypot(ray.x, ray.y, ray.z);
        const auto hit = geometry_.RaycastFiltered(from, ray, length, Covered, this);
        if (hit)
            return hit->distance;
        return std::nullopt;
    }

    // Follow the existing arm, including shoulder offset and all physical
    // collision limits. A partial silhouette (e.g. a passing post) is not
    // enough to move the camera. Never zoom inside the close follow range.
    [[nodiscard]] std::optional<Point> ShortenArm(
        const Point& target, const Point& body, const Point& eye) const noexcept
    {
        constexpr float margin = 0.75F;
        constexpr float minimum = 4.0F;
        const auto hit = Distance(target, eye);
        if (!hit || *hit < minimum + margin)
            return std::nullopt;
        const auto second = Distance(body, eye);
        if (!second || *second < minimum + margin)
            return std::nullopt;
        const Point arm{eye.x - target.x, eye.y - target.y, eye.z - target.z};
        const float length = std::hypot(arm.x, arm.y, arm.z);
        const float fraction = (std::min(*hit, *second) - margin) / length;
        if (!(fraction > 0.0F && fraction < 1.0F))
            return std::nullopt;
        const Point candidate{target.x + fraction * arm.x,
            target.y + fraction * arm.y, target.z + fraction * arm.z};
        // The line from the body changes as the camera comes forward.
        // Reject the correction if a second surface still hides the player.
        if (Distance(body, candidate))
            return std::nullopt;
        return candidate;
    }
};

// Candidate eye position on the opposite (left) shoulder, preserving a true
// rearward component so lateral offset alone never satisfies close-camera cuts.
[[nodiscard]] inline asset::Float3IR OppositeShoulderCandidate(
    const asset::Float3IR body, const asset::Float3IR shoulder,
    const float forward_x, const float forward_y, const float rise_per_unit) noexcept
{
    constexpr float back = 3.6F;
    constexpr float left = 1.85F;
    return asset::Float3IR{
        body.x - forward_x * back - forward_y * left,
        body.y - forward_y * back + forward_x * left,
        shoulder.z + rise_per_unit * back};
}

// Revalidates both physical collision and render-only visual clearance for a
// candidate eye position, including the segment from current_eye and a 6-axis
// near-plane clearance box.
[[nodiscard]] inline bool IsOppositeShoulderEyeClear(
    const gameplay::SpatialBvh& collision, const MountedCameraGeometry* visual,
    const asset::Float3IR body, const asset::Float3IR shoulder, const asset::Float3IR head,
    const asset::Float3IR current_eye, const asset::Float3IR candidate) noexcept
{
    using Point = asset::Float3IR;
    if (collision.empty() || !std::isfinite(candidate.x) || !std::isfinite(candidate.y) ||
        !std::isfinite(candidate.z))
        return false;
    const auto blocked = [&](Point from, Point to) noexcept {
        const Point delta{to.x - from.x, to.y - from.y, to.z - from.z};
        const float length = std::hypot(delta.x, delta.y, delta.z);
        return !std::isfinite(length) || collision.Raycast(from, delta, length) ||
            (visual && visual->Distance(from, to));
    };
    if (blocked(shoulder, candidate) || blocked(current_eye, candidate) ||
        blocked(body, candidate) || blocked(head, candidate))
        return false;
    constexpr float margin = 0.55F;
    for (const Point offset : {Point{margin, 0, 0}, Point{-margin, 0, 0},
             Point{0, margin, 0}, Point{0, -margin, 0}, Point{0, 0, margin}, Point{0, 0, -margin}})
    {
        if (blocked(candidate, {candidate.x + offset.x, candidate.y + offset.y, candidate.z + offset.z}))
            return false;
    }
    return true;
}

// When a side wall forces the right shoulder view inside the actor, try
// a compact view from the open side. The original eye remains the fallback.
[[nodiscard]] inline std::optional<asset::Float3IR> TryOppositeShoulder(
    const gameplay::SpatialBvh& collision, const MountedCameraGeometry* visual,
    const asset::Float3IR body, const asset::Float3IR shoulder, const asset::Float3IR head,
    const asset::Float3IR current_eye, const asset::Float3IR wall_normal,
    const float forward_x, const float forward_y, const float rise_per_unit) noexcept
{
    const float side_dot = forward_y * wall_normal.x - forward_x * wall_normal.y;
    if (collision.empty() || !(side_dot < -0.5F) || !(std::fabs(wall_normal.z) <= 0.2F) ||
        !std::isfinite(rise_per_unit))
        return std::nullopt;

    const asset::Float3IR candidate =
        OppositeShoulderCandidate(body, shoulder, forward_x, forward_y, rise_per_unit);
    if (!IsOppositeShoulderEyeClear(collision, visual, body, shoulder, head, current_eye, candidate))
        return std::nullopt;
    return candidate;
}

struct OppositeShoulderBlendResult final
{
    asset::Float3IR eye{};
    float blend = 0.0F;
};

// Smoothly blends between the clamped right-shoulder eye and a clear opposite
// shoulder with arm hysteresis, revalidating both collision and render-only
// visual clearance every tick. Aiming, peeking, sight queries and spawn
// selection must bypass this helper. When blend_step <= 0, evaluates read-only
// at previous_blend without advancing state.
[[nodiscard]] inline OppositeShoulderBlendResult ResolveSmoothedOppositeShoulder(
    const gameplay::SpatialBvh& collision, const MountedCameraGeometry* visual,
    const asset::Float3IR body, const asset::Float3IR shoulder, const asset::Float3IR head,
    const asset::Float3IR base_eye, const asset::Float3IR wall_normal,
    const float forward_x, const float forward_y, const float rise_per_unit,
    const float min_visible_arm, const float previous_blend, const float blend_step) noexcept
{
    using Point = asset::Float3IR;
    const float prev = std::isfinite(previous_blend) ? std::clamp(previous_blend, 0.0F, 1.0F) : 0.0F;
    const float step = std::isfinite(blend_step) ? std::clamp(blend_step, 0.0F, 1.0F) : 1.0F;
    if (collision.empty() || !std::isfinite(rise_per_unit) || !std::isfinite(min_visible_arm))
        return {base_eye, 0.0F};

    const auto lerp_eye = [&](const Point& target, const float t) noexcept {
        return Point{
            base_eye.x + (target.x - base_eye.x) * t,
            base_eye.y + (target.y - base_eye.y) * t,
            base_eye.z + (target.z - base_eye.z) * t};
    };

    // Read-only evaluation (e.g. render pass after sim tick): never advance
    // blend state, and still revalidate clearance at `prev`.
    if (step <= 0.0F)
    {
        if (prev <= 1.0e-4F)
            return {base_eye, 0.0F};
        const Point anchor =
            OppositeShoulderCandidate(body, shoulder, forward_x, forward_y, rise_per_unit);
        const Point blended = (prev >= 1.0F - 1.0e-4F) ? anchor : lerp_eye(anchor, prev);
        if (!IsOppositeShoulderEyeClear(
                collision, visual, body, shoulder, head, base_eye, blended))
            return {base_eye, 0.0F};
        return {blended, prev};
    }

    const float arm_xy = std::hypot(base_eye.x - shoulder.x, base_eye.y - shoulder.y);
    constexpr float kHysteresisMargin = 0.65F;
    const bool want_enter = arm_xy < min_visible_arm;
    const bool want_hold = prev > 0.01F && arm_xy < min_visible_arm + kHysteresisMargin;

    if (want_enter || want_hold)
    {
        if (const auto alternate = TryOppositeShoulder(collision, visual, body, shoulder, head,
                base_eye, wall_normal, forward_x, forward_y, rise_per_unit))
        {
            const float desired = std::clamp(prev + step, 0.0F, 1.0F);
            // Advance smoothly while ensuring every intermediate eye stays both
            // physically/visually clear and outside the close-suppression radius.
            const std::array<float, 4> probes{desired, 0.50F, 0.75F, 1.0F};
            for (const float candidate_t : probes)
            {
                if (candidate_t < desired - 1.0e-5F)
                    continue;
                if (candidate_t >= 1.0F - 1.0e-5F)
                    return {*alternate, 1.0F};
                const Point blended = lerp_eye(*alternate, candidate_t);
                const float blended_arm = std::hypot(blended.x - shoulder.x, blended.y - shoulder.y);
                if (blended_arm >= min_visible_arm &&
                    IsOppositeShoulderEyeClear(
                        collision, visual, body, shoulder, head, base_eye, blended))
                {
                    return {blended, candidate_t};
                }
            }
            return {*alternate, 1.0F};
        }
        if (want_enter)
            return {base_eye, 0.0F};
        // Inside the hysteresis band with an open right arm (e.g. wall_normal
        // cleared after turning), fall through to the smooth return ramp.
    }

    if (prev <= 1.0e-4F)
        return {base_eye, 0.0F};

    const float next = std::clamp(prev - step, 0.0F, 1.0F);
    if (next <= 1.0e-4F)
        return {base_eye, 0.0F};

    const Point anchor = OppositeShoulderCandidate(body, shoulder, forward_x, forward_y, rise_per_unit);
    const Point blended = lerp_eye(anchor, next);
    if (!IsOppositeShoulderEyeClear(collision, visual, body, shoulder, head, base_eye, blended))
        return {base_eye, 0.0F};
    return {blended, next};
}
} // namespace omega::app
