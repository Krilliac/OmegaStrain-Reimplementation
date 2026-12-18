#pragma once

#include "tactical_gameplay_session.h"

#include "omega/gameplay/character_controller.h"
#include "omega/gameplay/combat.h"
#include "omega/gameplay/inventory_loadout.h"
#include "omega/gameplay/mission_graph.h"
#include "omega/gameplay/npc_ai.h"
#include "omega/gameplay/spatial_bvh.h"
#include "omega/gameplay/stealth_cover.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace omega::app
{
// Project-owned non-sandbox tactical mission world composing bounded SpatialBvh
// collision, kinematic NpcAi patrols, wall-occluded hitscan Combat, auditory
// stealth and directional cover snapping, and the MissionGraphRuntime objective
// DAG with fail-closed deterministic checkpoint save/restore.
//
// Pure clean-room composition: zero SDL dependencies, zero retail identities,
// and zero claims of retail AI, weapon, cover, or mission script parity.

inline constexpr std::size_t kMaxMissionNpcs = 24U;
inline constexpr std::size_t kMaxMissionTriggers = 8U;
inline constexpr std::size_t kMaxMissionPickups = 64U;
inline constexpr std::size_t kMaxMissionCoverSegments = 64U;
inline constexpr std::size_t kMaxPopCoverBoxes = 64U;
inline constexpr std::size_t kMaxMissionCollisionTriangles = 262'144U;

inline constexpr std::uint32_t kMissionInfiltrateObjectiveId = 1U;
inline constexpr std::uint32_t kMissionNeutralizeObjectiveId = 2U;
inline constexpr std::uint32_t kMissionExtractObjectiveId = 3U;

inline constexpr std::uint32_t kMissionInfiltrateZoneId = 1U;
inline constexpr std::uint32_t kMissionHostileGroupId = 1U;
inline constexpr std::uint32_t kMissionExtractZoneId = 2U;

inline constexpr float kMissionPlayerColliderRadius = 4.0F;
inline constexpr float kMissionDefaultTriggerRadius = 18.0F;
inline constexpr float kMissionHitscanMaxRange = 400.0F;
inline constexpr float kMissionNpcHitRadius = 6.0F;
inline constexpr float kMissionNpcMoveSpeed = 24.0F;
inline constexpr float kMissionNpcArriveRadius = 4.0F;
inline constexpr float kMissionCoverSnapMaxDistance = 14.0F;
inline constexpr float kMissionCoverBreakDistance = 20.0F;
inline constexpr float kMissionShotNoiseRadius =
    gameplay::DefaultNoiseRadius(gameplay::StealthNoiseKind::UnsuppressedShot) * 4.0F;
inline constexpr float kMissionOccludedNoiseAttenuation = 0.55F;
inline constexpr float kMissionPickupCollectRadius = 2.5F;
inline constexpr float kMissionPickupHealAmount = 15.0F;
inline constexpr std::uint16_t kMissionPickupAmmoBonus = 15U;
inline constexpr std::uint32_t kMaxMissionPlayerArmor = 100U;
inline constexpr std::uint32_t kMissionPickupArmorBonus = 35U;
inline constexpr float kMissionDangerIndirectTarget = 0.55F;
inline constexpr float kMissionDangerRiseRate = 3.5F;
inline constexpr float kMissionDangerDecayRate = 1.4F;
inline constexpr float kMissionNpcWeaponDamage = 8.0F;
inline constexpr float kMissionNpcWeaponAimUpSeconds = 0.8F;
inline constexpr float kMissionNpcWeaponCooldownSeconds = 0.85F;
inline constexpr float kMissionNpcWeaponRange = 28.0F;
inline constexpr float kMissionNpcDirectHitRange = 24.0F;
inline constexpr float kMissionNpcCoverDamageScale = 0.5F;
inline constexpr float kMissionPopCoverMinHoriz = 0.5F;
inline constexpr float kMissionPopCoverMaxHoriz = 12.0F;
inline constexpr float kMissionPopCoverMinHeight = 0.6F;
inline constexpr float kMissionPopCoverMaxHeight = 4.0F;
inline constexpr float kMissionPopCoverProximityHoriz = 1.6F;
inline constexpr float kMissionPopCoverBreakHoriz = 2.4F;
inline constexpr float kMissionGroundStepMinSpeed = 0.35F;

enum class MissionNpcAwareness : std::uint8_t
{
    Hidden = 0U,
    Suspicious = 1U,
    Alert = 2U,
};

struct PopCoverBox final
{
    asset::Float3IR min{};
    asset::Float3IR max{};

    [[nodiscard]] bool operator==(const PopCoverBox&) const = default;
};

struct MissionPickupState final
{
    std::uint32_t id = 0U;
    std::uint32_t category_word = 0U;
    std::uint32_t subtype_word = 0U;
    asset::Float3IR position{};
    bool collected = false;

    [[nodiscard]] bool operator==(const MissionPickupState&) const = default;
};

struct MissionNpcEntry final
{
    std::uint32_t id = 0U;
    gameplay::CharacterState character{};
    gameplay::NpcAwarenessState ai{};
    gameplay::HealthState health{};
    gameplay::WeaponState weapon{};
    gameplay::WeaponParams weapon_params{
        .damage = kMissionNpcWeaponDamage,
        .aim_up_seconds = kMissionNpcWeaponAimUpSeconds,
        .cooldown_seconds = kMissionNpcWeaponCooldownSeconds,
    };
    asset::Float3IR facing{.x = 1.0F, .y = 0.0F, .z = 0.0F};
    std::array<float, 3> patrol_a{0.0F, 0.0F, 0.0F};
    std::array<float, 3> patrol_b{0.0F, 0.0F, 0.0F};
    bool patrol_to_b = true;
    bool defeated = false;
    bool was_alerted = false;

    [[nodiscard]] bool operator==(const MissionNpcEntry&) const = default;
};

struct MissionTriggerEntry final
{
    std::uint32_t objective_id = 0U;
    std::uint32_t zone_id = 0U;
    std::array<float, 3> center{0.0F, 0.0F, 0.0F};
    float radius = kMissionDefaultTriggerRadius;
    bool triggered = false;

    [[nodiscard]] bool operator==(const MissionTriggerEntry&) const = default;
};

struct TacticalWorldSnapshot final
{
    gameplay::CharacterState character{};
    gameplay::HealthState health{};
    gameplay::InventoryLoadout loadout{};
    std::uint32_t shots_fired = 0U;
    std::uint32_t reloads = 0U;
    std::uint32_t items_used = 0U;
    std::uint32_t mission_elapsed_ms = 0U;
    bool mission_completed = false;
    bool active = false;
    bool crouching = false;
    bool sprinting = false;
    bool in_cover = false;
    std::optional<std::uint32_t> active_cover_segment_index{};
    std::optional<std::uint32_t> active_pop_cover_box_index{};
    bool has_mission_graph = false;
    gameplay::MissionCheckpointSnapshot mission_checkpoint{};
    std::vector<MissionNpcEntry> npcs;
    std::vector<MissionTriggerEntry> triggers;
    std::vector<MissionPickupState> pickups;
    bool used_pop_player_spawn = false;
    std::size_t nav_linked_npc_count = 0U;
    float resolved_initial_yaw_radians = 0.0F;
    std::uint32_t active_checkpoint_mask = 0U;
    std::uint32_t player_armor = kMaxMissionPlayerArmor;
    float danger_level = 0.0F;

    [[nodiscard]] bool operator==(const TacticalWorldSnapshot&) const = default;
};

struct TacticalWorldStepResult final
{
    TacticalStepResult player_result{};
    bool hit_npc = false;
    bool defeated_npc = false;
    bool player_hit_enemy = false;
    bool player_eliminated_enemy = false;
    bool player_stepped_on_ground = false;
    bool npc_alerted = false;
    bool npc_fired = false;
    bool player_hit = false;
    bool cover_snapped = false;
    bool pickup_collected = false;
    bool objective_advanced = false;
    bool mission_just_completed = false;
    std::uint32_t active_checkpoint_mask = 0U;

    [[nodiscard]] bool operator==(const TacticalWorldStepResult&) const = default;
};

// Externally serialized on the owning simulation/UI thread. Heap-allocated by
// callers with tight stack budgets (e.g. via std::unique_ptr).
class TacticalMissionWorld final
{
public:
    static constexpr std::uint32_t kMaxPlayerArmor = kMaxMissionPlayerArmor;

    void BuildCollisionFromSpatialMeshes(const std::span<const asset::SpatialMeshIR> meshes)
    {
        bvh_ = {};
        cover_segments_.clear();
        in_cover_ = false;
        active_cover_segment_index_.reset();
        active_pop_cover_box_index_.reset();
        nearby_triangle_indices_.clear();
        nearby_triangles_.clear();

        std::vector<gameplay::CollisionTriangle> triangles;
        for (const asset::SpatialMeshIR& mesh : meshes)
        {
            if (triangles.size() >= kMaxMissionCollisionTriangles)
                break;

            const std::size_t vertex_count = mesh.vertices.size();
            for (const asset::SpatialTriangleIR& tri : mesh.triangles)
            {
                if (triangles.size() >= kMaxMissionCollisionTriangles)
                    break;

                const std::uint32_t i0 = tri.vertex_indices[0];
                const std::uint32_t i1 = tri.vertex_indices[1];
                const std::uint32_t i2 = tri.vertex_indices[2];
                if (i0 >= vertex_count || i1 >= vertex_count || i2 >= vertex_count)
                    continue;
                if (i0 == i1 || i1 == i2 || i2 == i0)
                    continue;

                const asset::Float3IR& a = mesh.vertices[i0];
                const asset::Float3IR& b = mesh.vertices[i1];
                const asset::Float3IR& c = mesh.vertices[i2];
                if (!IsFiniteFloat3(a) || !IsFiniteFloat3(b) || !IsFiniteFloat3(c))
                    continue;

                triangles.push_back(gameplay::CollisionTriangle{.a = a, .b = b, .c = c});
            }
        }

        if (triangles.empty())
            return;

        if (auto built = gameplay::BuildSpatialBvh(triangles))
        {
            bvh_ = std::move(*built);
            ExtractCoverSegmentsFromTriangles(bvh_.triangles());
        }
    }

    bool AddCoverSegment(const gameplay::CoverSegment& segment)
    {
        if (cover_segments_.size() >= kMaxMissionCoverSegments)
            return false;
        if (!gameplay::IsValidCoverHeight(segment.height) || !IsFiniteFloat3(segment.start) ||
            !IsFiniteFloat3(segment.end) || !IsFiniteFloat3(segment.outward_normal))
        {
            return false;
        }
        const float dx = segment.end.x - segment.start.x;
        const float dy = segment.end.y - segment.start.y;
        const float nx = segment.outward_normal.x;
        const float ny = segment.outward_normal.y;
        if (!((dx * dx + dy * dy) > 1.0e-6F) || !((nx * nx + ny * ny) > 1.0e-6F))
            return false;
        cover_segments_.push_back(segment);
        return true;
    }

    void ClearNpcs() noexcept { npcs_.clear(); }

    void AddPatrolNpc(
        const std::array<float, 3> start,
        const std::array<float, 3> patrol_end,
        const float max_health = 100.0F)
    {
        if (npcs_.size() >= kMaxMissionNpcs)
            return;

        const std::array<float, 3> clean_start = SanitizeArray3(start);
        const std::array<float, 3> clean_end = SanitizeArray3(patrol_end);
        const float clean_health =
            (std::isfinite(max_health) && max_health > 0.0F) ? max_health : 100.0F;

        const asset::Float3IR start_f = ToFloat3(clean_start);
        const asset::Float3IR end_f = ToFloat3(clean_end);
        asset::Float3IR initial_facing{.x = 1.0F, .y = 0.0F, .z = 0.0F};
        const float dx = end_f.x - start_f.x;
        const float dy = end_f.y - start_f.y;
        const float horiz_len = std::hypot(dx, dy);
        if (std::isfinite(horiz_len) && horiz_len > 1.0e-4F)
        {
            initial_facing = {.x = dx / horiz_len, .y = dy / horiz_len, .z = 0.0F};
        }

        MissionNpcEntry entry{};
        entry.id = static_cast<std::uint32_t>(npcs_.size() + 1U);
        entry.character.position = start_f;
        entry.character.velocity = {};
        entry.character.grounded = true;
        entry.ai = {};
        entry.health = gameplay::HealthState{.hitpoints = clean_health, .alive = true};
        entry.facing = initial_facing;
        entry.patrol_a = clean_start;
        entry.patrol_b = clean_end;
        entry.patrol_to_b = true;
        entry.defeated = false;
        entry.was_alerted = false;
        npcs_.push_back(entry);
    }

    void ConfigureDefaultMissionGraph(
        const std::array<float, 3> infiltrate_point,
        const std::array<float, 3> extract_point)
    {
        triggers_.clear();
        mission_graph_.reset();

        gameplay::MissionGraphDefinition definition{};
        const gameplay::MissionObjectiveNode infiltrate_node{
            .id = kMissionInfiltrateObjectiveId,
            .kind = gameplay::MissionObjectiveKind::ReachZone,
            .target_id = kMissionInfiltrateZoneId,
            .prerequisite_ids = {},
            .prerequisite_count = 0U,
            .required = true,
            .time_limit_seconds = 0.0F,
            .checkpoint_bit = std::uint8_t{0U},
        };
        const gameplay::MissionObjectiveNode neutralize_node{
            .id = kMissionNeutralizeObjectiveId,
            .kind = gameplay::MissionObjectiveKind::EliminateGroup,
            .target_id = kMissionHostileGroupId,
            .prerequisite_ids = {kMissionInfiltrateObjectiveId, 0U, 0U, 0U},
            .prerequisite_count = 1U,
            .required = true,
            .time_limit_seconds = 0.0F,
            .checkpoint_bit = std::uint8_t{1U},
        };
        const gameplay::MissionObjectiveNode extract_node{
            .id = kMissionExtractObjectiveId,
            .kind = gameplay::MissionObjectiveKind::ReachZone,
            .target_id = kMissionExtractZoneId,
            .prerequisite_ids = {kMissionNeutralizeObjectiveId, 0U, 0U, 0U},
            .prerequisite_count = 1U,
            .required = true,
            .time_limit_seconds = 0.0F,
            .checkpoint_bit = std::uint8_t{2U},
        };

        if (!definition.AddNode(infiltrate_node) || !definition.AddNode(neutralize_node) ||
            !definition.AddNode(extract_node))
        {
            return;
        }

        auto runtime = gameplay::MissionGraphRuntime::Create(definition);
        if (!runtime)
            return;

        mission_graph_ = std::move(*runtime);
        triggers_.push_back(MissionTriggerEntry{
            .objective_id = kMissionInfiltrateObjectiveId,
            .zone_id = kMissionInfiltrateZoneId,
            .center = SanitizeArray3(infiltrate_point),
            .radius = kMissionDefaultTriggerRadius,
            .triggered = false,
        });
        triggers_.push_back(MissionTriggerEntry{
            .objective_id = kMissionExtractObjectiveId,
            .zone_id = kMissionExtractZoneId,
            .center = SanitizeArray3(extract_point),
            .radius = kMissionDefaultTriggerRadius,
            .triggered = false,
        });
    }

    // Initializes collision, spawn, WPN loadout scaling, NOD-linked NPC patrols,
    // INV pickups, and the 3-phase MissionGraphRuntime dynamically from decoded
    // .POP game objects (retail::PopGameObjectsIR) and .COL spatial meshes.
    // Templated on PopObjectsT so tactical_mission_world.h stays cleanly within
    // openomega's core dependency boundary (no direct omega/retail include).
    template <typename PopObjectsT>
    void InitializeFromPop(
        const PopObjectsT& pop,
        const std::span<const asset::SpatialMeshIR> spatial_meshes,
        const asset::Float3IR& fallback_spawn,
        TacticalGameplaySession& session)
    {
        npcs_.clear();
        pickups_.clear();
        pop_cover_boxes_.clear();
        triggers_.clear();
        mission_graph_.reset();
        active_pop_cover_box_index_.reset();
        player_armor_ = kMaxMissionPlayerArmor;
        danger_level_ = 0.0F;
        used_pop_player_spawn_ = false;
        nav_linked_npc_count_ = 0U;
        resolved_initial_yaw_radians_ = 0.0F;

        BuildCollisionFromSpatialMeshes(spatial_meshes);

        // 1. PLR: player spawn + floor snap + initial yaw from basis_3x3.
        asset::Float3IR spawn =
            IsFiniteFloat3(fallback_spawn) ? fallback_spawn : asset::Float3IR{};
        for (const auto& plr : pop.player_spawns)
        {
            if (!IsFiniteFloat3(plr.position))
                continue;

            spawn = plr.position;
            used_pop_player_spawn_ = true;

            if (!bvh_.empty())
            {
                // Prefer Z-up floor snap (matching StepCharacter); fall back to Y-up floor snap.
                const asset::Float3IR z_origin{
                    .x = spawn.x, .y = spawn.y, .z = spawn.z + 2.0F};
                if (const auto z_hit =
                        bvh_.Raycast(z_origin, {.x = 0.0F, .y = 0.0F, .z = -1.0F}, 8.0F);
                    z_hit.has_value() && std::fabs(z_hit->normal.z) > 0.5F)
                {
                    const float floor_z = z_origin.z - z_hit->distance;
                    if (std::isfinite(floor_z))
                        spawn.z = floor_z + kMissionPlayerColliderRadius;
                }
                else
                {
                    const asset::Float3IR y_origin{
                        .x = spawn.x, .y = spawn.y + 2.0F, .z = spawn.z};
                    if (const auto y_hit =
                            bvh_.Raycast(y_origin, {.x = 0.0F, .y = -1.0F, .z = 0.0F}, 8.0F);
                        y_hit.has_value() && std::fabs(y_hit->normal.y) > 0.5F)
                    {
                        const float floor_y = y_origin.y - y_hit->distance;
                        if (std::isfinite(floor_y))
                            spawn.y = floor_y;
                    }
                }
            }

            const float b6 = plr.basis_3x3[6];
            const float b8 = plr.basis_3x3[8];
            if (std::isfinite(b6) && std::isfinite(b8) && (b6 * b6 + b8 * b8) > 1.0e-6F)
                resolved_initial_yaw_radians_ = std::atan2(b6, b8);
            break;
        }

        session.Initialize({spawn.x, spawn.y, spawn.z});
        last_player_position_ = session.character.position;

        // 2. WPN: bounded deterministic reserve-ammo scaling when loadouts exist.
        if (!pop.weapon_loadouts.empty())
        {
            std::array<std::uint32_t, 64U> distinct_ids{};
            std::size_t distinct_count = 0U;
            for (const auto& entry : pop.weapon_loadouts)
            {
                for (const std::uint32_t item_id : entry.item_ids)
                {
                    if (distinct_count >= distinct_ids.size())
                        break;
                    bool seen = false;
                    for (std::size_t k = 0U; k < distinct_count; ++k)
                    {
                        if (distinct_ids[k] == item_id)
                        {
                            seen = true;
                            break;
                        }
                    }
                    if (!seen)
                        distinct_ids[distinct_count++] = item_id;
                }
            }
            const std::uint16_t reserve_bonus =
                static_cast<std::uint16_t>(std::min<std::size_t>(distinct_count, 16U) * 10U);
            if (reserve_bonus > 0U)
                AddReserveAmmoBounded(session.loadout, reserve_bonus);
        }

        // 3. NPC: spawns with NOD:-linked neighbor patrol waypoints.
        for (const auto& npc_spawn : pop.npc_spawns)
        {
            if (npcs_.size() >= kMaxMissionNpcs)
                break;
            if (!IsFiniteFloat3(npc_spawn.position))
                continue;

            const std::array<float, 3> start{
                npc_spawn.position.x, npc_spawn.position.y, npc_spawn.position.z};
            std::array<float, 3> patrol_end{
                npc_spawn.position.x, npc_spawn.position.y + 8.0F, npc_spawn.position.z};

            if (!pop.nav_nodes.empty())
            {
                std::optional<std::size_t> nearest_node;
                double best_dist_sq = std::numeric_limits<double>::infinity();
                for (std::size_t idx = 0U; idx < pop.nav_nodes.size(); ++idx)
                {
                    const asset::Float3IR& np = pop.nav_nodes[idx].position;
                    if (!IsFiniteFloat3(np))
                        continue;
                    const double dx = static_cast<double>(np.x) - npc_spawn.position.x;
                    const double dy = static_cast<double>(np.y) - npc_spawn.position.y;
                    const double dz = static_cast<double>(np.z) - npc_spawn.position.z;
                    const double d2 = dx * dx + dy * dy + dz * dz;
                    if (std::isfinite(d2) && d2 < best_dist_sq)
                    {
                        best_dist_sq = d2;
                        nearest_node = idx;
                    }
                }
                if (nearest_node.has_value())
                {
                    bool linked = false;
                    for (const auto& link : pop.nav_nodes[*nearest_node].links)
                    {
                        if (link.neighbor >= pop.nav_nodes.size())
                            continue;
                        const asset::Float3IR& target = pop.nav_nodes[link.neighbor].position;
                        if (!IsFiniteFloat3(target))
                            continue;
                        const double dx = static_cast<double>(target.x) - npc_spawn.position.x;
                        const double dy = static_cast<double>(target.y) - npc_spawn.position.y;
                        const double dz = static_cast<double>(target.z) - npc_spawn.position.z;
                        if (dx * dx + dy * dy + dz * dz > 1.0)
                        {
                            patrol_end = {target.x, target.y, target.z};
                            ++nav_linked_npc_count_;
                            linked = true;
                            break;
                        }
                    }
                    // Most retail NOD: entries are spatial nav waypoints without inline
                    // adjacency links; fall back to the nearest distinct waypoint in [2m, 24m].
                    if (!linked)
                    {
                        std::optional<std::size_t> spatial_target;
                        double best_patrol_d2 = 576.0; // 24.0 m^2
                        for (std::size_t idx = 0U; idx < pop.nav_nodes.size(); ++idx)
                        {
                            if (idx == *nearest_node)
                                continue;
                            const asset::Float3IR& np = pop.nav_nodes[idx].position;
                            if (!IsFiniteFloat3(np))
                                continue;
                            const double dx = static_cast<double>(np.x) - npc_spawn.position.x;
                            const double dy = static_cast<double>(np.y) - npc_spawn.position.y;
                            const double dz = static_cast<double>(np.z) - npc_spawn.position.z;
                            const double d2 = dx * dx + dy * dy + dz * dz;
                            if (std::isfinite(d2) && d2 >= 4.0 && d2 < best_patrol_d2)
                            {
                                best_patrol_d2 = d2;
                                spatial_target = idx;
                            }
                        }
                        if (spatial_target.has_value())
                        {
                            const asset::Float3IR& target = pop.nav_nodes[*spatial_target].position;
                            patrol_end = {target.x, target.y, target.z};
                            ++nav_linked_npc_count_;
                        }
                    }
                }
            }

            AddPatrolNpc(start, patrol_end, 100.0F);
        }

        if (npcs_.empty())
        {
            AddPatrolNpc(
                {spawn.x, spawn.y + 20.0F, spawn.z},
                {spawn.x, spawn.y + 28.0F, spawn.z},
                100.0F);
        }

        // 4. INV: bounded world pickup placements.
        for (const auto& inv : pop.inventory_placements)
        {
            if (pickups_.size() >= kMaxMissionPickups)
                break;
            if (!IsFiniteFloat3(inv.position))
                continue;
            pickups_.push_back(MissionPickupState{
                .id = inv.id,
                .category_word = inv.category_word,
                .subtype_word = inv.subtype_word,
                .position = inv.position,
                .collected = false,
            });
        }

        // 4b. INL: chest-high / prop-sized cover AABBs (bounded to kMaxPopCoverBoxes).
        for (const auto& inl : pop.instance_links)
        {
            if (pop_cover_boxes_.size() >= kMaxPopCoverBoxes)
                break;
            if constexpr (requires {
                              inl.aabb_min;
                              inl.aabb_max;
                          })
            {
                TryAppendPopCoverBox(inl.aabb_min, inl.aabb_max);
            }
        }

        // 5. Dynamic 3-phase MissionGraphRuntime triggers from mounted .POP entities.
        std::array<float, 3> infiltrate_point{spawn.x, spawn.y, spawn.z};
        if (!pickups_.empty())
        {
            infiltrate_point = {
                pickups_.front().position.x,
                pickups_.front().position.y,
                pickups_.front().position.z,
            };
        }
        else
        {
            for (const auto& inl : pop.instance_links)
            {
                if (IsFiniteFloat3(inl.position))
                {
                    infiltrate_point = {inl.position.x, inl.position.y, inl.position.z};
                    break;
                }
            }
        }

        std::array<float, 3> extract_point{spawn.x, spawn.y + 10.0F, spawn.z};
        double farthest_dist_sq = -1.0;
        for (const auto& node : pop.nav_nodes)
        {
            if (!IsFiniteFloat3(node.position))
                continue;
            const double dx = static_cast<double>(node.position.x) - spawn.x;
            const double dy = static_cast<double>(node.position.y) - spawn.y;
            const double dz = static_cast<double>(node.position.z) - spawn.z;
            const double d2 = dx * dx + dy * dy + dz * dz;
            if (std::isfinite(d2) && d2 > farthest_dist_sq)
            {
                farthest_dist_sq = d2;
                extract_point = {node.position.x, node.position.y, node.position.z};
            }
        }
        if (farthest_dist_sq < 0.0)
        {
            for (const auto& inl : pop.instance_links)
            {
                if (!IsFiniteFloat3(inl.position))
                    continue;
                const double dx = static_cast<double>(inl.position.x) - spawn.x;
                const double dy = static_cast<double>(inl.position.y) - spawn.y;
                const double dz = static_cast<double>(inl.position.z) - spawn.z;
                const double d2 = dx * dx + dy * dy + dz * dz;
                if (std::isfinite(d2) && d2 > farthest_dist_sq)
                {
                    farthest_dist_sq = d2;
                    extract_point = {inl.position.x, inl.position.y, inl.position.z};
                }
            }
        }

        ConfigureDefaultMissionGraph(infiltrate_point, extract_point);
    }

    [[nodiscard]] TacticalWorldStepResult StepWorld(
        TacticalGameplaySession& session,
        const TacticalStepInput& input,
        const std::array<float, 3>& aim_forward,
        const bool toggle_cover_pressed)
    {
        TacticalWorldStepResult result{};
        result.active_checkpoint_mask = active_checkpoint_mask();
        if (!session.active || !session.health.alive)
            return result;

        const float dt =
            static_cast<float>(std::min(input.step_ms, kTacticalMaxStepMilliseconds)) / 1000.0F;

        // 1. Broadphase query around the player and step the kinematic session.
        const float player_query_pad =
            kMissionPlayerColliderRadius +
            (kTacticalBaseMoveSpeed * kTacticalSprintSpeedScale * dt) + 8.0F;
        QueryNearbyTriangles(session.character.position, player_query_pad);
        result.player_result = session.Step(input, nearby_triangles_);
        last_player_position_ = session.character.position;

        // 2. Tactical cover snap / release.
        UpdatePlayerCover(session, input, toggle_cover_pressed, result);
        last_player_position_ = session.character.position;

        const float player_horiz_speed =
            std::hypot(session.character.velocity.x, session.character.velocity.y);
        result.player_stepped_on_ground =
            session.character.grounded && std::isfinite(player_horiz_speed) &&
            player_horiz_speed > kMissionGroundStepMinSpeed;

        // 2b. Collect nearby INV: world pickups (bounded heal + reserve ammo).
        UpdatePickups(session, result);

        // 3. Player hitscan fire (BVH wall-occluded) + auditory alert propagation.
        if (result.player_result.fired)
        {
            ResolvePlayerShot(session, aim_forward, result);
        }

        // 4. Advance live NPC vision, awareness, pursuit/patrol, and movement.
        StepNpcs(session, dt, result);

        // 5. Advance trigger zones and the mission objective DAG.
        StepMissionObjectives(session, dt, result);

        return result;
    }

    [[nodiscard]] TacticalWorldSnapshot CaptureCheckpoint(
        const TacticalGameplaySession& session) const
    {
        TacticalWorldSnapshot snapshot{};
        snapshot.character = session.character;
        snapshot.health = session.health;
        snapshot.loadout = session.loadout;
        snapshot.shots_fired = session.shots_fired;
        snapshot.reloads = session.reloads;
        snapshot.items_used = session.items_used;
        snapshot.mission_elapsed_ms = session.mission_elapsed_ms;
        snapshot.mission_completed = session.mission_completed;
        snapshot.active = session.active;
        snapshot.crouching = session.crouching;
        snapshot.sprinting = session.sprinting;
        snapshot.in_cover = in_cover_;
        snapshot.active_cover_segment_index = active_cover_segment_index_;
        snapshot.active_pop_cover_box_index = active_pop_cover_box_index_;
        snapshot.has_mission_graph = mission_graph_.has_value();
        if (mission_graph_.has_value())
        {
            snapshot.mission_checkpoint = mission_graph_->CaptureCheckpoint();
            snapshot.active_checkpoint_mask = mission_graph_->CheckpointMask();
        }
        snapshot.npcs = npcs_;
        snapshot.triggers = triggers_;
        snapshot.pickups = pickups_;
        snapshot.used_pop_player_spawn = used_pop_player_spawn_;
        snapshot.nav_linked_npc_count = nav_linked_npc_count_;
        snapshot.resolved_initial_yaw_radians = resolved_initial_yaw_radians_;
        snapshot.player_armor = player_armor_;
        snapshot.danger_level = danger_level_;
        return snapshot;
    }

    // Fail-closed transactional restore: validates every session, NPC, trigger,
    // cover, and mission-graph invariant BEFORE mutating live state.
    [[nodiscard]] bool RestoreCheckpoint(
        TacticalGameplaySession& session,
        const TacticalWorldSnapshot& snapshot)
    {
        if (!gameplay::IsLoadoutValid(snapshot.loadout))
            return false;
        if (!IsFiniteFloat3(snapshot.character.position) ||
            !IsFiniteFloat3(snapshot.character.velocity))
        {
            return false;
        }
        if (!std::isfinite(snapshot.health.hitpoints) || snapshot.health.hitpoints < 0.0F)
            return false;
        if (snapshot.health.alive && !(snapshot.health.hitpoints > 0.0F))
            return false;
        if (!snapshot.health.alive && snapshot.health.hitpoints != 0.0F)
            return false;

        if (snapshot.npcs.size() > kMaxMissionNpcs ||
            snapshot.triggers.size() > kMaxMissionTriggers ||
            snapshot.pickups.size() > kMaxMissionPickups ||
            !std::isfinite(snapshot.resolved_initial_yaw_radians) ||
            snapshot.player_armor > kMaxPlayerArmor ||
            !std::isfinite(snapshot.danger_level) || snapshot.danger_level < 0.0F ||
            snapshot.danger_level > 1.0F)
        {
            return false;
        }

        if (snapshot.in_cover)
        {
            const bool has_seg = snapshot.active_cover_segment_index.has_value();
            const bool has_box = snapshot.active_pop_cover_box_index.has_value();
            if (has_seg == has_box)
                return false;
            if (has_seg && *snapshot.active_cover_segment_index >= cover_segments_.size())
                return false;
            if (has_box && *snapshot.active_pop_cover_box_index >= pop_cover_boxes_.size())
                return false;
        }
        else if (snapshot.active_cover_segment_index.has_value())
        {
            return false;
        }

        for (const MissionNpcEntry& npc : snapshot.npcs)
        {
            if (!IsValidNpcEntry(npc))
                return false;
        }
        for (const MissionTriggerEntry& trigger : snapshot.triggers)
        {
            if (!IsValidTriggerEntry(trigger))
                return false;
        }
        for (const MissionPickupState& pickup : snapshot.pickups)
        {
            if (!IsFiniteFloat3(pickup.position))
                return false;
        }

        if (snapshot.nav_linked_npc_count > snapshot.npcs.size())
            return false;
        if (snapshot.has_mission_graph != mission_graph_.has_value())
            return false;

        std::optional<gameplay::MissionGraphRuntime> restored_graph;
        if (mission_graph_.has_value())
        {
            gameplay::MissionGraphRuntime candidate = *mission_graph_;
            if (!candidate.RestoreCheckpoint(snapshot.mission_checkpoint))
                return false;
            if (snapshot.active_checkpoint_mask != candidate.CheckpointMask())
                return false;
            restored_graph = std::move(candidate);
        }
        else if (snapshot.active_checkpoint_mask != 0U)
        {
            return false;
        }

        // Stage vector copies before mutating live state for strong exception safety.
        std::vector<MissionNpcEntry> npcs_copy = snapshot.npcs;
        std::vector<MissionTriggerEntry> triggers_copy = snapshot.triggers;
        std::vector<MissionPickupState> pickups_copy = snapshot.pickups;

        // All invariants verified and allocations succeeded: commit atomically.
        session.character = snapshot.character;
        session.health = snapshot.health;
        session.loadout = snapshot.loadout;
        session.shots_fired = snapshot.shots_fired;
        session.reloads = snapshot.reloads;
        session.items_used = snapshot.items_used;
        session.mission_elapsed_ms = snapshot.mission_elapsed_ms;
        session.mission_completed = snapshot.mission_completed;
        session.active = snapshot.active;
        session.crouching = snapshot.crouching;
        session.sprinting = snapshot.sprinting;

        in_cover_ = snapshot.in_cover;
        active_cover_segment_index_ =
            snapshot.in_cover ? snapshot.active_cover_segment_index : std::nullopt;
        active_pop_cover_box_index_ =
            snapshot.in_cover ? snapshot.active_pop_cover_box_index : std::nullopt;
        last_player_position_ = snapshot.character.position;
        npcs_ = std::move(npcs_copy);
        triggers_ = std::move(triggers_copy);
        pickups_ = std::move(pickups_copy);
        used_pop_player_spawn_ = snapshot.used_pop_player_spawn;
        nav_linked_npc_count_ = snapshot.nav_linked_npc_count;
        resolved_initial_yaw_radians_ = snapshot.resolved_initial_yaw_radians;
        player_armor_ = snapshot.player_armor;
        danger_level_ = snapshot.danger_level;
        if (restored_graph.has_value())
            mission_graph_ = std::move(*restored_graph);

        return true;
    }

    [[nodiscard]] std::span<const MissionNpcEntry> npcs() const noexcept { return npcs_; }

    [[nodiscard]] std::span<const MissionTriggerEntry> triggers() const noexcept
    {
        return triggers_;
    }

    [[nodiscard]] std::span<const gameplay::CoverSegment> cover_segments() const noexcept
    {
        return cover_segments_;
    }

    [[nodiscard]] std::span<const PopCoverBox> pop_cover_boxes() const noexcept
    {
        return pop_cover_boxes_;
    }

    [[nodiscard]] std::size_t pop_cover_box_count() const noexcept
    {
        return pop_cover_boxes_.size();
    }

    [[nodiscard]] std::span<const MissionPickupState> pickups() const noexcept
    {
        return pickups_;
    }

    [[nodiscard]] std::size_t pickup_count() const noexcept { return pickups_.size(); }

    [[nodiscard]] std::uint32_t collected_pickup_count() const noexcept
    {
        std::uint32_t count = 0U;
        for (const MissionPickupState& pickup : pickups_)
        {
            if (pickup.collected)
                ++count;
        }
        return count;
    }

    [[nodiscard]] std::uint32_t defeated_npc_count() const noexcept
    {
        std::uint32_t count = 0U;
        for (const MissionNpcEntry& npc : npcs_)
        {
            if (npc.defeated || !npc.health.alive)
                ++count;
        }
        return count;
    }

    [[nodiscard]] MissionNpcAwareness max_npc_awareness() const noexcept
    {
        MissionNpcAwareness highest = MissionNpcAwareness::Hidden;
        for (const MissionNpcEntry& npc : npcs_)
        {
            if (npc.defeated || !npc.health.alive)
                continue;
            if (npc.ai.state == gameplay::NpcState::Alerted ||
                npc.ai.state == gameplay::NpcState::Chasing)
            {
                return MissionNpcAwareness::Alert;
            }
            if (npc.ai.state == gameplay::NpcState::Searching)
            {
                highest = MissionNpcAwareness::Suspicious;
            }
        }
        return highest;
    }

    [[nodiscard]] std::optional<asset::Float3IR> active_objective_target() const noexcept
    {
        if (mission_graph_.has_value())
        {
            if (mission_graph_->Outcome() != gameplay::MissionOutcome::InProgress)
                return std::nullopt;

            for (const MissionTriggerEntry& trigger : triggers_)
            {
                if (trigger.triggered || !IsFiniteArray3(trigger.center))
                    continue;
                const auto state = mission_graph_->StateOf(trigger.objective_id);
                if (state.has_value() && *state == gameplay::MissionObjectiveState::Active)
                    return ToFloat3(trigger.center);
            }

            if (const auto neutralize_state =
                    mission_graph_->StateOf(kMissionNeutralizeObjectiveId);
                neutralize_state.has_value() &&
                *neutralize_state == gameplay::MissionObjectiveState::Active)
            {
                return NearestAliveNpcPosition();
            }
        }

        for (const MissionTriggerEntry& trigger : triggers_)
        {
            if (!trigger.triggered && IsFiniteArray3(trigger.center))
                return ToFloat3(trigger.center);
        }

        return NearestAliveNpcPosition();
    }

    [[nodiscard]] bool used_pop_player_spawn() const noexcept { return used_pop_player_spawn_; }

    [[nodiscard]] std::size_t nav_linked_npc_count() const noexcept
    {
        return nav_linked_npc_count_;
    }

    [[nodiscard]] float resolved_initial_yaw_radians() const noexcept
    {
        return resolved_initial_yaw_radians_;
    }

    [[nodiscard]] std::size_t live_npc_count() const noexcept
    {
        std::size_t count = 0U;
        for (const MissionNpcEntry& npc : npcs_)
        {
            if (!npc.defeated && npc.health.alive)
                ++count;
        }
        return count;
    }

    [[nodiscard]] std::size_t collision_triangle_count() const noexcept
    {
        return bvh_.triangle_count();
    }

    [[nodiscard]] bool in_cover() const noexcept { return in_cover_; }

    [[nodiscard]] std::uint32_t player_armor() const noexcept { return player_armor_; }

    [[nodiscard]] std::uint32_t player_armor_percent() const noexcept { return player_armor_; }

    [[nodiscard]] float danger_level() const noexcept { return danger_level_; }

    [[nodiscard]] bool mission_completed() const noexcept
    {
        return mission_graph_.has_value() &&
               mission_graph_->Outcome() == gameplay::MissionOutcome::Succeeded;
    }

    [[nodiscard]] bool mission_failed() const noexcept
    {
        return mission_graph_.has_value() &&
               mission_graph_->Outcome() == gameplay::MissionOutcome::Failed;
    }

    [[nodiscard]] std::uint32_t active_checkpoint_mask() const noexcept
    {
        return mission_graph_.has_value() ? mission_graph_->CheckpointMask() : 0U;
    }

    [[nodiscard]] std::size_t completed_objective_count() const noexcept
    {
        return mission_graph_.has_value() ? mission_graph_->CompletedRequiredCount() : 0U;
    }

    [[nodiscard]] std::size_t total_objective_count() const noexcept
    {
        return mission_graph_.has_value() ? mission_graph_->TotalRequiredCount() : 0U;
    }

private:
    [[nodiscard]] static bool IsFiniteFloat3(const asset::Float3IR& v) noexcept
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    [[nodiscard]] static bool IsFiniteArray3(const std::array<float, 3>& v) noexcept
    {
        return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
    }

    [[nodiscard]] static std::array<float, 3> SanitizeArray3(
        const std::array<float, 3>& v) noexcept
    {
        return {
            std::isfinite(v[0]) ? v[0] : 0.0F,
            std::isfinite(v[1]) ? v[1] : 0.0F,
            std::isfinite(v[2]) ? v[2] : 0.0F,
        };
    }

    [[nodiscard]] static asset::Float3IR ToFloat3(const std::array<float, 3>& v) noexcept
    {
        return asset::Float3IR{.x = v[0], .y = v[1], .z = v[2]};
    }

    [[nodiscard]] static bool IsValidNpcState(const gameplay::NpcState state) noexcept
    {
        switch (state)
        {
        case gameplay::NpcState::Patrol:
        case gameplay::NpcState::Alerted:
        case gameplay::NpcState::Chasing:
        case gameplay::NpcState::Searching:
            return true;
        }
        return false;
    }

    [[nodiscard]] static bool IsValidNpcEntry(const MissionNpcEntry& npc) noexcept
    {
        if (npc.id == 0U || !IsValidNpcState(npc.ai.state))
            return false;
        if (!IsFiniteFloat3(npc.character.position) || !IsFiniteFloat3(npc.character.velocity) ||
            !IsFiniteFloat3(npc.facing) || !IsFiniteFloat3(npc.ai.last_seen_player_pos) ||
            !IsFiniteArray3(npc.patrol_a) || !IsFiniteArray3(npc.patrol_b))
        {
            return false;
        }
        if (!std::isfinite(npc.ai.timer) || npc.ai.timer < 0.0F)
            return false;
        if (!std::isfinite(npc.health.hitpoints) || npc.health.hitpoints < 0.0F)
            return false;
        if (!std::isfinite(npc.weapon.aim_seconds) || npc.weapon.aim_seconds < 0.0F ||
            !std::isfinite(npc.weapon.cooldown_seconds) || npc.weapon.cooldown_seconds < 0.0F)
        {
            return false;
        }
        if (!std::isfinite(npc.weapon_params.damage) || npc.weapon_params.damage < 0.0F ||
            !std::isfinite(npc.weapon_params.aim_up_seconds) ||
            npc.weapon_params.aim_up_seconds < 0.0F ||
            !std::isfinite(npc.weapon_params.cooldown_seconds) ||
            npc.weapon_params.cooldown_seconds < 0.0F)
        {
            return false;
        }
        if (npc.defeated && npc.health.alive)
            return false;
        if (!npc.defeated && !npc.health.alive)
            return false;
        if (npc.health.alive && !(npc.health.hitpoints > 0.0F))
            return false;
        if (!npc.health.alive && npc.health.hitpoints != 0.0F)
            return false;
        return true;
    }

    [[nodiscard]] static bool IsValidTriggerEntry(const MissionTriggerEntry& trigger) noexcept
    {
        return trigger.objective_id != 0U && trigger.zone_id != 0U &&
               IsFiniteArray3(trigger.center) && std::isfinite(trigger.radius) &&
               trigger.radius > 0.0F;
    }

    [[nodiscard]] static asset::Float3IR NormalizeDirectionOrDefault(
        const std::array<float, 3>& direction) noexcept
    {
        if (!IsFiniteArray3(direction))
            return {.x = 0.0F, .y = 1.0F, .z = 0.0F};
        const float len_sq =
            direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2];
        if (!std::isfinite(len_sq) || !(len_sq > 1.0e-8F))
            return {.x = 0.0F, .y = 1.0F, .z = 0.0F};
        const float inv_len = 1.0F / std::sqrt(len_sq);
        return {
            .x = direction[0] * inv_len,
            .y = direction[1] * inv_len,
            .z = direction[2] * inv_len,
        };
    }

    void ExtractCoverSegmentsFromTriangles(
        const std::span<const gameplay::CollisionTriangle> triangles)
    {
        for (const gameplay::CollisionTriangle& tri : triangles)
        {
            if (cover_segments_.size() >= kMaxMissionCoverSegments)
                break;

            const float abx = tri.b.x - tri.a.x;
            const float aby = tri.b.y - tri.a.y;
            const float abz = tri.b.z - tri.a.z;
            const float acx = tri.c.x - tri.a.x;
            const float acy = tri.c.y - tri.a.y;
            const float acz = tri.c.z - tri.a.z;

            const float nx = aby * acz - abz * acy;
            const float ny = abz * acx - abx * acz;
            const float nz = abx * acy - aby * acx;
            const float n_len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (!std::isfinite(n_len) || n_len <= 1.0e-4F)
                continue;

            const float unit_nz = nz / n_len;
            if (std::fabs(unit_nz) > 0.25F)
                continue;

            const float horiz_n_len = std::hypot(nx, ny);
            if (!std::isfinite(horiz_n_len) || horiz_n_len <= 1.0e-4F)
                continue;

            const float min_z = std::min(tri.a.z, std::min(tri.b.z, tri.c.z));
            const float max_z = std::max(tri.a.z, std::max(tri.b.z, tri.c.z));
            const float z_span = max_z - min_z;
            if (z_span < 2.0F)
                continue;

            const std::array<std::pair<asset::Float3IR, asset::Float3IR>, 3> edges{{
                {tri.a, tri.b},
                {tri.b, tri.c},
                {tri.c, tri.a},
            }};
            float best_horiz_len = 0.0F;
            std::pair<asset::Float3IR, asset::Float3IR> best_edge = edges[0];
            for (const auto& edge : edges)
            {
                const float len =
                    std::hypot(edge.second.x - edge.first.x, edge.second.y - edge.first.y);
                if (len > best_horiz_len)
                {
                    best_horiz_len = len;
                    best_edge = edge;
                }
            }
            if (best_horiz_len < 4.0F)
                continue;

            const float cover_z = std::min(max_z, min_z + kMissionPlayerColliderRadius);
            const asset::Float3IR seg_start{
                .x = best_edge.first.x, .y = best_edge.first.y, .z = cover_z};
            const asset::Float3IR seg_end{
                .x = best_edge.second.x, .y = best_edge.second.y, .z = cover_z};
            const gameplay::CoverHeight height = (z_span >= 12.0F)
                                                     ? gameplay::CoverHeight::HighCover
                                                     : gameplay::CoverHeight::LowCover;

            const float hnx = nx / horiz_n_len;
            const float hny = ny / horiz_n_len;
            const std::array<asset::Float3IR, 2> normals{{
                {.x = hnx, .y = hny, .z = 0.0F},
                {.x = -hnx, .y = -hny, .z = 0.0F},
            }};

            for (const asset::Float3IR& normal : normals)
            {
                if (cover_segments_.size() >= kMaxMissionCoverSegments)
                    break;
                if (HasNearDuplicateCoverSegment(seg_start, seg_end, normal))
                    continue;

                cover_segments_.push_back(gameplay::CoverSegment{
                    .id = static_cast<std::uint32_t>(cover_segments_.size() + 1U),
                    .start = seg_start,
                    .end = seg_end,
                    .outward_normal = normal,
                    .height = height,
                });
            }
        }
    }

    [[nodiscard]] bool HasNearDuplicateCoverSegment(
        const asset::Float3IR& start,
        const asset::Float3IR& end,
        const asset::Float3IR& normal) const noexcept
    {
        const float mid_x = 0.5F * (start.x + end.x);
        const float mid_y = 0.5F * (start.y + end.y);
        const float mid_z = 0.5F * (start.z + end.z);
        for (const gameplay::CoverSegment& existing : cover_segments_)
        {
            const float dot =
                existing.outward_normal.x * normal.x + existing.outward_normal.y * normal.y;
            if (dot < 0.95F)
                continue;
            const float emx = 0.5F * (existing.start.x + existing.end.x);
            const float emy = 0.5F * (existing.start.y + existing.end.y);
            const float emz = 0.5F * (existing.start.z + existing.end.z);
            const float dx = mid_x - emx;
            const float dy = mid_y - emy;
            const float dz = mid_z - emz;
            if ((dx * dx + dy * dy + dz * dz) <= 4.0F)
                return true;
        }
        return false;
    }

    void QueryNearbyTriangles(const asset::Float3IR& center, const float pad)
    {
        nearby_triangles_.clear();
        if (bvh_.empty() || !IsFiniteFloat3(center) || !std::isfinite(pad) || !(pad > 0.0F))
            return;

        const asset::Float3IR minimum{
            .x = center.x - pad,
            .y = center.y - pad,
            .z = center.z - pad,
        };
        const asset::Float3IR maximum{
            .x = center.x + pad,
            .y = center.y + pad,
            .z = center.z + pad,
        };
        bvh_.QueryAabb(minimum, maximum, nearby_triangle_indices_);
        const auto all_triangles = bvh_.triangles();
        nearby_triangles_.reserve(nearby_triangle_indices_.size());
        for (const std::uint32_t idx : nearby_triangle_indices_)
        {
            if (idx < all_triangles.size())
                nearby_triangles_.push_back(all_triangles[idx]);
        }
    }

    void TryAppendPopCoverBox(
        const asset::Float3IR& raw_min,
        const asset::Float3IR& raw_max)
    {
        if (pop_cover_boxes_.size() >= kMaxPopCoverBoxes)
            return;
        if (!IsFiniteFloat3(raw_min) || !IsFiniteFloat3(raw_max))
            return;

        const asset::Float3IR box_min{
            .x = std::min(raw_min.x, raw_max.x),
            .y = std::min(raw_min.y, raw_max.y),
            .z = std::min(raw_min.z, raw_max.z),
        };
        const asset::Float3IR box_max{
            .x = std::max(raw_min.x, raw_max.x),
            .y = std::max(raw_min.y, raw_max.y),
            .z = std::max(raw_min.z, raw_max.z),
        };
        const float dx = box_max.x - box_min.x;
        const float dy = box_max.y - box_min.y;
        const float dz = box_max.z - box_min.z;
        if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz))
            return;
        if (dx < kMissionPopCoverMinHoriz || dx > kMissionPopCoverMaxHoriz ||
            dy < kMissionPopCoverMinHoriz || dy > kMissionPopCoverMaxHoriz ||
            dz < kMissionPopCoverMinHeight || dz > kMissionPopCoverMaxHeight)
        {
            return;
        }
        pop_cover_boxes_.push_back(PopCoverBox{.min = box_min, .max = box_max});
    }

    [[nodiscard]] static float HorizontalDistanceToBox(
        const asset::Float3IR& point,
        const PopCoverBox& box) noexcept
    {
        const float clamped_x = std::clamp(point.x, box.min.x, box.max.x);
        const float clamped_y = std::clamp(point.y, box.min.y, box.max.y);
        return std::hypot(point.x - clamped_x, point.y - clamped_y);
    }

    [[nodiscard]] static bool IsOverlappingBoxZ(
        const asset::Float3IR& point,
        const PopCoverBox& box) noexcept
    {
        const float player_z_min = point.z - (kMissionPlayerColliderRadius + 0.5F);
        const float player_z_max = point.z + (kMissionPlayerColliderRadius + 0.5F);
        return box.max.z >= player_z_min && box.min.z <= player_z_max;
    }

    [[nodiscard]] static bool IsSegmentBlockedByPopCoverBox(
        const asset::Float3IR& from,
        const asset::Float3IR& to,
        const PopCoverBox& box) noexcept
    {
        if (!IsFiniteFloat3(from) || !IsFiniteFloat3(to))
            return false;
        const float dx = to.x - from.x;
        const float dy = to.y - from.y;
        float tmin = 0.0F;
        float tmax = 1.0F;
        const auto slab = [&](const float p0, const float d, const float bmin,
                              const float bmax) noexcept -> bool {
            if (std::fabs(d) <= 1.0e-6F)
                return p0 >= bmin && p0 <= bmax;
            float t1 = (bmin - p0) / d;
            float t2 = (bmax - p0) / d;
            if (t1 > t2)
                std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            return tmin <= tmax;
        };
        if (!slab(from.x, dx, box.min.x, box.max.x))
            return false;
        if (!slab(from.y, dy, box.min.y, box.max.y))
            return false;
        return tmax > 0.0F && tmin < 1.0F;
    }

    [[nodiscard]] std::optional<std::uint32_t> FindNearestPopCoverBox(
        const asset::Float3IR& pos,
        const float max_horiz_distance) const noexcept
    {
        if (!IsFiniteFloat3(pos) || !std::isfinite(max_horiz_distance) ||
            max_horiz_distance < 0.0F)
        {
            return std::nullopt;
        }
        std::optional<std::uint32_t> best_index;
        float best_dist = std::numeric_limits<float>::infinity();
        for (std::size_t i = 0U; i < pop_cover_boxes_.size(); ++i)
        {
            const PopCoverBox& box = pop_cover_boxes_[i];
            if (!IsOverlappingBoxZ(pos, box))
                continue;
            const float dist = HorizontalDistanceToBox(pos, box);
            if (std::isfinite(dist) && dist <= max_horiz_distance &&
                (!best_index.has_value() || dist < best_dist))
            {
                best_dist = dist;
                best_index = static_cast<std::uint32_t>(i);
            }
        }
        return best_index;
    }

    [[nodiscard]] bool IsFireBlockedByActiveCover(
        const asset::Float3IR& shooter_pos,
        const asset::Float3IR& target_pos,
        const bool target_crouching) const noexcept
    {
        if (!in_cover_)
            return false;
        if (active_cover_segment_index_.has_value() &&
            *active_cover_segment_index_ < cover_segments_.size())
        {
            return gameplay::IsFireBlockedByCover(
                shooter_pos,
                target_pos,
                cover_segments_[*active_cover_segment_index_],
                target_crouching);
        }
        if (target_crouching && active_pop_cover_box_index_.has_value() &&
            *active_pop_cover_box_index_ < pop_cover_boxes_.size())
        {
            return IsSegmentBlockedByPopCoverBox(
                shooter_pos, target_pos, pop_cover_boxes_[*active_pop_cover_box_index_]);
        }
        return false;
    }

    void UpdatePlayerCover(
        TacticalGameplaySession& session,
        const TacticalStepInput& input,
        const bool toggle_cover_pressed,
        TacticalWorldStepResult& result) noexcept
    {
        if (toggle_cover_pressed)
        {
            if (in_cover_)
            {
                in_cover_ = false;
                active_cover_segment_index_.reset();
                active_pop_cover_box_index_.reset();
                return;
            }
            if (!cover_segments_.empty())
            {
                const auto snap = gameplay::EvaluateCoverSnap(
                    session.character.position,
                    kMissionPlayerColliderRadius,
                    cover_segments_,
                    kMissionCoverSnapMaxDistance);
                if (snap.has_value())
                {
                    session.character.position.x = snap->snap_position.x;
                    session.character.position.y = snap->snap_position.y;
                    session.character.velocity.x = 0.0F;
                    session.character.velocity.y = 0.0F;
                    in_cover_ = true;
                    active_cover_segment_index_ = snap->segment_index;
                    active_pop_cover_box_index_.reset();
                    result.cover_snapped = true;
                    return;
                }
            }
            if (!pop_cover_boxes_.empty())
            {
                if (const auto box_idx = FindNearestPopCoverBox(
                        session.character.position, kMissionPopCoverProximityHoriz))
                {
                    session.character.velocity.x = 0.0F;
                    session.character.velocity.y = 0.0F;
                    in_cover_ = true;
                    active_cover_segment_index_.reset();
                    active_pop_cover_box_index_ = *box_idx;
                    result.cover_snapped = true;
                }
            }
            return;
        }

        if (in_cover_)
        {
            bool release = input.jump_pressed;
            if (!release)
            {
                if (active_cover_segment_index_.has_value())
                {
                    if (*active_cover_segment_index_ >= cover_segments_.size())
                    {
                        release = true;
                    }
                    else
                    {
                        const std::span<const gameplay::CoverSegment> active_seg(
                            &cover_segments_[*active_cover_segment_index_], 1U);
                        const auto still_near = gameplay::EvaluateCoverSnap(
                            session.character.position,
                            kMissionPlayerColliderRadius,
                            active_seg,
                            kMissionCoverBreakDistance);
                        if (!still_near.has_value())
                            release = true;
                    }
                }
                else if (active_pop_cover_box_index_.has_value())
                {
                    if (*active_pop_cover_box_index_ >= pop_cover_boxes_.size())
                    {
                        release = true;
                    }
                    else
                    {
                        const PopCoverBox& box = pop_cover_boxes_[*active_pop_cover_box_index_];
                        const float dist =
                            HorizontalDistanceToBox(session.character.position, box);
                        if (!IsOverlappingBoxZ(session.character.position, box) ||
                            !std::isfinite(dist) || dist > kMissionPopCoverBreakHoriz)
                        {
                            release = true;
                        }
                    }
                }
                else
                {
                    release = true;
                }
            }
            if (release)
            {
                in_cover_ = false;
                active_cover_segment_index_.reset();
                active_pop_cover_box_index_.reset();
            }
        }
    }

    void ResolvePlayerShot(
        const TacticalGameplaySession& session,
        const std::array<float, 3>& aim_forward,
        TacticalWorldStepResult& result) noexcept
    {
        const asset::Float3IR aim_dir = NormalizeDirectionOrDefault(aim_forward);

        float weapon_damage = 22.0F;
        if (const auto equipped =
                gameplay::GetEquippedItem(session.loadout, session.loadout.active_slot))
        {
            if (std::isfinite(equipped->spec.base_damage) && equipped->spec.base_damage > 0.0F)
                weapon_damage = equipped->spec.base_damage;
        }

        float effective_max_range = kMissionHitscanMaxRange;
        if (!bvh_.empty())
        {
            if (const auto wall_hit =
                    bvh_.Raycast(session.character.position, aim_dir, effective_max_range))
            {
                effective_max_range = wall_hit->distance;
            }
        }

        if (!npcs_.empty())
        {
            std::array<asset::Float3IR, kMaxMissionNpcs> positions{};
            std::array<bool, kMaxMissionNpcs> alive{};
            const std::size_t count = std::min(npcs_.size(), kMaxMissionNpcs);
            for (std::size_t i = 0U; i < count; ++i)
            {
                positions[i] = npcs_[i].character.position;
                alive[i] = !npcs_[i].defeated && npcs_[i].health.alive;
            }

            const gameplay::HitscanResult hit = gameplay::ResolveHitscan(
                session.character.position,
                aim_dir,
                std::span<const asset::Float3IR>(positions.data(), count),
                std::span<const bool>(alive.data(), count),
                kMissionNpcHitRadius,
                effective_max_range,
                {});

            if (hit.hit && hit.target < count)
            {
                MissionNpcEntry& target = npcs_[hit.target];
                if (!target.defeated && target.health.alive)
                {
                    const bool was_alive = target.health.alive;
                    target.health = gameplay::ApplyDamageToHealth(target.health, weapon_damage);
                    result.hit_npc = true;
                    result.player_hit_enemy = true;
                    if (was_alive && !target.health.alive)
                    {
                        target.defeated = true;
                        result.defeated_npc = true;
                        result.player_eliminated_enemy = true;
                    }
                    else
                    {
                        AlertNpcToPosition(target, session.character.position, result);
                    }
                }
            }
        }

        // Propagate unsuppressed shot auditory stimulus to live NPCs.
        const gameplay::StealthNoiseEvent shot_noise{
            .kind = gameplay::StealthNoiseKind::UnsuppressedShot,
            .position = session.character.position,
            .radius = kMissionShotNoiseRadius,
            .intensity_scale = 1.0F,
        };
        for (MissionNpcEntry& npc : npcs_)
        {
            if (npc.defeated || !npc.health.alive)
                continue;

            float attenuation = 1.0F;
            if (!bvh_.empty() && IsSegmentOccludedByBvh(
                                     session.character.position, npc.character.position))
            {
                attenuation = kMissionOccludedNoiseAttenuation;
            }

            const gameplay::NoiseStimulusResult stimulus =
                gameplay::EvaluateNoiseStimulus(npc.character.position, shot_noise, attenuation);
            if (stimulus.triggers_investigation)
            {
                AlertNpcToPosition(npc, session.character.position, result);
            }
        }
    }

    static void AlertNpcToPosition(
        MissionNpcEntry& npc,
        const asset::Float3IR& stimulus_position,
        TacticalWorldStepResult& result) noexcept
    {
        npc.ai.last_seen_player_pos = stimulus_position;
        npc.ai.has_last_seen = true;
        if (npc.ai.state == gameplay::NpcState::Patrol)
        {
            npc.ai.state = gameplay::NpcState::Alerted;
            npc.ai.timer = 0.0F;
            if (!npc.was_alerted)
            {
                npc.was_alerted = true;
                result.npc_alerted = true;
            }
        }
        else if (npc.ai.state == gameplay::NpcState::Searching)
        {
            npc.ai.state = gameplay::NpcState::Chasing;
            npc.ai.timer = 0.0F;
        }
    }

    [[nodiscard]] bool IsSegmentOccludedByBvh(
        const asset::Float3IR& from,
        const asset::Float3IR& to) const noexcept
    {
        if (bvh_.empty())
            return false;
        const float dx = to.x - from.x;
        const float dy = to.y - from.y;
        const float dz = to.z - from.z;
        const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!std::isfinite(dist) || dist <= 1.0e-3F)
            return false;
        const asset::Float3IR dir{.x = dx / dist, .y = dy / dist, .z = dz / dist};
        const auto hit = bvh_.Raycast(from, dir, dist - 1.0e-3F);
        return hit.has_value();
    }

    [[nodiscard]] std::optional<asset::Float3IR> NearestAliveNpcPosition() const noexcept
    {
        std::optional<asset::Float3IR> best;
        double best_dist_sq = std::numeric_limits<double>::infinity();
        const asset::Float3IR ref_pos =
            IsFiniteFloat3(last_player_position_) ? last_player_position_ : asset::Float3IR{};
        for (const MissionNpcEntry& npc : npcs_)
        {
            if (npc.defeated || !npc.health.alive || !IsFiniteFloat3(npc.character.position))
                continue;
            const double dx = static_cast<double>(npc.character.position.x) - ref_pos.x;
            const double dy = static_cast<double>(npc.character.position.y) - ref_pos.y;
            const double dz = static_cast<double>(npc.character.position.z) - ref_pos.z;
            const double d2 = dx * dx + dy * dy + dz * dz;
            if (std::isfinite(d2) && (!best.has_value() || d2 < best_dist_sq))
            {
                best_dist_sq = d2;
                best = npc.character.position;
            }
        }
        return best;
    }

    void ApplyNpcDamageToPlayer(
        TacticalGameplaySession& session,
        const float raw_damage) noexcept
    {
        if (!session.health.alive || !std::isfinite(raw_damage) || !(raw_damage > 0.0F))
            return;

        float remaining_health_damage = raw_damage;
        if (player_armor_ > 0U)
        {
            const float armor_available = static_cast<float>(player_armor_);
            const float absorbed = std::min(armor_available, raw_damage);
            const std::uint32_t armor_cost = std::min<std::uint32_t>(
                player_armor_, static_cast<std::uint32_t>(std::ceil(absorbed)));
            player_armor_ -= armor_cost;
            remaining_health_damage = std::max(0.0F, raw_damage - absorbed);
        }

        if (remaining_health_damage > 0.0F)
        {
            session.health =
                gameplay::ApplyDamageToHealth(session.health, remaining_health_damage);
            if (!session.health.alive && mission_graph_.has_value())
                mission_graph_->NotifyPlayerDefeated();
        }
    }

    void UpdateDangerLevel(const float target, const float dt) noexcept
    {
        if (!std::isfinite(dt) || !(dt > 0.0F))
            return;
        const float clean_current =
            std::isfinite(danger_level_) ? std::clamp(danger_level_, 0.0F, 1.0F) : 0.0F;
        const float clean_target =
            std::isfinite(target) ? std::clamp(target, 0.0F, 1.0F) : 0.0F;
        float next = clean_current;
        if (clean_target > clean_current)
        {
            next = std::min(clean_target, clean_current + (kMissionDangerRiseRate * dt));
        }
        else if (clean_target < clean_current)
        {
            next = std::max(clean_target, clean_current - (kMissionDangerDecayRate * dt));
        }
        danger_level_ = std::isfinite(next) ? std::clamp(next, 0.0F, 1.0F) : 0.0F;
    }

    void StepNpcs(
        TacticalGameplaySession& session,
        const float dt,
        TacticalWorldStepResult& result)
    {
        const gameplay::NpcVisionParams vision_params{};
        const gameplay::NpcAwarenessParams awareness_params{};
        bool any_direct_threat = false;
        bool any_indirect_threat = false;

        for (MissionNpcEntry& npc : npcs_)
        {
            if (npc.defeated || !npc.health.alive)
                continue;

            bool sees_player = gameplay::NpcSeesPlayer(
                npc.character.position,
                npc.facing,
                session.character.position,
                vision_params,
                {});

            if (sees_player)
            {
                const asset::Float3IR eye{
                    .x = npc.character.position.x + vision_params.up.x * vision_params.eye_height,
                    .y = npc.character.position.y + vision_params.up.y * vision_params.eye_height,
                    .z = npc.character.position.z + vision_params.up.z * vision_params.eye_height,
                };
                if (IsSegmentOccludedByBvh(eye, session.character.position))
                    sees_player = false;
            }

            if (sees_player && IsFireBlockedByActiveCover(
                                   npc.character.position,
                                   session.character.position,
                                   session.crouching))
            {
                sees_player = false;
            }

            const gameplay::NpcState prev_state = npc.ai.state;
            npc.ai = gameplay::StepNpcAwarenessLoop(
                npc.ai, sees_player, session.character.position, awareness_params, dt);
            if (prev_state == gameplay::NpcState::Patrol &&
                (npc.ai.state == gameplay::NpcState::Alerted ||
                    npc.ai.state == gameplay::NpcState::Chasing))
            {
                if (!npc.was_alerted)
                {
                    npc.was_alerted = true;
                    result.npc_alerted = true;
                }
            }

            asset::Float3IR desired_move{};
            if (gameplay::NpcHoldsPositionToAim(npc.ai.state, sees_player))
            {
                const float dx = session.character.position.x - npc.character.position.x;
                const float dy = session.character.position.y - npc.character.position.y;
                const float len = std::hypot(dx, dy);
                if (std::isfinite(len) && len > 1.0e-4F)
                    npc.facing = {.x = dx / len, .y = dy / len, .z = 0.0F};
            }
            else if (gameplay::NpcPursuing(npc.ai.state) && npc.ai.has_last_seen)
            {
                const gameplay::NpcPatrolPlan plan = gameplay::PlanNpcPursuit(
                    npc.character.position,
                    npc.ai.last_seen_player_pos,
                    kMissionNpcArriveRadius,
                    npc.facing);
                npc.facing = plan.facing;
                desired_move = plan.move;
            }
            else
            {
                const std::array<asset::Float3IR, 2> waypoints{{
                    ToFloat3(npc.patrol_a),
                    ToFloat3(npc.patrol_b),
                }};
                const std::uint32_t target_wp = npc.patrol_to_b ? 1U : 0U;
                const gameplay::NpcPatrolPlan plan = gameplay::PlanNpcPatrol(
                    npc.character.position,
                    waypoints,
                    target_wp,
                    kMissionNpcArriveRadius,
                    npc.facing);
                npc.patrol_to_b = (plan.waypoint == 1U);
                npc.facing = plan.facing;
                desired_move = plan.move;
            }

            const float npc_query_pad =
                kMissionPlayerColliderRadius + (kMissionNpcMoveSpeed * dt) + 8.0F;
            QueryNearbyTriangles(npc.character.position, npc_query_pad);

            gameplay::CharacterControllerParams npc_params{};
            npc_params.move_speed = kMissionNpcMoveSpeed;
            npc_params.gravity = nearby_triangles_.empty() ? 0.0F : 30.0F;
            npc_params.jump_speed = 0.0F;

            const gameplay::CharacterInput npc_input{
                .move = desired_move,
                .jump_requested = false,
            };
            npc.character = gameplay::StepCharacter(
                npc.character, npc_input, npc_params, nearby_triangles_, dt);
            if (nearby_triangles_.empty())
                npc.character.grounded = true;

            const float dx_to_player = session.character.position.x - npc.character.position.x;
            const float dy_to_player = session.character.position.y - npc.character.position.y;
            const float dz_to_player = session.character.position.z - npc.character.position.z;
            const float dist_to_player = std::sqrt(
                dx_to_player * dx_to_player + dy_to_player * dy_to_player +
                dz_to_player * dz_to_player);
            const bool in_weapon_range =
                std::isfinite(dist_to_player) && dist_to_player <= kMissionNpcWeaponRange;
            const bool engaging = session.health.alive &&
                                  (npc.ai.state == gameplay::NpcState::Alerted ||
                                      npc.ai.state == gameplay::NpcState::Chasing) &&
                                  sees_player && in_weapon_range;
            if (engaging)
            {
                any_direct_threat = true;
            }
            else if (npc.ai.state == gameplay::NpcState::Alerted ||
                     npc.ai.state == gameplay::NpcState::Chasing ||
                     npc.ai.state == gameplay::NpcState::Searching)
            {
                any_indirect_threat = true;
            }
            const gameplay::WeaponStep npc_shot =
                gameplay::StepNpcWeapon(npc.weapon, engaging, dt, npc.weapon_params);
            npc.weapon = npc_shot.state;
            if (npc_shot.fired)
            {
                result.npc_fired = true;
                const bool cover_blocked = IsFireBlockedByActiveCover(
                    npc.character.position,
                    session.character.position,
                    session.crouching);
                const asset::Float3IR eye{
                    .x = npc.character.position.x + vision_params.up.x * vision_params.eye_height,
                    .y = npc.character.position.y + vision_params.up.y * vision_params.eye_height,
                    .z = npc.character.position.z + vision_params.up.z * vision_params.eye_height,
                };
                const bool los_clear = !IsSegmentOccludedByBvh(eye, session.character.position);
                if (session.health.alive && los_clear && !cover_blocked &&
                    std::isfinite(dist_to_player) &&
                    dist_to_player <= kMissionNpcDirectHitRange)
                {
                    const float applied_damage = in_cover_
                                                     ? (npc.weapon_params.damage *
                                                           kMissionNpcCoverDamageScale)
                                                     : npc.weapon_params.damage;
                    if (std::isfinite(applied_damage) && applied_damage > 0.0F)
                    {
                        ApplyNpcDamageToPlayer(session, applied_damage);
                        result.player_hit = true;
                    }
                }
            }
        }

        const float threat_target =
            (result.player_hit || any_direct_threat)
                ? 1.0F
                : (any_indirect_threat ? kMissionDangerIndirectTarget : 0.0F);
        UpdateDangerLevel(threat_target, dt);
    }

    void EvaluateActiveTriggers(const asset::Float3IR& player_pos) noexcept
    {
        if (!mission_graph_.has_value())
            return;

        for (MissionTriggerEntry& trigger : triggers_)
        {
            if (trigger.triggered)
                continue;
            const auto state = mission_graph_->StateOf(trigger.objective_id);
            if (!state.has_value() || *state != gameplay::MissionObjectiveState::Active)
                continue;

            const float dx = player_pos.x - trigger.center[0];
            const float dy = player_pos.y - trigger.center[1];
            const float dz = player_pos.z - trigger.center[2];
            const float horiz_dist = std::hypot(dx, dy);
            const float vertical_limit = std::max(trigger.radius, 32.0F);
            if (std::isfinite(horiz_dist) && horiz_dist <= trigger.radius &&
                std::fabs(dz) <= vertical_limit)
            {
                trigger.triggered = true;
                (void)mission_graph_->NotifyZoneReached(trigger.zone_id);
            }
        }
    }

    void StepMissionObjectives(
        TacticalGameplaySession& session,
        const float dt,
        TacticalWorldStepResult& result) noexcept
    {
        if (!mission_graph_.has_value())
        {
            result.active_checkpoint_mask = 0U;
            return;
        }

        const std::uint32_t prev_completed_mask = mission_graph_->CompletedMask();
        const gameplay::MissionOutcome prev_outcome = mission_graph_->Outcome();

        EvaluateActiveTriggers(session.character.position);

        if (const auto neutralize_state = mission_graph_->StateOf(kMissionNeutralizeObjectiveId);
            neutralize_state.has_value() &&
            *neutralize_state == gameplay::MissionObjectiveState::Active &&
            live_npc_count() == 0U)
        {
            (void)mission_graph_->NotifyGroupEliminated(kMissionHostileGroupId);
            // Re-evaluate triggers in case extraction became active while the
            // player is already standing inside the extraction zone.
            EvaluateActiveTriggers(session.character.position);
        }

        (void)mission_graph_->Step(dt);

        result.active_checkpoint_mask = mission_graph_->CheckpointMask();
        result.objective_advanced = (mission_graph_->CompletedMask() != prev_completed_mask);

        const bool now_succeeded =
            (mission_graph_->Outcome() == gameplay::MissionOutcome::Succeeded);
        if (now_succeeded && prev_outcome != gameplay::MissionOutcome::Succeeded)
        {
            result.mission_just_completed = true;
            session.mission_completed = true;
        }
    }

    static void AddReserveAmmoBounded(
        gameplay::InventoryLoadout& loadout,
        const std::uint16_t bonus) noexcept
    {
        for (std::uint8_t i = 0U; i < loadout.count && i < gameplay::kMaxInventoryItems; ++i)
        {
            gameplay::InventoryItem& item = loadout.items[i];
            if (item.spec.max_reserve_ammo == 0U)
                continue;
            const std::uint32_t next =
                static_cast<std::uint32_t>(item.reserve_ammo) + static_cast<std::uint32_t>(bonus);
            item.reserve_ammo = static_cast<std::uint16_t>(
                std::min<std::uint32_t>(next, item.spec.max_reserve_ammo));
        }
    }

    void UpdatePickups(
        TacticalGameplaySession& session,
        TacticalWorldStepResult& result) noexcept
    {
        for (MissionPickupState& pickup : pickups_)
        {
            if (pickup.collected)
                continue;
            const float dx = session.character.position.x - pickup.position.x;
            const float dy = session.character.position.y - pickup.position.y;
            const float dz = session.character.position.z - pickup.position.z;
            const float horiz = std::hypot(dx, dy);
            if (std::isfinite(horiz) && horiz <= kMissionPickupCollectRadius &&
                std::fabs(dz) <= kMissionPlayerColliderRadius + 0.5F)
            {
                pickup.collected = true;
                result.pickup_collected = true;
                if (std::isfinite(session.health.hitpoints))
                {
                    session.health.hitpoints = std::min(
                        kTacticalMaxHitpoints,
                        session.health.hitpoints + kMissionPickupHealAmount);
                }
                const std::uint32_t next_armor =
                    (player_armor_ > kMaxPlayerArmor - kMissionPickupArmorBonus)
                        ? kMaxPlayerArmor
                        : (player_armor_ + kMissionPickupArmorBonus);
                player_armor_ = std::min<std::uint32_t>(kMaxPlayerArmor, next_armor);
                AddReserveAmmoBounded(session.loadout, kMissionPickupAmmoBonus);
            }
        }
    }

    gameplay::SpatialBvh bvh_{};
    std::vector<gameplay::CoverSegment> cover_segments_;
    std::vector<PopCoverBox> pop_cover_boxes_;
    std::vector<MissionNpcEntry> npcs_;
    std::vector<MissionTriggerEntry> triggers_;
    std::vector<MissionPickupState> pickups_;
    std::optional<gameplay::MissionGraphRuntime> mission_graph_{};
    bool in_cover_ = false;
    std::optional<std::uint32_t> active_cover_segment_index_{};
    std::optional<std::uint32_t> active_pop_cover_box_index_{};
    asset::Float3IR last_player_position_{};
    std::uint32_t player_armor_ = kMaxMissionPlayerArmor;
    float danger_level_ = 0.0F;
    bool used_pop_player_spawn_ = false;
    std::size_t nav_linked_npc_count_ = 0U;
    float resolved_initial_yaw_radians_ = 0.0F;
    std::vector<std::uint32_t> nearby_triangle_indices_;
    std::vector<gameplay::CollisionTriangle> nearby_triangles_;
};
} // namespace omega::app
