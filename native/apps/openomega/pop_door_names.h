#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace omega::app::pop_objects
{
[[nodiscard]] constexpr bool EqualsAsciiIgnoreCase(
    const std::string_view a, const std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0U; i < a.size(); ++i)
    {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z')
            ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z')
            cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb)
            return false;
    }
    return true;
}

[[nodiscard]] constexpr bool IsInteractiveGlassMallDoorName(
    const std::string_view name) noexcept
{
    return EqualsAsciiIgnoreCase(name, "glass_malldoor.vum");
}

struct CellSubmeshSummary final
{
    std::size_t cell_index = 0U;
    std::size_t submesh_index = 0U;
    std::array<float, 3> bounds_min{};
    std::array<float, 3> bounds_max{};
    std::string_view material_name{};
};

struct FramedCellPortalSpec final
{
    std::uint32_t portal_id = 0U;
    std::size_t leaf_mesh_index = 0U;
    std::array<float, 3> center{};
    std::array<float, 3> axis_u{1.0F, 0.0F, 0.0F};
    std::array<float, 3> normal_n{0.0F, 1.0F, 0.0F};
    float half_span = 0.0F;
    float sill_min_z = 0.0F;
    float head_max_z = 0.0F;

    [[nodiscard]] bool operator==(const FramedCellPortalSpec&) const = default;
};

inline constexpr std::uint32_t kFramedCellPortalIdFlag = 0x8000'0000U;

