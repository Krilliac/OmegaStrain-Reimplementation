#pragma once

#include "omega/runtime/render_mesh_draw_list.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>

namespace omega::app::mounted_draw
{
struct BatchBounds
{
    // Inverted bounds deliberately fail open in IsBoxPossiblyVisible.
    static constexpr float largest = std::numeric_limits<float>::max();
    asset::Float3IR minimum{largest, largest, largest};
    asset::Float3IR maximum{-largest, -largest, -largest};

    void IncludeFinite(const asset::Float3IR& v) noexcept
    {
        auto& lo = minimum;
        auto& hi = maximum;
        lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
        hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
    }
};

[[nodiscard]] inline BatchBounds MeasureBatch(std::span<const asset::Float3IR> positions) noexcept
{
    BatchBounds bounds{};
    for (const auto& v : positions)
    {
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
            return {};
        bounds.IncludeFinite(v);
    }
    return bounds;
}

[[nodiscard]] inline bool Visible(
    const BatchBounds& bounds, const asset::Matrix4x4IR& clip) noexcept
{
    return runtime::IsBoxPossiblyVisible(clip, bounds.minimum, bounds.maximum);
}

// Body, held mesh and contact quad can cross the edge independently.
// Keep the complete group when any part might contribute pixels.
[[nodiscard]] inline bool VisibleActor(const BatchBounds& body, const asset::Matrix4x4IR& clip,
    const BatchBounds& held, const runtime::RenderMeshDrawCommand* weapon,
    const asset::Matrix4x4IR* shadow) noexcept
{
    constexpr BatchBounds quad{{-1, -1, 0}, {1, 1, 0}};
    return Visible(body, clip) || (weapon && Visible(held, weapon->object_to_clip)) ||
        (shadow && Visible(quad, *shadow));
}

[[nodiscard]] constexpr std::size_t Limit(std::size_t reserved) noexcept
{
    constexpr auto capacity = runtime::kMaximumRenderMeshDrawsPerFrame;
    return reserved < capacity ? capacity - reserved : 0U;
}

// Admit the entire character before submitting even its first mesh.
[[nodiscard]] constexpr bool CanFitActor(std::size_t used, std::size_t parts,
    bool weapon, std::size_t reserved) noexcept
{
    const auto limit = Limit(reserved);
    if (parts == 0U || used >= limit)
        return false;
    return parts <= limit - used - static_cast<std::size_t>(weapon);
}
} // namespace omega::app::mounted_draw
