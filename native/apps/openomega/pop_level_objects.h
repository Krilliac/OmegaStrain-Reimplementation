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
// Empirically verified across all 18 NTSC-U retail levels (Pass 5 audit):
//   - Every INL: cell carries (level_id = id, zone_id = param1, acl_index = param2).
//   - Across all 18/18 levels, every INL: param2 < acl_entries.size() (100% valid
//     index into ACL:), every (level_id, zone_id) pair is unique per level, 100% of
//     ACL[inl.param2] entries reference (inl.id, inl.param1) (e.g. TORONTO1 max=281
//     for lid=2, plus lid=5 subway cells), and 9,056/9,056 GOB: links (level_id, ref_id)
//     reference (inl.id, inl.param1).
//   - Still, PVS edges are 77.6% symmetric (one-way portal edges exist) and a tiny
//     minority of INL: entries omit self (e.g. 1/374 in TORONTO1).
// Therefore ACL: PVS queries remain strictly fail-open:
//   - Return fail_open=true whenever ACL: or INL: is empty, the camera is outside every
//     valid INL: box, any INL: acl_index exceeds acl_entries.size(), or duplicate keys exist.
//   - Always mark the camera's containing INL: box(es) visible even when ACL omits self.
//   - Consumers treat unlinked GOBs and unknown/out-of-range zone links as visible.
struct PopObjectLink final
{
    std::uint32_t level_id = 0U;
    std::uint32_t ref_id = 0U;
};

struct PopAclZoneRef final
{
    std::uint32_t level_id = 0U;
    std::uint32_t zone_id = 0U;
};

struct PopAclPvsBox final
{
    std::uint32_t level_id = 0U;
    std::uint32_t zone_id = 0U;
    std::uint32_t acl_index = 0U;
    asset::Float3IR aabb_min{};
    asset::Float3IR aabb_max{};
    bool valid = false;
};

[[nodiscard]] constexpr std::uint64_t MakeAclZoneKey(
    const std::uint32_t level_id, const std::uint32_t zone_id) noexcept
{
    return (static_cast<std::uint64_t>(level_id) << 32U) |
           static_cast<std::uint64_t>(zone_id);
}

struct PopAclPvsIndex final
{
    std::vector<PopAclPvsBox> boxes{};
    std::vector<std::vector<PopAclZoneRef>> acl_zones{};
    std::unordered_map<std::uint64_t, std::size_t> zone_to_box_index{};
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
    std::vector<std::uint32_t> active_acl_indices{};
    std::vector<std::size_t> containing_boxes{};
    PopPvsQueryResult result{};
};