// Clean-room detector for cell-embedded double doors (zero hardcoded coordinates, level names,
// or door texture names): identifies a thin, flat vertical leaf submesh inside a cell that is
// strictly enclosed along both tangent and vertical axes by a coplanar Darktrim01 frame submesh
// in the same cell. Callers pair this with double-sided walkable floor validation on the
// collision BVH before admitting a passable portal.
[[nodiscard]] inline std::vector<FramedCellPortalSpec> DetectFramedCellPortals(
    const std::span<const CellSubmeshSummary> submeshes)
{
    constexpr float kMaxSlabThickness = 0.15F;
    constexpr float kMinLeafSpan = 3.5F;
    constexpr float kMaxLeafSpan = 13.0F;
    constexpr float kMinLeafHeight = 6.0F;
    constexpr float kMaxLeafHeight = 9.8F;
    constexpr float kMinFrameEncloseMargin = 0.20F;
    constexpr float kMaxFrameContainSlack = 0.05F;
    constexpr float kMaxCoplanarOffset = 0.15F;

    const auto finite_bounds = [](const CellSubmeshSummary& s) noexcept {
        for (std::size_t k = 0U; k < 3U; ++k)
        {
            if (!std::isfinite(s.bounds_min[k]) || !std::isfinite(s.bounds_max[k]) ||
                s.bounds_min[k] > s.bounds_max[k])
            {
                return false;
            }
        }
        return true;
    };

    std::vector<FramedCellPortalSpec> out;
    for (std::size_t i = 0U; i < submeshes.size(); ++i)
    {
        const CellSubmeshSummary& leaf = submeshes[i];
        if (!finite_bounds(leaf) || leaf.material_name.empty() ||
            EqualsAsciiIgnoreCase(leaf.material_name, "Darktrim01") ||
            EqualsAsciiIgnoreCase(leaf.material_name, "M_FloorTile"))
        {
            continue;
        }
        const float ldx = leaf.bounds_max[0] - leaf.bounds_min[0];
        const float ldy = leaf.bounds_max[1] - leaf.bounds_min[1];
        const float ldz = leaf.bounds_max[2] - leaf.bounds_min[2];
        const float l_thick = std::min(ldx, ldy);
        const float l_span = std::max(ldx, ldy);
        if (l_thick > kMaxSlabThickness || l_span < kMinLeafSpan || l_span > kMaxLeafSpan ||
            ldz < kMinLeafHeight || ldz > kMaxLeafHeight)
        {
            continue;
        }
        const bool l_x_thin = (ldx <= ldy);
        const std::size_t thin_axis = l_x_thin ? 0U : 1U;
        const std::size_t span_axis = l_x_thin ? 1U : 0U;
        const float l_thin_mid = 0.5F * (leaf.bounds_min[thin_axis] + leaf.bounds_max[thin_axis]);

        bool has_enclosing_frame = false;
        for (std::size_t j = 0U; j < submeshes.size(); ++j)
        {
            if (j == i)
                continue;
            const CellSubmeshSummary& frame = submeshes[j];
            if (frame.cell_index != leaf.cell_index ||
                !EqualsAsciiIgnoreCase(frame.material_name, "Darktrim01") ||
                !finite_bounds(frame))
            {
                continue;
            }
            const float fdx = frame.bounds_max[0] - frame.bounds_min[0];
            const float fdy = frame.bounds_max[1] - frame.bounds_min[1];
            const float fdz = frame.bounds_max[2] - frame.bounds_min[2];
            const bool f_x_thin = (fdx <= fdy);
            if (f_x_thin != l_x_thin || std::min(fdx, fdy) > kMaxSlabThickness)
                continue;
            const float f_thin_mid =
                0.5F * (frame.bounds_min[thin_axis] + frame.bounds_max[thin_axis]);
            if (std::fabs(f_thin_mid - l_thin_mid) > kMaxCoplanarOffset)
                continue;
            const float f_span = std::max(fdx, fdy);
            if (f_span < l_span + kMinFrameEncloseMargin || fdz < ldz + kMinFrameEncloseMargin)
                continue;
            if (frame.bounds_min[span_axis] > leaf.bounds_min[span_axis] + kMaxFrameContainSlack ||
                frame.bounds_max[span_axis] < leaf.bounds_max[span_axis] - kMaxFrameContainSlack ||
                frame.bounds_min[2] > leaf.bounds_min[2] + kMaxFrameContainSlack ||
                frame.bounds_max[2] < leaf.bounds_max[2] - kMaxFrameContainSlack)
            {
                continue;
            }
            has_enclosing_frame = true;
            break;
        }
        if (!has_enclosing_frame)
            continue;

        const std::array<float, 3> center{
            0.5F * (leaf.bounds_min[0] + leaf.bounds_max[0]),
            0.5F * (leaf.bounds_min[1] + leaf.bounds_max[1]),
            0.5F * (leaf.bounds_min[2] + leaf.bounds_max[2]),
        };
        const bool duplicate = std::any_of(out.begin(), out.end(),
            [&](const FramedCellPortalSpec& existing) noexcept {
                return std::fabs(existing.center[0] - center[0]) < 0.5F &&
                       std::fabs(existing.center[1] - center[1]) < 0.5F &&
                       std::fabs(existing.center[2] - center[2]) < 1.0F;
            });
        if (duplicate)
            continue;

        const std::uint32_t portal_id =
            kFramedCellPortalIdFlag | static_cast<std::uint32_t>(out.size() + 1U);
        out.push_back(FramedCellPortalSpec{
            .portal_id = portal_id,
            .leaf_mesh_index = leaf.submesh_index,
            .center = center,
            .axis_u = l_x_thin ? std::array<float, 3>{0.0F, 1.0F, 0.0F}
                               : std::array<float, 3>{1.0F, 0.0F, 0.0F},
            .normal_n = l_x_thin ? std::array<float, 3>{1.0F, 0.0F, 0.0F}
                                 : std::array<float, 3>{0.0F, 1.0F, 0.0F},
            .half_span = 0.5F * l_span + 0.15F,
            .sill_min_z = leaf.bounds_min[2],
            .head_max_z = leaf.bounds_max[2],
        });
    }
    return out;
}

static_assert(EqualsAsciiIgnoreCase("GLASS_MallDoor.vum", "glass_malldoor.vum"));
static_assert(!EqualsAsciiIgnoreCase("GLASS_MallDoor.vum", "glass_malldoor"));
static_assert(IsInteractiveGlassMallDoorName("GLASS_MallDoor.vum"));
static_assert(!IsInteractiveGlassMallDoorName("Door_DeconA.vum"));
} // namespace omega::app::pop_objects
