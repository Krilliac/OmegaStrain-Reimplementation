#pragma once

#include "omega/runtime/free_fly_camera.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>

namespace omega::app
{
// Measure the displayed pose once. A vertex at radius r sweeps a circle
// about the yaw axis, so the fit need not change while the agent turns.
class CreateAgentFraming final
{
public:
    static constexpr float kDistance = 9.2F;
    static constexpr float kEyeHeight = 2.65F;
    static constexpr float kCenterX = 448.0F;
    static constexpr float kTop = 80.0F;
    static constexpr float kBottom = 404.0F;
    static constexpr float kHalfWidth = 96.0F;

    [[nodiscard]] bool Include(const std::span<const asset::Float3IR> points) noexcept
    {
        for (const auto& p : points)
        {
            const float radius = std::hypot(p.x, p.y);
            if (!std::isfinite(p.z) || !(radius < kDistance - kNear))
                return false;
            max_radius_ = std::max(max_radius_, radius);
            const float z = p.z - kEyeHeight;
            const float near_y = z / (kDistance - radius);
            const float far_y = z / (kDistance + radius);
            low_ = std::min({low_, near_y, far_y});
            high_ = std::max({high_, near_y, far_y});
        }
        return true;
    }

    [[nodiscard]] std::optional<asset::Matrix4x4IR> Projection() const noexcept
    {
        const float span = high_ - low_;
        if (!(span > 0.0F) || !std::isfinite(span))
            return std::nullopt;
        // The horizontal silhouette is tangent to the widest swept circle.
        // Use one focal length for both axes on the 640 by 448 menu canvas.
        float focal = (kBottom - kTop) / span;
        if (max_radius_ > 0.0F)
        {
            const float tangent = max_radius_ /
                std::sqrt(kDistance * kDistance - max_radius_ * max_radius_);
            focal = std::min(focal, kHalfWidth / tangent);
        }
        const auto projection = runtime::PerspectiveProjection(
            2.0F * std::atan(224.0F / focal), 640.0F / 448.0F, kNear, 40.0F);
        if (!projection)
            return std::nullopt;
        auto result = *projection;
        // Anchor the lowest possible foot position just above the footer.
        result.row_major[2] = kCenterX / 320.0F - 1.0F;
        result.row_major[6] = 1.0F - (kBottom + focal * low_) / 224.0F;
        return result;
    }

private:
    static constexpr float kNear = 0.5F;
    float low_ = std::numeric_limits<float>::infinity();
    float high_ = -std::numeric_limits<float>::infinity();
    float max_radius_ = 0.0F;
};
} // namespace omega::app