struct PopObjectCandidate final
{
    std::string_view name{};
    asset::Float3IR position{};
    std::array<float, 9U> basis_3x3{};
    std::vector<PopObjectLink> links{};
    std::uint32_t object_id = 0U;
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

[[nodiscard]] inline bool IsInteractiveGlassMallDoorName(
    const std::string_view name) noexcept
{
    constexpr std::string_view kTarget = "glass_malldoor.vum";
    if (name.size() != kTarget.size())
        return false;
    for (std::size_t i = 0U; i < kTarget.size(); ++i)
    {
        char ch = name[i];
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
        if (ch != kTarget[i])
            return false;
    }
    return true;
}

[[nodiscard]] inline PopAclPvsIndex BuildPopAclPvsIndex(
    const std::span<const PopAclPvsBox> inl_boxes,
    std::vector<std::vector<PopAclZoneRef>> acl_zones)
{
    PopAclPvsIndex index{};
    if (inl_boxes.empty() || acl_zones.empty())
        return index;

    index.boxes.reserve(inl_boxes.size());
    index.zone_to_box_index.reserve(inl_boxes.size());
    std::unordered_map<std::uint32_t, std::size_t> level_counts;
    bool all_have_valid_acl = true;
    bool all_unique_zones = true;
    for (const PopAclPvsBox& raw : inl_boxes)
    {
        const bool finite_box = IsFinite3(raw.aabb_min) && IsFinite3(raw.aabb_max) &&
            raw.aabb_min.x <= raw.aabb_max.x && raw.aabb_min.y <= raw.aabb_max.y &&
            raw.aabb_min.z <= raw.aabb_max.z;
        if (finite_box && raw.level_id != 0U)
            ++level_counts[raw.level_id];
        if (finite_box && raw.acl_index >= acl_zones.size())
            all_have_valid_acl = false;
        const std::size_t box_index = index.boxes.size();
        index.boxes.push_back(PopAclPvsBox{
            .level_id = raw.level_id,
            .zone_id = raw.zone_id,
            .acl_index = raw.acl_index,
            .aabb_min = raw.aabb_min,
            .aabb_max = raw.aabb_max,
            .valid = finite_box,
        });
        if (finite_box)
        {
            if (!index.zone_to_box_index
                     .emplace(MakeAclZoneKey(raw.level_id, raw.zone_id), box_index)
                     .second)
            {
                all_unique_zones = false;
            }
        }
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
    index.complete = best_count > 0U && all_have_valid_acl && all_unique_zones &&
        !index.acl_zones.empty();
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
        scratch.active_acl_indices.clear();
        scratch.containing_boxes.clear();
        for (std::size_t i = 0U; i < index.boxes.size(); ++i)
        {
            const PopAclPvsBox& box = index.boxes[i];
            if (!box.valid)
                continue;
            if (camera_pos.x >= box.aabb_min.x && camera_pos.x <= box.aabb_max.x &&
                camera_pos.y >= box.aabb_min.y && camera_pos.y <= box.aabb_max.y &&
                camera_pos.z >= box.aabb_min.z && camera_pos.z <= box.aabb_max.z)
            {
                // index.complete guarantees every valid box has acl_index < index.acl_zones.size().
                scratch.containing_boxes.push_back(i);
                scratch.active_acl_indices.push_back(box.acl_index);
            }
        }
        if (scratch.containing_boxes.empty())
            return;

        scratch.result.inl_visible.resize(index.boxes.size());
        std::fill(scratch.result.inl_visible.begin(), scratch.result.inl_visible.end(),
            std::uint8_t{0U});
        for (const std::size_t idx : scratch.containing_boxes)
            scratch.result.inl_visible[idx] = std::uint8_t{1U};

        std::sort(scratch.active_acl_indices.begin(), scratch.active_acl_indices.end());
        scratch.active_acl_indices.erase(
            std::unique(scratch.active_acl_indices.begin(), scratch.active_acl_indices.end()),
            scratch.active_acl_indices.end());
        for (const std::uint32_t acl_idx : scratch.active_acl_indices)
        {
            if (acl_idx >= index.acl_zones.size())
            {
                scratch.result.fail_open = true;
                return;
            }
            for (const PopAclZoneRef& vis : index.acl_zones[acl_idx])
            {
                if (const auto it =
                        index.zone_to_box_index.find(MakeAclZoneKey(vis.level_id, vis.zone_id));
                    it != index.zone_to_box_index.end())
                {
                    scratch.result.inl_visible[it->second] = std::uint8_t{1U};
                }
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
    const PopAclPvsIndex& index,
    const PopPvsQueryResult& pvs,
    const std::span<const PopObjectLink> links) noexcept
{
    if (pvs.fail_open || links.empty() || pvs.inl_visible.empty())
        return true;

    bool saw_known_zone = false;
    for (const PopObjectLink& link : links)
    {
        const auto it = index.zone_to_box_index.find(MakeAclZoneKey(link.level_id, link.ref_id));
        if (it == index.zone_to_box_index.end() || it->second >= pvs.inl_visible.size())
            return true;
        saw_known_zone = true;
        if (pvs.inl_visible[it->second] != 0U)
            return true;
    }
    return !saw_known_zone;
}

struct PlacedLevelObjectInstance final
{
    std::size_t mesh_slot = 0U;
    asset::Matrix4x4IR local_to_world{};
    mounted_draw::BatchBounds world_bounds{};
    std::vector<PopObjectLink> links{};
    std::uint32_t object_id = 0U;
    bool is_interactive_door = false;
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

[[nodiscard]] inline std::optional<std::size_t> FindBundleTextureByMaterialName(
    const std::string_view raw_name,
    const std::unordered_map<std::string, std::size_t>& tex_by_lower_name)
{
    if (raw_name.empty())
        return std::nullopt;
    const std::string key = LowerAscii(raw_name);
    if (const auto it = tex_by_lower_name.find(key); it != tex_by_lower_name.end())
        return it->second;
    if (!key.ends_with(".tdx"))
    {
        if (const auto it2 = tex_by_lower_name.find(key + ".tdx"); it2 != tex_by_lower_name.end())
            return it2->second;
    }
    return std::nullopt;
}

[[nodiscard]] inline std::optional<std::size_t> FindBundleTextureForMesh(
    const std::span<const std::string_view> material_names,
    const std::unordered_map<std::string, std::size_t>& tex_by_lower_name)
{
    for (const std::string_view raw_name : material_names)
    {
        if (const auto found = FindBundleTextureByMaterialName(raw_name, tex_by_lower_name))
            return found;
    }
    return std::nullopt;
}

[[nodiscard]] inline SelectedLevelObjectsPlan SelectPlacedLevelObjects(
    const std::span<const PopObjectCandidate> gobs,
    const std::span<const PopBundleMeshCandidate> bundle_meshes,
    const std::span<const std::string_view> bundle_texture_names,
    const std::size_t max_unique_meshes,
    const std::size_t max_instances,
    const asset::Float3IR* const priority_origin = nullptr,
    const PopAclPvsIndex* const pvs_index = nullptr)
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

    const bool use_priority =
        (priority_origin != nullptr && IsFinite3(*priority_origin)) || pvs_index != nullptr;
    PopPvsQueryScratch pvs_scratch{};
    bool has_pvs_at_origin = false;
    if (priority_origin != nullptr && IsFinite3(*priority_origin) &&
        pvs_index != nullptr && pvs_index->complete)
    {
        QueryVisibleZonesInto(*pvs_index, *priority_origin, pvs_scratch);
        has_pvs_at_origin = !pvs_scratch.result.fail_open;
    }

    struct RankedCandidate final
    {
        std::size_t gob_index = 0U;
        std::size_t bundle_idx = 0U;
        std::uint8_t tier = 2U;
        bool is_interactive_door = false;
        double dist_sq = 0.0;
        PlacementKey key{};
    };

    std::vector<RankedCandidate> ranked;
    if (use_priority)
    {
        ranked.reserve(gobs.size());
        for (std::size_t gi = 0U; gi < gobs.size(); ++gi)
        {
            const PopObjectCandidate& gob = gobs[gi];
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
            const bool is_door = IsInteractiveGlassMallDoorName(gob.name);
            std::uint8_t tier = 2U;
            if (is_door)
                tier = 0U;
            else if (has_pvs_at_origin &&
                     IsGobPotentiallyVisible(*pvs_index, pvs_scratch.result, gob.links))
                tier = 1U;
            double dist_sq = 0.0;
            if (priority_origin != nullptr && IsFinite3(*priority_origin))
            {
                const double dx = static_cast<double>(gob.position.x) - priority_origin->x;
                const double dy = static_cast<double>(gob.position.y) - priority_origin->y;
                const double dz = static_cast<double>(gob.position.z) - priority_origin->z;
                dist_sq = dx * dx + dy * dy + dz * dz;
            }
            ranked.push_back(RankedCandidate{
                .gob_index = gi,
                .bundle_idx = bundle_idx,
                .tier = tier,
                .is_interactive_door = is_door,
                .dist_sq = dist_sq,
                .key = PlacementKey{
                    .bundle_idx = bundle_idx,
                    .ix = static_cast<std::int64_t>(
                        std::llround(static_cast<double>(gob.position.x) * 100.0)),
                    .iy = static_cast<std::int64_t>(
                        std::llround(static_cast<double>(gob.position.y) * 100.0)),
                    .iz = static_cast<std::int64_t>(
                        std::llround(static_cast<double>(gob.position.z) * 100.0)),
                },
            });
        }
        std::stable_sort(ranked.begin(), ranked.end(),
            [](const RankedCandidate& a, const RankedCandidate& b) noexcept {
                if (a.tier != b.tier)
                    return a.tier < b.tier;
                if (a.dist_sq != b.dist_sq)
                    return a.dist_sq < b.dist_sq;
                return a.gob_index < b.gob_index;
            });
    }

    std::unordered_map<std::size_t, std::size_t> bundle_to_slot;
    std::unordered_set<PlacementKey, PlacementKeyHash> seen_placements;

    auto admit_candidate = [&](const PopObjectCandidate& gob, const std::size_t bundle_idx,
                               const PlacementKey& key, const bool is_door) {
        if (plan.instances.size() >= max_instances)
            return;
        if (!seen_placements.insert(key).second)
            return;
        const PopBundleMeshCandidate& mesh_entry = bundle_meshes[bundle_idx];
        std::size_t mesh_slot = 0U;
        if (const auto it_slot = bundle_to_slot.find(bundle_idx); it_slot != bundle_to_slot.end())
        {
            mesh_slot = it_slot->second;
        }
        else
        {
            if (plan.bundle_mesh_indices.size() >= max_unique_meshes)
                return;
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
            .object_id = gob.object_id,
            .is_interactive_door = is_door,
        });
    };

    if (use_priority)
    {
        for (const RankedCandidate& cand : ranked)
        {
            if (plan.instances.size() >= max_instances)
                break;
            admit_candidate(
                gobs[cand.gob_index], cand.bundle_idx, cand.key, cand.is_interactive_door);
        }
        return plan;
    }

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
        admit_candidate(gob, bundle_idx, key, IsInteractiveGlassMallDoorName(gob.name));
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
