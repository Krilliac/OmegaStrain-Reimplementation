#pragma once

#include "mounted_draw_budget.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace omega::app::pop_objects
{
// Pure openomega-local helper for POP GOB: placement and fail-open ACL: PVS
// filtering without adding extra module-dependency edges.
//
// Empirically across all 18 NTSC-U retail levels (Pass 4 audit):
//   - TORONTO1 has 374 INL: cells, 180 ACL: lists, max ACL zone_p2 = 281 (> 180),
//     141/180 ACL: entries omit their own zone_p2, and symmetry is 13.0% (412/3173).
// Therefore ACL: PVS queries MUST remain fail-open:
//   - Return fail_open=true whenever ACL: or INL: is empty, the camera is outside every
//     valid INL: box, or any INL: zone_p2 exceeds acl_entries.size().
//   - Always mark the camera's containing INL: box(es) and self zone_p2 visible even
//     when ACL[zone_p2] omits self.
//   - Consumers treat unlinked GOBs and foreign/out-of-range INL: links as visible.
struct PopObjectLink final
{
    std::uint32_t level_id = 0U;
    std::uint32_t ref_id = 0U;
};

struct PopAclZoneRef final
{
    std::uint32_t level_id = 0U;
    std::uint32_t zone_p2 = 0U;
};

struct PopAclPvsBox final
{
    std::uint32_t level_id = 0U;
    std::uint32_t zone_p2 = 0U;
    asset::Float3IR aabb_min{};
    asset::Float3IR aabb_max{};
    bool valid = false;
};

struct PopAclPvsIndex final
{
    std::vector<PopAclPvsBox> boxes{};
    std::vector<std::vector<PopAclZoneRef>> acl_zones{};
    std::uint32_t primary_level_id = 0U;
    bool complete = false;
};

struct PopPvsQueryResult final
{
    bool fail_open = true;
    std::uint32_t primary_level_id = 0U;
    std::vector<std::uint8_t> inl_visible{};
};

struct PopPvsQueryScratch final
{
    std::vector<std::uint32_t> active_zones{};
    std::vector<std::size_t> containing_boxes{};
    std::unordered_set<std::uint32_t> visible_zone_p2s{};
    PopPvsQueryResult result{};
};

struct PopObjectCandidate final
{
    std::string_view name{};
    asset::Float3IR position{};
    std::array<float, 9U> basis_3x3{};
    std::vector<PopObjectLink> links{};
};

struct PopBundleMeshCandidate final
{
    std::string_view vum_name{};
    mounted_draw::BatchBounds local_bounds{};
    std::vector<std::string_view> material_names{};
};

[[nodiscard]] inline bool IsFinite3(const asset::Float3IR& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] inline std::string LowerAscii(const std::string_view value)
{
    std::string out;
    out.reserve(value.size());
    for (const char ch : value)
    {
        if (ch >= 'A' && ch <= 'Z')
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        else
            out.push_back(ch);
    }
    return out;
}

[[nodiscard]] inline PopAclPvsIndex BuildPopAclPvsIndex(
    const std::span<const PopAclPvsBox> inl_boxes,
    std::vector<std::vector<PopAclZoneRef>> acl_zones)
{
    PopAclPvsIndex index{};
    if (inl_boxes.empty() || acl_zones.empty())
        return index;

    index.boxes.reserve(inl_boxes.size());
    std::unordered_map<std::uint32_t, std::size_t> level_counts;
    bool all_have_valid_acl = true;
    for (const PopAclPvsBox& raw : inl_boxes)
    {
        const bool finite_box = IsFinite3(raw.aabb_min) && IsFinite3(raw.aabb_max) &&
            raw.aabb_min.x <= raw.aabb_max.x && raw.aabb_min.y <= raw.aabb_max.y &&
            raw.aabb_min.z <= raw.aabb_max.z;
        if (finite_box && raw.level_id != 0U)
            ++level_counts[raw.level_id];
        if (finite_box && raw.zone_p2 >= acl_zones.size())
            all_have_valid_acl = false;
        index.boxes.push_back(PopAclPvsBox{
            .level_id = raw.level_id,
            .zone_p2 = raw.zone_p2,
            .aabb_min = raw.aabb_min,
            .aabb_max = raw.aabb_max,
            .valid = finite_box,
        });
    }

    std::size_t best_count = 0U;
    for (const auto& [lid, count] : level_counts)
    {
        if (count > best_count || (count == best_count && lid < index.primary_level_id))
        {
            best_count = count;
            index.primary_level_id = lid;
        }
    }

    index.acl_zones = std::move(acl_zones);
    index.complete = best_count > 0U && all_have_valid_acl && !index.acl_zones.empty();
    return index;
}

inline void QueryVisibleZonesInto(
    const PopAclPvsIndex& index, const asset::Float3IR& camera_pos,
    PopPvsQueryScratch& scratch) noexcept
{
    scratch.result.fail_open = true;
    scratch.result.primary_level_id = index.primary_level_id;
    if (!index.complete || index.boxes.empty() || index.acl_zones.empty() || !IsFinite3(camera_pos))
        return;

    try
    {
        scratch.active_zones.clear();
        scratch.containing_boxes.clear();
        scratch.visible_zone_p2s.clear();
        for (std::size_t i = 0U; i < index.boxes.size(); ++i)
        {
            const PopAclPvsBox& box = index.boxes[i];
            if (!box.valid || box.level_id != index.primary_level_id)
                continue;
            if (camera_pos.x >= box.aabb_min.x && camera_pos.x <= box.aabb_max.x &&
                camera_pos.y >= box.aabb_min.y && camera_pos.y <= box.aabb_max.y &&
                camera_pos.z >= box.aabb_min.z && camera_pos.z <= box.aabb_max.z)
            {
                scratch.containing_boxes.push_back(i);
                if (box.zone_p2 >= index.acl_zones.size())
                    return;
                scratch.active_zones.push_back(box.zone_p2);
            }
        }
        if (scratch.containing_boxes.empty())
            return;

        std::sort(scratch.active_zones.begin(), scratch.active_zones.end());
        scratch.active_zones.erase(
            std::unique(scratch.active_zones.begin(), scratch.active_zones.end()),
            scratch.active_zones.end());
        for (const std::uint32_t active_p2 : scratch.active_zones)
        {
            scratch.visible_zone_p2s.insert(active_p2);
            for (const PopAclZoneRef& vis : index.acl_zones[active_p2])
            {
                if (vis.level_id == index.primary_level_id)
                    scratch.visible_zone_p2s.insert(vis.zone_p2);
            }
        }

        scratch.result.inl_visible.resize(index.boxes.size());
        std::fill(scratch.result.inl_visible.begin(), scratch.result.inl_visible.end(),
            std::uint8_t{0U});
        for (const std::size_t idx : scratch.containing_boxes)
            scratch.result.inl_visible[idx] = std::uint8_t{1U};
        for (std::size_t i = 0U; i < index.boxes.size(); ++i)
        {
            const PopAclPvsBox& box = index.boxes[i];
            if (box.valid && box.level_id == index.primary_level_id &&
                scratch.visible_zone_p2s.contains(box.zone_p2))
            {
                scratch.result.inl_visible[i] = std::uint8_t{1U};
            }
        }
        scratch.result.fail_open = false;
    }
    catch (const std::bad_alloc&)
    {
        scratch.result.fail_open = true;
    }
}

[[nodiscard]] inline PopPvsQueryResult QueryVisibleZones(
    const PopAclPvsIndex& index, const asset::Float3IR& camera_pos)
{
    PopPvsQueryScratch scratch{};
    QueryVisibleZonesInto(index, camera_pos, scratch);
    return std::move(scratch.result);
}

[[nodiscard]] inline bool IsGobPotentiallyVisible(
    const PopPvsQueryResult& pvs,
    const std::span<const PopObjectLink> links) noexcept
{
    if (pvs.fail_open || links.empty() || pvs.inl_visible.empty())
        return true;

    bool saw_primary_in_range = false;
    for (const PopObjectLink& link : links)
    {
        if (link.level_id != pvs.primary_level_id)
            return true;
        if (link.ref_id >= pvs.inl_visible.size())
            return true;
        saw_primary_in_range = true;
        if (pvs.inl_visible[link.ref_id] != 0U)
            return true;
    }
    return !saw_primary_in_range;
}

struct PlacedLevelObjectInstance final
{
    std::size_t mesh_slot = 0U;
    asset::Matrix4x4IR local_to_world{};
    mounted_draw::BatchBounds world_bounds{};
    std::vector<PopObjectLink> links{};
};

struct SelectedLevelObjectsPlan final
{
    std::vector<std::size_t> bundle_mesh_indices{};
    std::vector<std::optional<std::size_t>> mesh_bundle_texture_indices{};
    std::vector<PlacedLevelObjectInstance> instances{};
};

[[nodiscard]] inline bool IsFiniteTransform(
    const asset::Float3IR& pos, const std::array<float, 9U>& basis) noexcept
{
    constexpr float kMaxWorldCoord = 1.0e6F;
    if (!IsFinite3(pos) || std::fabs(pos.x) > kMaxWorldCoord ||
        std::fabs(pos.y) > kMaxWorldCoord || std::fabs(pos.z) > kMaxWorldCoord)
    {
        return false;
    }
    float norm_sum = 0.0F;
    for (const float v : basis)
    {
        if (!std::isfinite(v) || std::fabs(v) > 64.0F)
            return false;
        norm_sum += std::fabs(v);
    }
    return norm_sum > 1.0e-4F;
}

[[nodiscard]] inline asset::Matrix4x4IR BuildGobLocalToWorld(
    const asset::Float3IR& pos, const std::array<float, 9U>& basis) noexcept
{
    return asset::Matrix4x4IR{
        .row_major = {
            basis[0], basis[3], basis[6], pos.x,
            basis[1], basis[4], basis[7], pos.y,
            basis[2], basis[5], basis[8], pos.z,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
}

[[nodiscard]] inline mounted_draw::BatchBounds TransformBounds(
    const asset::Float3IR& local_min, const asset::Float3IR& local_max,
    const asset::Matrix4x4IR& m) noexcept
{
    mounted_draw::BatchBounds out{};
    if (!IsFinite3(local_min) || !IsFinite3(local_max) ||
        local_min.x > local_max.x || local_min.y > local_max.y || local_min.z > local_max.z)
    {
        return out;
    }
    const std::array<float, 2U> xs{local_min.x, local_max.x};
    const std::array<float, 2U> ys{local_min.y, local_max.y};
    const std::array<float, 2U> zs{local_min.z, local_max.z};
    for (const float x : xs)
    {
        for (const float y : ys)
        {
            for (const float z : zs)
            {
                const asset::Float3IR world{
                    .x = m.row_major[0] * x + m.row_major[1] * y + m.row_major[2] * z + m.row_major[3],
                    .y = m.row_major[4] * x + m.row_major[5] * y + m.row_major[6] * z + m.row_major[7],
                    .z = m.row_major[8] * x + m.row_major[9] * y + m.row_major[10] * z + m.row_major[11],
                };
                if (!IsFinite3(world))
                    return {};
                out.IncludeFinite(world);
            }
        }
    }
    return out;
}

[[nodiscard]] inline std::optional<std::size_t> FindBundleTextureForMesh(
    const std::span<const std::string_view> material_names,
    const std::unordered_map<std::string, std::size_t>& tex_by_lower_name)
{
    for (const std::string_view raw_name : material_names)
    {
        const std::string key = LowerAscii(raw_name);
        if (const auto it = tex_by_lower_name.find(key); it != tex_by_lower_name.end())
            return it->second;
        if (!key.ends_with(".tdx"))
        {
            if (const auto it2 = tex_by_lower_name.find(key + ".tdx"); it2 != tex_by_lower_name.end())
                return it2->second;
        }
    }
    return std::nullopt;
}

[[nodiscard]] inline SelectedLevelObjectsPlan SelectPlacedLevelObjects(
    const std::span<const PopObjectCandidate> gobs,
    const std::span<const PopBundleMeshCandidate> bundle_meshes,
    const std::span<const std::string_view> bundle_texture_names,
    const std::size_t max_unique_meshes,
    const std::size_t max_instances)
{
    SelectedLevelObjectsPlan plan{};
    if (gobs.empty() || bundle_meshes.empty() ||
        max_unique_meshes == 0U || max_instances == 0U)
    {
        return plan;
    }

    std::unordered_map<std::string, std::size_t> mesh_by_lower_name;
    mesh_by_lower_name.reserve(bundle_meshes.size());
    for (std::size_t i = 0U; i < bundle_meshes.size(); ++i)
        mesh_by_lower_name.emplace(LowerAscii(bundle_meshes[i].vum_name), i);

    std::unordered_map<std::string, std::size_t> tex_by_lower_name;
    tex_by_lower_name.reserve(bundle_texture_names.size());
    for (std::size_t i = 0U; i < bundle_texture_names.size(); ++i)
        tex_by_lower_name.emplace(LowerAscii(bundle_texture_names[i]), i);

    struct PlacementKey final
    {
        std::size_t bundle_idx = 0U;
        std::int64_t ix = 0;
        std::int64_t iy = 0;
        std::int64_t iz = 0;
        bool operator==(const PlacementKey&) const noexcept = default;
    };
    struct PlacementKeyHash final
    {
        std::size_t operator()(const PlacementKey& k) const noexcept
        {
            std::size_t h = std::hash<std::size_t>{}(k.bundle_idx);
            auto mix = [&](const std::int64_t v) noexcept {
                h ^= std::hash<std::int64_t>{}(v) + 0x9e3779b9U + (h << 6U) + (h >> 2U);
            };
            mix(k.ix);
            mix(k.iy);
            mix(k.iz);
            return h;
        }
    };

    std::unordered_map<std::size_t, std::size_t> bundle_to_slot;
    std::unordered_set<PlacementKey, PlacementKeyHash> seen_placements;

    for (const PopObjectCandidate& gob : gobs)
    {
        if (plan.instances.size() >= max_instances)
            break;
        if (gob.name.empty())
            continue;
        const std::string lower_name = LowerAscii(gob.name);
        if (lower_name == "no_vum")
            continue;
        if (!IsFiniteTransform(gob.position, gob.basis_3x3))
            continue;
        const auto it_mesh = mesh_by_lower_name.find(lower_name);
        if (it_mesh == mesh_by_lower_name.end())
            continue;
        const std::size_t bundle_idx = it_mesh->second;
        const PopBundleMeshCandidate& mesh_entry = bundle_meshes[bundle_idx];
        if (!IsFinite3(mesh_entry.local_bounds.minimum) ||
            !IsFinite3(mesh_entry.local_bounds.maximum) ||
            mesh_entry.local_bounds.minimum.x > mesh_entry.local_bounds.maximum.x ||
            mesh_entry.local_bounds.minimum.y > mesh_entry.local_bounds.maximum.y ||
            mesh_entry.local_bounds.minimum.z > mesh_entry.local_bounds.maximum.z)
        {
            continue;
        }

        const PlacementKey key{
            .bundle_idx = bundle_idx,
            .ix = static_cast<std::int64_t>(std::llround(static_cast<double>(gob.position.x) * 100.0)),
            .iy = static_cast<std::int64_t>(std::llround(static_cast<double>(gob.position.y) * 100.0)),
            .iz = static_cast<std::int64_t>(std::llround(static_cast<double>(gob.position.z) * 100.0)),
        };
        if (!seen_placements.insert(key).second)
            continue;

        std::size_t mesh_slot = 0U;
        if (const auto it_slot = bundle_to_slot.find(bundle_idx); it_slot != bundle_to_slot.end())
        {
            mesh_slot = it_slot->second;
        }
        else
        {
            if (plan.bundle_mesh_indices.size() >= max_unique_meshes)
                continue;
            mesh_slot = plan.bundle_mesh_indices.size();
            bundle_to_slot.emplace(bundle_idx, mesh_slot);
            plan.bundle_mesh_indices.push_back(bundle_idx);
            plan.mesh_bundle_texture_indices.push_back(
                FindBundleTextureForMesh(mesh_entry.material_names, tex_by_lower_name));
        }

        const asset::Matrix4x4IR local_to_world =
            BuildGobLocalToWorld(gob.position, gob.basis_3x3);
        const mounted_draw::BatchBounds world_bounds = TransformBounds(
            mesh_entry.local_bounds.minimum, mesh_entry.local_bounds.maximum, local_to_world);
        plan.instances.push_back(PlacedLevelObjectInstance{
            .mesh_slot = mesh_slot,
            .local_to_world = local_to_world,
            .world_bounds = world_bounds,
            .links = gob.links,
        });
    }
    return plan;
}

[[nodiscard]] constexpr std::size_t RemainingObjectDrawBudget(
    const std::size_t used_draws, const std::size_t reserve_draws = 0U) noexcept
{
    const std::size_t limit = mounted_draw::Limit(reserve_draws);
    return used_draws < limit ? (limit - used_draws) : 0U;
}
} // namespace omega::app::pop_objects
