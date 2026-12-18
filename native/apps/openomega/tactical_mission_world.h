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
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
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
inline constexpr std::size_t kMaxMissionTriggers = 16U;
inline constexpr std::size_t kMaxMissionPickups = 64U;
inline constexpr std::size_t kMaxMissionCoverSegments = 64U;
inline constexpr std::size_t kMaxPopCoverBoxes = 64U;
inline constexpr std::size_t kMaxMissionCollisionTriangles = 262'144U;

inline constexpr std::uint32_t kMissionInfiltrateObjectiveId = 1U;
inline constexpr std::uint32_t kMissionNeutralizeObjectiveId = 2U;
inline constexpr std::uint32_t kMissionExtractObjectiveId = 3U;
inline constexpr std::uint32_t kMissionIntelRelayObjectiveId = 4U;
inline constexpr std::uint32_t kMissionSupplyBonusObjectiveId = 5U;

inline constexpr std::uint32_t kMissionInfiltrateZoneId = 1U;
inline constexpr std::uint32_t kMissionHostileGroupId = 1U;
inline constexpr std::uint32_t kMissionExtractZoneId = 2U;
inline constexpr std::uint32_t kMissionIntelRelayZoneId = 3U;
inline constexpr std::uint32_t kMissionNeutralizeFallbackZoneId = 4U;
inline constexpr std::uint32_t kMissionSupplyBonusId = 1U;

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
inline constexpr float kMissionNpcCoverSearchRadius = 16.0F;
inline constexpr float kMissionNpcCoverArriveRadius = 1.25F;
inline constexpr float kMissionNpcCoverHideDurationSeconds = 1.35F;
inline constexpr float kMissionNpcCoverCycleDurationSeconds = 2.45F;
inline constexpr float kMissionNpcCoverFlankDotThreshold = 0.65F;
inline constexpr float kMissionNpcCoverStandOff = 0.85F;
inline constexpr float kMissionNpcCoverMinPlayerSeparation = 3.5F;
inline constexpr float kMissionNpcCoverBurstCooldownSeconds = 0.30F;
inline constexpr float kMissionNpcMuzzleHeightOffset = 1.45F;
inline constexpr std::uint8_t kMissionNpcCoverBurstShots = 2U;
inline constexpr std::size_t kMaxNpcsPerPopCoverBox = 2U;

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
    std::int16_t cover_box_index = -1;
    bool in_cover = false;
    bool peeking_from_cover = false;
    float cover_cycle_seconds = 0.0F;
    std::uint8_t burst_shots_remaining = 0U;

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
    float fire_cooldown_seconds = 0.0F;
    std::uint32_t shots_hit = 0U;
    std::uint32_t npcs_neutralized = 0U;
    float total_damage_taken = 0.0F;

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
    std::optional<asset::Float3IR> firing_npc_muzzle_pos{};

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

    [[nodiscard]] bool ApplyWeaponSpecs(
        TacticalGameplaySession& session,
        const gameplay::InventoryItemSpec& primary_spec,
        const gameplay::InventoryItemSpec& sidearm_spec) noexcept
    {
        bound_session_.ptr = &session;
        pending_weapon_specs_.reset();
        return session.ConfigureWeaponSpecs(primary_spec, sidearm_spec);
    }

    [[nodiscard]] bool ApplyWeaponSpecs(
        const gameplay::InventoryItemSpec& primary_spec,
        const gameplay::InventoryItemSpec& sidearm_spec) noexcept
    {
        if (bound_session_.ptr != nullptr)
        {
            pending_weapon_specs_.reset();
            return bound_session_.ptr->ConfigureWeaponSpecs(primary_spec, sidearm_spec);
        }
        TacticalGameplaySession probe{};
        probe.Initialize();
        if (!probe.ConfigureWeaponSpecs(primary_spec, sidearm_spec))
            return false;
        pending_weapon_specs_ = PendingWeaponSpecs{
            .primary = primary_spec,
            .sidearm = sidearm_spec,
        };
        return true;
    }

    // Initializes collision, spawn, WPN loadout scaling, NOD-linked NPC patrols,
    // INV pickups, and the multi-stage MissionGraphRuntime dynamically from decoded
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
        bound_session_.ptr = &session;
        pending_weapon_specs_.reset();
        npcs_.clear();
        pickups_.clear();
        pop_cover_boxes_.clear();
        triggers_.clear();
        mission_graph_.reset();
        active_pop_cover_box_index_.reset();
        player_armor_ = kMaxMissionPlayerArmor;
        danger_level_ = 0.0F;
        shots_hit_ = 0U;
        npcs_neutralized_ = 0U;
        total_damage_taken_ = 0.0F;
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

        const bool has_pop_npcs = !npcs_.empty();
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

        // 5. Dynamic multi-stage MissionGraphRuntime DAG from mounted .POP spatial anchors,
        // falling back seamlessly to the 3-stage default graph when distinct anchors are absent.
        if (!TryConfigurePopMissionGraph(pop, spawn, has_pop_npcs))
        {
            std::array<float, 3> infiltrate_point{spawn.x, spawn.y, spawn.z};
            if (!pickups_.empty())
            {
                const asset::Float3IR snapped =
                    SnapAnchorToFloor(pickups_.front().position, spawn, false)
                        .value_or(pickups_.front().position);
                infiltrate_point = {snapped.x, snapped.y, snapped.z};
            }
            else
            {
                for (const auto& inl : pop.instance_links)
                {
                    if (IsFiniteFloat3(inl.position))
                    {
                        const asset::Float3IR snapped =
                            SnapAnchorToFloor(inl.position, spawn, false).value_or(inl.position);
                        infiltrate_point = {snapped.x, snapped.y, snapped.z};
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
    }

    [[nodiscard]] TacticalWorldStepResult StepWorld(
        TacticalGameplaySession& session,
        const TacticalStepInput& input,
        const std::array<float, 3>& aim_forward,
        const bool toggle_cover_pressed)
    {
        bound_session_.ptr = &session;
        if (pending_weapon_specs_.has_value())
        {
            const PendingWeaponSpecs specs = *pending_weapon_specs_;
            pending_weapon_specs_.reset();
            (void)session.ConfigureWeaponSpecs(specs.primary, specs.sidearm);
        }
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
        snapshot.fire_cooldown_seconds =
            (std::isfinite(session.fire_cooldown_seconds) && session.fire_cooldown_seconds > 0.0F)
                ? session.fire_cooldown_seconds
                : 0.0F;
        snapshot.shots_hit = shots_hit_;
        snapshot.npcs_neutralized = npcs_neutralized_;
        snapshot.total_damage_taken =
            (std::isfinite(total_damage_taken_) && total_damage_taken_ > 0.0F)
                ? total_damage_taken_
                : 0.0F;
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
            snapshot.danger_level > 1.0F ||
            !std::isfinite(snapshot.fire_cooldown_seconds) ||
            snapshot.fire_cooldown_seconds < 0.0F ||
            snapshot.fire_cooldown_seconds > gameplay::kMaxFireIntervalSeconds ||
            !std::isfinite(snapshot.total_damage_taken) ||
            snapshot.total_damage_taken < 0.0F)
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
        bound_session_.ptr = &session;
        pending_weapon_specs_.reset();
        session.character = snapshot.character;
        session.health = snapshot.health;
        session.loadout = snapshot.loadout;
        session.shots_fired = snapshot.shots_fired;
        session.reloads = snapshot.reloads;
        session.items_used = snapshot.items_used;
        session.mission_elapsed_ms = snapshot.mission_elapsed_ms;
        session.fire_cooldown_seconds =
            (snapshot.fire_cooldown_seconds > 0.0F) ? snapshot.fire_cooldown_seconds : 0.0F;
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
        shots_hit_ = snapshot.shots_hit;
        npcs_neutralized_ = snapshot.npcs_neutralized;
        total_damage_taken_ =
            (snapshot.total_damage_taken > 0.0F) ? snapshot.total_damage_taken : 0.0F;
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

    [[nodiscard]] std::string_view active_objective_stage_label() const noexcept
    {
        if (mission_graph_.has_value())
        {
            if (mission_graph_->Outcome() == gameplay::MissionOutcome::Succeeded)
                return "COMPLETE";
            if (mission_graph_->Outcome() == gameplay::MissionOutcome::Failed)
                return "FAILED";

            const auto is_active = [&](const std::uint32_t objective_id) noexcept -> bool {
                const auto state = mission_graph_->StateOf(objective_id);
                return state.has_value() &&
                       *state == gameplay::MissionObjectiveState::Active;
            };

            if (is_active(kMissionInfiltrateObjectiveId))
                return "BREACH";
            if (is_active(kMissionNeutralizeObjectiveId))
                return "NEUTRALIZE";
            if (is_active(kMissionIntelRelayObjectiveId))
                return "INTEL RELAY";
            if (is_active(kMissionExtractObjectiveId))
                return "EXTRACT";
        }

        for (const MissionTriggerEntry& trigger : triggers_)
        {
            if (trigger.triggered)
                continue;
            if (trigger.objective_id == kMissionInfiltrateObjectiveId)
                return "BREACH";
            if (trigger.objective_id == kMissionNeutralizeObjectiveId)
                return "NEUTRALIZE";
            if (trigger.objective_id == kMissionIntelRelayObjectiveId)
                return "INTEL RELAY";
            if (trigger.objective_id == kMissionExtractObjectiveId)
                return "EXTRACT";
        }
        if (live_npc_count() > 0U)
            return "NEUTRALIZE";
        return "BREACH";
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

    [[nodiscard]] std::uint32_t shots_hit() const noexcept { return shots_hit_; }

    [[nodiscard]] std::uint32_t npcs_neutralized() const noexcept { return npcs_neutralized_; }

    [[nodiscard]] float total_damage_taken() const noexcept { return total_damage_taken_; }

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

    [[nodiscard]] std::size_t completed_bonus_objective_count() const noexcept
    {
        if (!mission_graph_.has_value())
            return 0U;
        const std::size_t total_completed =
            static_cast<std::size_t>(std::popcount(mission_graph_->CompletedMask()));
        const std::size_t req_completed = mission_graph_->CompletedRequiredCount();
        return total_completed >= req_completed ? (total_completed - req_completed) : 0U;
    }

    [[nodiscard]] std::size_t total_bonus_objective_count() const noexcept
    {
        if (!mission_graph_.has_value())
            return 0U;
        const std::size_t total_nodes = mission_graph_->NodeCount();
        const std::size_t req_nodes = mission_graph_->TotalRequiredCount();
        return total_nodes >= req_nodes ? (total_nodes - req_nodes) : 0U;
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

    [[nodiscard]] bool IsValidNpcEntry(const MissionNpcEntry& npc) const noexcept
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
        if (npc.cover_box_index < -1)
            return false;
        if (npc.cover_box_index >= 0 &&
            static_cast<std::size_t>(npc.cover_box_index) >= pop_cover_boxes_.size())
        {
            return false;
        }
        if (npc.cover_box_index < 0 && (npc.in_cover || npc.peeking_from_cover))
            return false;
        if (!npc.in_cover && npc.peeking_from_cover)
            return false;
        if (npc.defeated &&
            (npc.cover_box_index != -1 || npc.in_cover || npc.peeking_from_cover))
        {
            return false;
        }
        if (!std::isfinite(npc.cover_cycle_seconds) || npc.cover_cycle_seconds < 0.0F ||
            npc.cover_cycle_seconds > kMissionNpcCoverCycleDurationSeconds)
        {
            return false;
        }
        if (npc.burst_shots_remaining > kMissionNpcCoverBurstShots)
            return false;
        return true;
    }

    static void ReleaseNpcCover(MissionNpcEntry& npc) noexcept
    {
        npc.cover_box_index = -1;
        npc.in_cover = false;
        npc.peeking_from_cover = false;
        npc.cover_cycle_seconds = 0.0F;
        npc.burst_shots_remaining = 0U;
    }

    [[nodiscard]] std::optional<asset::Float3IR> SnapAnchorToFloor(
        const asset::Float3IR& raw_pos,
        const asset::Float3IR& spawn,
        const bool require_floor_hit_if_bvh) const noexcept
    {
        if (!IsFiniteFloat3(raw_pos))
            return std::nullopt;

        asset::Float3IR snapped = raw_pos;
        bool hit_floor = false;
        if (!bvh_.empty())
        {
            const asset::Float3IR z_origin{
                .x = raw_pos.x, .y = raw_pos.y, .z = raw_pos.z + 3.0F};
            if (const auto z_hit =
                    bvh_.Raycast(z_origin, {.x = 0.0F, .y = 0.0F, .z = -1.0F}, 16.0F);
                z_hit.has_value() && std::fabs(z_hit->normal.z) > 0.5F)
            {
                const float floor_z = z_origin.z - z_hit->distance;
                if (std::isfinite(floor_z))
                {
                    snapped.z = floor_z + kMissionPlayerColliderRadius;
                    hit_floor = true;
                }
            }
            else
            {
                const asset::Float3IR y_origin{
                    .x = raw_pos.x, .y = raw_pos.y + 3.0F, .z = raw_pos.z};
                if (const auto y_hit =
                        bvh_.Raycast(y_origin, {.x = 0.0F, .y = -1.0F, .z = 0.0F}, 16.0F);
                    y_hit.has_value() && std::fabs(y_hit->normal.y) > 0.5F)
                {
                    const float floor_y = y_origin.y - y_hit->distance;
                    if (std::isfinite(floor_y))
                    {
                        snapped.y = floor_y;
                        hit_floor = true;
                    }
                }
            }
            if (require_floor_hit_if_bvh && !hit_floor)
                return std::nullopt;
        }

        const float horiz_from_spawn = std::hypot(snapped.x - spawn.x, snapped.y - spawn.y);
        const float dz_from_spawn = std::fabs(snapped.z - spawn.z);
        if (!std::isfinite(horiz_from_spawn) || horiz_from_spawn > 2500.0F ||
            !std::isfinite(dz_from_spawn) || dz_from_spawn > 32.0F)
        {
            return std::nullopt;
        }
        return snapped;
    }

    template <typename PopObjectsT>
    [[nodiscard]] bool TryConfigurePopMissionGraph(
        const PopObjectsT& pop,
        const asset::Float3IR& spawn,
        const bool has_pop_npcs)
    {
        static constexpr std::size_t kMaxCandidateAnchors = 64U;
        std::array<std::array<float, 3>, kMaxCandidateAnchors> anchors{};
        std::size_t anchor_count = 0U;

        const auto horiz_dist = [](const std::array<float, 3>& a,
                                   const std::array<float, 3>& b) noexcept -> float {
            return std::hypot(a[0] - b[0], a[1] - b[1]);
        };

        const auto try_push_anchor = [&](const asset::Float3IR& raw,
                                         const bool require_floor_hit) noexcept {
            if (anchor_count >= kMaxCandidateAnchors)
                return;
            const auto snapped = SnapAnchorToFloor(raw, spawn, require_floor_hit);
            if (!snapped.has_value())
                return;
            const std::array<float, 3> arr{snapped->x, snapped->y, snapped->z};
            for (std::size_t i = 0U; i < anchor_count; ++i)
            {
                if (horiz_dist(arr, anchors[i]) < 3.0F)
                    return;
            }
            anchors[anchor_count++] = arr;
        };

        for (const MissionPickupState& pickup : pickups_)
            try_push_anchor(pickup.position, false);

        for (const PopCoverBox& box : pop_cover_boxes_)
        {
            try_push_anchor(
                asset::Float3IR{
                    .x = 0.5F * (box.min.x + box.max.x),
                    .y = 0.5F * (box.min.y + box.max.y),
                    .z = box.min.z + kMissionPlayerColliderRadius,
                },
                false);
        }

        for (const auto& inl : pop.instance_links)
            try_push_anchor(inl.position, false);

        if constexpr (requires { pop.cameras; })
        {
            for (const auto& cam : pop.cameras)
            {
                if constexpr (requires { cam.position(); })
                    try_push_anchor(cam.position(), true);
            }
        }

        for (const auto& node : pop.nav_nodes)
            try_push_anchor(node.position, false);

        for (const auto& npc_spawn : pop.npc_spawns)
            try_push_anchor(npc_spawn.position, false);

        const std::array<float, 3> spawn_arr{spawn.x, spawn.y, spawn.z};
        std::optional<std::size_t> stage1_idx;
        for (std::size_t i = 0U; i < anchor_count; ++i)
        {
            if (horiz_dist(anchors[i], spawn_arr) >= 6.0F)
            {
                stage1_idx = i;
                break;
            }
        }
        if (!stage1_idx.has_value())
            return false;

        std::optional<std::size_t> stage4_idx;
        float farthest_dist = -1.0F;
        for (std::size_t i = 0U; i < anchor_count; ++i)
        {
            if (i == *stage1_idx)
                continue;
            if (horiz_dist(anchors[i], anchors[*stage1_idx]) < 6.0F)
                continue;
            const float d = horiz_dist(anchors[i], spawn_arr);
            if (std::isfinite(d) && d > farthest_dist)
            {
                farthest_dist = d;
                stage4_idx = i;
            }
        }
        if (!stage4_idx.has_value())
            return false;

        const float stage1_spawn_dist = horiz_dist(anchors[*stage1_idx], spawn_arr);
        std::optional<std::size_t> stage3_idx;
        std::optional<std::size_t> fallback_stage3_idx;
        for (std::size_t i = 0U; i < anchor_count; ++i)
        {
            if (i == *stage1_idx || i == *stage4_idx)
                continue;
            const float d_spawn = horiz_dist(anchors[i], spawn_arr);
            if (!std::isfinite(d_spawn) || d_spawn < 6.0F)
                continue;
            if (horiz_dist(anchors[i], anchors[*stage1_idx]) < 10.0F ||
                horiz_dist(anchors[i], anchors[*stage4_idx]) < 6.0F)
            {
                continue;
            }
            if (d_spawn >= stage1_spawn_dist)
            {
                stage3_idx = i;
                break;
            }
            if (!fallback_stage3_idx.has_value())
                fallback_stage3_idx = i;
        }
        if (!stage3_idx.has_value())
            stage3_idx = fallback_stage3_idx;

        std::array<float, 3> stage2_fallback_center{};
        if (!has_pop_npcs)
        {
            const std::array<float, 3>& next_stage =
                stage3_idx.has_value() ? anchors[*stage3_idx] : anchors[*stage4_idx];
            const asset::Float3IR mid_raw{
                .x = 0.5F * (anchors[*stage1_idx][0] + next_stage[0]),
                .y = 0.5F * (anchors[*stage1_idx][1] + next_stage[1]),
                .z = 0.5F * (anchors[*stage1_idx][2] + next_stage[2]),
            };
            const asset::Float3IR mid_snapped =
                SnapAnchorToFloor(mid_raw, spawn, false).value_or(mid_raw);
            stage2_fallback_center = {mid_snapped.x, mid_snapped.y, mid_snapped.z};
        }

        const auto compute_trigger_radius =
            [&](const std::array<float, 3>& center,
                const std::span<const std::array<float, 3>> peers) noexcept -> float {
            float nearest = kMissionDefaultTriggerRadius * 3.0F;
            for (const auto& peer : peers)
            {
                const float d = horiz_dist(center, peer);
                if (std::isfinite(d) && d > 1.0e-3F && d < nearest)
                    nearest = d;
            }
            return std::clamp(0.45F * nearest, 6.0F, kMissionDefaultTriggerRadius);
        };

        std::array<std::array<float, 3>, 4U> active_zone_centers{};
        std::size_t zone_center_count = 0U;
        active_zone_centers[zone_center_count++] = anchors[*stage1_idx];
        if (!has_pop_npcs)
            active_zone_centers[zone_center_count++] = stage2_fallback_center;
        if (stage3_idx.has_value())
            active_zone_centers[zone_center_count++] = anchors[*stage3_idx];
        active_zone_centers[zone_center_count++] = anchors[*stage4_idx];
        const std::span<const std::array<float, 3>> zone_span(
            active_zone_centers.data(), zone_center_count);

        gameplay::MissionGraphDefinition definition{};
        if (!definition.AddNode(gameplay::MissionObjectiveNode{
                .id = kMissionInfiltrateObjectiveId,
                .kind = gameplay::MissionObjectiveKind::ReachZone,
                .target_id = kMissionInfiltrateZoneId,
                .prerequisite_ids = {},
                .prerequisite_count = 0U,
                .required = true,
                .time_limit_seconds = 0.0F,
                .checkpoint_bit = std::uint8_t{0U},
            }))
        {
            return false;
        }

        if (!definition.AddNode(gameplay::MissionObjectiveNode{
                .id = kMissionNeutralizeObjectiveId,
                .kind = has_pop_npcs ? gameplay::MissionObjectiveKind::EliminateGroup
                                     : gameplay::MissionObjectiveKind::ReachZone,
                .target_id = has_pop_npcs ? kMissionHostileGroupId
                                          : kMissionNeutralizeFallbackZoneId,
                .prerequisite_ids = {kMissionInfiltrateObjectiveId, 0U, 0U, 0U},
                .prerequisite_count = 1U,
                .required = true,
                .time_limit_seconds = 0.0F,
                .checkpoint_bit = std::uint8_t{1U},
            }))
        {
            return false;
        }

        if (stage3_idx.has_value())
        {
            if (!definition.AddNode(gameplay::MissionObjectiveNode{
                    .id = kMissionIntelRelayObjectiveId,
                    .kind = gameplay::MissionObjectiveKind::Interact,
                    .target_id = kMissionIntelRelayZoneId,
                    .prerequisite_ids = {kMissionNeutralizeObjectiveId, 0U, 0U, 0U},
                    .prerequisite_count = 1U,
                    .required = true,
                    .time_limit_seconds = 0.0F,
                    .checkpoint_bit = std::uint8_t{2U},
                }))
            {
                return false;
            }
        }

        const std::uint32_t extract_prereq =
            stage3_idx.has_value() ? kMissionIntelRelayObjectiveId : kMissionNeutralizeObjectiveId;
        const std::uint8_t extract_bit =
            stage3_idx.has_value() ? std::uint8_t{3U} : std::uint8_t{2U};
        if (!definition.AddNode(gameplay::MissionObjectiveNode{
                .id = kMissionExtractObjectiveId,
                .kind = gameplay::MissionObjectiveKind::ReachZone,
                .target_id = kMissionExtractZoneId,
                .prerequisite_ids = {extract_prereq, 0U, 0U, 0U},
                .prerequisite_count = 1U,
                .required = true,
                .time_limit_seconds = 0.0F,
                .checkpoint_bit = extract_bit,
            }))
        {
            return false;
        }

        if (!pickups_.empty())
        {
            if (!definition.AddNode(gameplay::MissionObjectiveNode{
                    .id = kMissionSupplyBonusObjectiveId,
                    .kind = gameplay::MissionObjectiveKind::OptionalBonus,
                    .target_id = kMissionSupplyBonusId,
                    .prerequisite_ids = {},
                    .prerequisite_count = 0U,
                    .required = false,
                    .time_limit_seconds = 0.0F,
                    .checkpoint_bit = std::uint8_t{4U},
                }))
            {
                return false;
            }
        }

        auto runtime = gameplay::MissionGraphRuntime::Create(definition);
        if (!runtime)
            return false;

        triggers_.clear();
        triggers_.push_back(MissionTriggerEntry{
            .objective_id = kMissionInfiltrateObjectiveId,
            .zone_id = kMissionInfiltrateZoneId,
            .center = SanitizeArray3(anchors[*stage1_idx]),
            .radius = compute_trigger_radius(anchors[*stage1_idx], zone_span),
            .triggered = false,
        });
        if (!has_pop_npcs)
        {
            triggers_.push_back(MissionTriggerEntry{
                .objective_id = kMissionNeutralizeObjectiveId,
                .zone_id = kMissionNeutralizeFallbackZoneId,
                .center = SanitizeArray3(stage2_fallback_center),
                .radius = compute_trigger_radius(stage2_fallback_center, zone_span),
                .triggered = false,
            });
        }
        if (stage3_idx.has_value())
        {
            triggers_.push_back(MissionTriggerEntry{
                .objective_id = kMissionIntelRelayObjectiveId,
                .zone_id = kMissionIntelRelayZoneId,
                .center = SanitizeArray3(anchors[*stage3_idx]),
                .radius = compute_trigger_radius(anchors[*stage3_idx], zone_span),
                .triggered = false,
            });
        }
        triggers_.push_back(MissionTriggerEntry{
            .objective_id = kMissionExtractObjectiveId,
            .zone_id = kMissionExtractZoneId,
            .center = SanitizeArray3(anchors[*stage4_idx]),
            .radius = compute_trigger_radius(anchors[*stage4_idx], zone_span),
            .triggered = false,
        });
        mission_graph_ = std::move(*runtime);
        return true;
    }

    [[nodiscard]] static asset::Float3IR BoxFaceNormalAtPoint(
        const PopCoverBox& box,
        const asset::Float3IR& pos) noexcept
    {
        const float cx = 0.5F * (box.min.x + box.max.x);
        const float cy = 0.5F * (box.min.y + box.max.y);
        const float hx = std::max(0.25F, 0.5F * (box.max.x - box.min.x));
        const float hy = std::max(0.25F, 0.5F * (box.max.y - box.min.y));
        const float nx = (pos.x - cx) / hx;
        const float ny = (pos.y - cy) / hy;
        if (std::fabs(nx) >= std::fabs(ny))
            return {.x = (nx >= 0.0F) ? 1.0F : -1.0F, .y = 0.0F, .z = 0.0F};
        return {.x = 0.0F, .y = (ny >= 0.0F) ? 1.0F : -1.0F, .z = 0.0F};
    }

    [[nodiscard]] std::optional<asset::Float3IR> ComputeNpcCoverSpotForBox(
        const PopCoverBox& box,
        const asset::Float3IR& player_pos,
        const std::size_t slot_index) const noexcept
    {
        if (!IsFiniteFloat3(player_pos))
            return std::nullopt;
        const float cx = 0.5F * (box.min.x + box.max.x);
        const float cy = 0.5F * (box.min.y + box.max.y);
        const float hx = 0.5F * (box.max.x - box.min.x);
        const float hy = 0.5F * (box.max.y - box.min.y);
        const float away_x = cx - player_pos.x;
        const float away_y = cy - player_pos.y;
        const float away_len = std::hypot(away_x, away_y);
        if (!std::isfinite(away_len) || away_len <= 1.0e-3F)
            return std::nullopt;

        const float lateral_sign = (slot_index % 2U == 0U) ? 0.0F : 0.65F;
        float spot_x = cx;
        float spot_y = cy;
        if (std::fabs(away_x) / std::max(hx, 0.25F) >=
            std::fabs(away_y) / std::max(hy, 0.25F))
        {
            const float sign_x = (away_x >= 0.0F) ? 1.0F : -1.0F;
            spot_x = cx + sign_x * (hx + kMissionNpcCoverStandOff);
            spot_y = cy + std::clamp(lateral_sign, -hy * 0.6F, hy * 0.6F);
        }
        else
        {
            const float sign_y = (away_y >= 0.0F) ? 1.0F : -1.0F;
            spot_y = cy + sign_y * (hy + kMissionNpcCoverStandOff);
            spot_x = cx + std::clamp(lateral_sign, -hx * 0.6F, hx * 0.6F);
        }

        float spot_z = box.min.z + kMissionPlayerColliderRadius;
        if (!bvh_.empty())
        {
            const asset::Float3IR z_origin{.x = spot_x, .y = spot_y, .z = box.max.z + 2.0F};
            if (const auto z_hit =
                    bvh_.Raycast(z_origin, {.x = 0.0F, .y = 0.0F, .z = -1.0F}, 10.0F);
                z_hit.has_value() && std::fabs(z_hit->normal.z) > 0.5F)
            {
                const float floor_z = z_origin.z - z_hit->distance;
                if (std::isfinite(floor_z))
                    spot_z = floor_z + kMissionPlayerColliderRadius;
            }
        }
        const asset::Float3IR spot{.x = spot_x, .y = spot_y, .z = spot_z};
        if (!IsFiniteFloat3(spot))
            return std::nullopt;
        return spot;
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
        asset::Float3IR aim_dir = NormalizeDirectionOrDefault(aim_forward);

        float weapon_damage = 22.0F;
        float weapon_spread_radians = 0.0F;
        float weapon_effective_range = kMissionHitscanMaxRange;
        if (const auto equipped =
                gameplay::GetEquippedItem(session.loadout, session.loadout.active_slot))
        {
            if (std::isfinite(equipped->spec.base_damage) && equipped->spec.base_damage > 0.0F)
                weapon_damage = equipped->spec.base_damage;
            if (std::isfinite(equipped->spec.spread_radians) &&
                equipped->spec.spread_radians > 0.0F)
            {
                weapon_spread_radians =
                    std::min(equipped->spec.spread_radians, gameplay::kMaxSpreadRadians);
            }
            if (std::isfinite(equipped->spec.effective_range) &&
                equipped->spec.effective_range > 0.0F)
            {
                weapon_effective_range = std::clamp(
                    equipped->spec.effective_range, 0.1F, gameplay::kMaxEffectiveRange);
            }
        }

        if (weapon_spread_radians > 0.0F)
        {
            const float effective_spread =
                weapon_spread_radians * ((session.crouching || in_cover_) ? 0.5F : 1.0F);
            const std::uint32_t seed = session.shots_fired * 0x9E3779B9U + 0x85EBCA6BU;
            const std::uint32_t mixed_r = (seed ^ (seed >> 16U)) * 0x7FEB352DU;
            const std::uint32_t mixed_a = ((seed * 1664525U + 1013904223U) ^ (seed >> 13U));
            const float u_r =
                0.25F + 0.75F * (static_cast<float>(mixed_r & 0xFFFFU) / 65535.0F);
            const float angle =
                (static_cast<float>(mixed_a & 0xFFFFU) / 65536.0F) * 6.283185307F;
            const float offset_mag = std::tan(effective_spread) * u_r;

            asset::Float3IR ref_up{.x = 0.0F, .y = 0.0F, .z = 1.0F};
            if (std::fabs(aim_dir.z) > 0.95F)
                ref_up = {.x = 1.0F, .y = 0.0F, .z = 0.0F};
            const float rx = aim_dir.y * ref_up.z - aim_dir.z * ref_up.y;
            const float ry = aim_dir.z * ref_up.x - aim_dir.x * ref_up.z;
            const float rz = aim_dir.x * ref_up.y - aim_dir.y * ref_up.x;
            const float r_len = std::sqrt(rx * rx + ry * ry + rz * rz);
            if (std::isfinite(r_len) && r_len > 1.0e-5F)
            {
                const asset::Float3IR basis_r{
                    .x = rx / r_len, .y = ry / r_len, .z = rz / r_len};
                const asset::Float3IR basis_u{
                    .x = basis_r.y * aim_dir.z - basis_r.z * aim_dir.y,
                    .y = basis_r.z * aim_dir.x - basis_r.x * aim_dir.z,
                    .z = basis_r.x * aim_dir.y - basis_r.y * aim_dir.x,
                };
                const float dx = std::cos(angle) * offset_mag;
                const float dz = std::sin(angle) * offset_mag;
                aim_dir = NormalizeDirectionOrDefault({
                    aim_dir.x + basis_r.x * dx + basis_u.x * dz,
                    aim_dir.y + basis_r.y * dx + basis_u.y * dz,
                    aim_dir.z + basis_r.z * dx + basis_u.z * dz,
                });
            }
        }

        float effective_max_range = weapon_effective_range;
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
                    float applied_damage = weapon_damage;
                    if (target.in_cover && !target.peeking_from_cover &&
                        target.cover_box_index >= 0 &&
                        static_cast<std::size_t>(target.cover_box_index) < pop_cover_boxes_.size())
                    {
                        const PopCoverBox& npc_box =
                            pop_cover_boxes_[static_cast<std::size_t>(target.cover_box_index)];
                        const bool hits_cover_box = IsSegmentBlockedByPopCoverBox(
                            session.character.position, target.character.position, npc_box);
                        const float impact_z =
                            session.character.position.z + aim_dir.z * hit.distance;
                        const bool is_exposed_head =
                            !hits_cover_box &&
                            (impact_z >
                                target.character.position.z + (kMissionNpcHitRadius * 0.65F));
                        if (!is_exposed_head)
                            applied_damage *= kMissionNpcCoverDamageScale;
                    }

                    const bool was_alive = target.health.alive;
                    target.health = gameplay::ApplyDamageToHealth(target.health, applied_damage);
                    result.hit_npc = true;
                    result.player_hit_enemy = true;
                    if (shots_hit_ < std::numeric_limits<std::uint32_t>::max())
                        ++shots_hit_;
                    if (was_alive && !target.health.alive)
                    {
                        target.defeated = true;
                        ReleaseNpcCover(target);
                        result.defeated_npc = true;
                        result.player_eliminated_enemy = true;
                        if (npcs_neutralized_ < std::numeric_limits<std::uint32_t>::max())
                            ++npcs_neutralized_;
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

        const float hp_before =
            std::isfinite(session.health.hitpoints) ? session.health.hitpoints : 0.0F;
        const std::uint32_t armor_before = player_armor_;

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

        const float armor_lost = static_cast<float>(armor_before - player_armor_);
        const float hp_after =
            std::isfinite(session.health.hitpoints) ? session.health.hitpoints : hp_before;
        const float hp_lost = std::max(0.0F, hp_before - hp_after);
        const float actual_damage = armor_lost + hp_lost;
        if (std::isfinite(actual_damage) && actual_damage > 0.0F &&
            std::isfinite(total_damage_taken_))
        {
            const float next_total = total_damage_taken_ + actual_damage;
            if (std::isfinite(next_total))
                total_damage_taken_ = next_total;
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

        for (std::size_t npc_idx = 0U; npc_idx < npcs_.size(); ++npc_idx)
        {
            MissionNpcEntry& npc = npcs_[npc_idx];
            if (npc.defeated || !npc.health.alive)
            {
                if (npc.cover_box_index >= 0 || npc.in_cover || npc.peeking_from_cover)
                    ReleaseNpcCover(npc);
                continue;
            }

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

            const bool suspicious_or_alert =
                (npc.ai.state == gameplay::NpcState::Searching ||
                 npc.ai.state == gameplay::NpcState::Alerted ||
                 npc.ai.state == gameplay::NpcState::Chasing);
            if (!suspicious_or_alert || pop_cover_boxes_.empty())
            {
                if (npc.cover_box_index >= 0 || npc.in_cover || npc.peeking_from_cover)
                    ReleaseNpcCover(npc);
            }
            else
            {
                const auto count_other_occupants =
                    [&](const std::size_t box_index) noexcept -> std::size_t {
                    std::size_t count = 0U;
                    for (std::size_t j = 0U; j < npcs_.size(); ++j)
                    {
                        if (j == npc_idx || npcs_[j].defeated || !npcs_[j].health.alive)
                            continue;
                        if (npcs_[j].cover_box_index == static_cast<std::int16_t>(box_index))
                            ++count;
                    }
                    return count;
                };

                // Validate existing cover claim and release cleanly if player flanks past normal.
                bool released_this_step = false;
                if (npc.cover_box_index >= 0)
                {
                    const auto box_idx = static_cast<std::size_t>(npc.cover_box_index);
                    const bool player_owns_box =
                        in_cover_ && active_pop_cover_box_index_.has_value() &&
                        *active_pop_cover_box_index_ == box_idx;
                    if (box_idx >= pop_cover_boxes_.size() || player_owns_box)
                    {
                        ReleaseNpcCover(npc);
                        released_this_step = true;
                    }
                    else
                    {
                        const PopCoverBox& box = pop_cover_boxes_[box_idx];
                        const float cx = 0.5F * (box.min.x + box.max.x);
                        const float cy = 0.5F * (box.min.y + box.max.y);
                        const float px = session.character.position.x - cx;
                        const float py = session.character.position.y - cy;
                        const float plen = std::hypot(px, py);
                        if (npc.in_cover)
                        {
                            const asset::Float3IR hide_normal =
                                BoxFaceNormalAtPoint(box, npc.character.position);
                            if (std::isfinite(plen) && plen > 1.0e-4F)
                            {
                                const float flank_dot =
                                    (px / plen) * hide_normal.x + (py / plen) * hide_normal.y;
                                if (flank_dot > kMissionNpcCoverFlankDotThreshold)
                                {
                                    ReleaseNpcCover(npc);
                                    released_this_step = true;
                                }
                            }
                        }
                        else if (HorizontalDistanceToBox(session.character.position, box) <
                                 kMissionNpcCoverMinPlayerSeparation)
                        {
                            ReleaseNpcCover(npc);
                            released_this_step = true;
                        }
                    }
                }

                // Search for an unclaimed or lightly shared (max 2 NPCs) nearby INL: PopCoverBox.
                if (!released_this_step && npc.cover_box_index < 0)
                {
                    std::optional<std::size_t> best_box;
                    float best_score = std::numeric_limits<float>::infinity();
                    for (std::size_t i = 0U; i < pop_cover_boxes_.size(); ++i)
                    {
                        if (in_cover_ && active_pop_cover_box_index_.has_value() &&
                            *active_pop_cover_box_index_ == i)
                        {
                            continue;
                        }
                        const PopCoverBox& box = pop_cover_boxes_[i];
                        if (!IsOverlappingBoxZ(npc.character.position, box))
                            continue;
                        const float box_dist = HorizontalDistanceToBox(npc.character.position, box);
                        if (!std::isfinite(box_dist) || box_dist > kMissionNpcCoverSearchRadius)
                            continue;
                        if (HorizontalDistanceToBox(session.character.position, box) <
                            kMissionNpcCoverMinPlayerSeparation)
                        {
                            continue;
                        }
                        const std::size_t occupants = count_other_occupants(i);
                        if (occupants >= kMaxNpcsPerPopCoverBox)
                            continue;
                        const auto spot =
                            ComputeNpcCoverSpotForBox(box, session.character.position, occupants);
                        if (!spot.has_value() ||
                            !IsSegmentBlockedByPopCoverBox(session.character.position, *spot, box))
                        {
                            continue;
                        }
                        const float approach_dist = std::hypot(
                            spot->x - npc.character.position.x,
                            spot->y - npc.character.position.y);
                        const float score =
                            approach_dist + (occupants > 0U ? 4.0F : 0.0F);
                        if (std::isfinite(score) && score < best_score)
                        {
                            best_score = score;
                            best_box = i;
                        }
                    }
                    if (best_box.has_value())
                    {
                        npc.cover_box_index = static_cast<std::int16_t>(*best_box);
                        npc.in_cover = false;
                        npc.peeking_from_cover = false;
                        npc.cover_cycle_seconds = 0.0F;
                        npc.burst_shots_remaining = 0U;
                    }
                }
            }

            const bool was_already_in_cover = (npc.cover_box_index >= 0 && npc.in_cover);
            std::optional<asset::Float3IR> active_cover_spot;
            if (npc.cover_box_index >= 0 &&
                static_cast<std::size_t>(npc.cover_box_index) < pop_cover_boxes_.size())
            {
                std::size_t my_slot = 0U;
                for (std::size_t j = 0U; j < npc_idx; ++j)
                {
                    if (!npcs_[j].defeated && npcs_[j].health.alive &&
                        npcs_[j].cover_box_index == npc.cover_box_index)
                    {
                        ++my_slot;
                    }
                }
                active_cover_spot = ComputeNpcCoverSpotForBox(
                    pop_cover_boxes_[static_cast<std::size_t>(npc.cover_box_index)],
                    session.character.position,
                    my_slot);
                if (!npc.in_cover)
                {
                    if (!active_cover_spot.has_value())
                    {
                        ReleaseNpcCover(npc);
                    }
                    else
                    {
                        const float d = std::hypot(
                            active_cover_spot->x - npc.character.position.x,
                            active_cover_spot->y - npc.character.position.y);
                        if (std::isfinite(d) && d <= kMissionNpcCoverArriveRadius)
                        {
                            npc.in_cover = true;
                            npc.peeking_from_cover = false;
                            npc.cover_cycle_seconds = 0.0F;
                            npc.burst_shots_remaining = 0U;
                        }
                    }
                }
            }

            asset::Float3IR desired_move{};
            if (npc.cover_box_index >= 0)
            {
                if (npc.in_cover)
                {
                    const float dx = session.character.position.x - npc.character.position.x;
                    const float dy = session.character.position.y - npc.character.position.y;
                    const float len = std::hypot(dx, dy);
                    if (std::isfinite(len) && len > 1.0e-4F)
                        npc.facing = {.x = dx / len, .y = dy / len, .z = 0.0F};
                }
                else if (active_cover_spot.has_value())
                {
                    const gameplay::NpcPatrolPlan plan = gameplay::PlanNpcPursuit(
                        npc.character.position,
                        *active_cover_spot,
                        0.25F,
                        npc.facing);
                    npc.facing = plan.facing;
                    desired_move = plan.move;
                }
            }
            else if (gameplay::NpcHoldsPositionToAim(npc.ai.state, sees_player))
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

            if (npc.cover_box_index >= 0 && !npc.in_cover && active_cover_spot.has_value())
            {
                const float d = std::hypot(
                    active_cover_spot->x - npc.character.position.x,
                    active_cover_spot->y - npc.character.position.y);
                if (std::isfinite(d) && d <= kMissionNpcCoverArriveRadius)
                {
                    npc.in_cover = true;
                    npc.peeking_from_cover = false;
                    npc.cover_cycle_seconds = 0.0F;
                    npc.burst_shots_remaining = 0U;
                    const float dx = session.character.position.x - npc.character.position.x;
                    const float dy = session.character.position.y - npc.character.position.y;
                    const float len = std::hypot(dx, dy);
                    if (std::isfinite(len) && len > 1.0e-4F)
                        npc.facing = {.x = dx / len, .y = dy / len, .z = 0.0F};
                }
            }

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

            bool shot_fired = false;
            if (npc.cover_box_index >= 0 && npc.in_cover)
            {
                const bool was_peeking = npc.peeking_from_cover;
                if (was_already_in_cover && std::isfinite(dt) && dt > 0.0F)
                {
                    const float base_cycle =
                        (std::isfinite(npc.cover_cycle_seconds) && npc.cover_cycle_seconds > 0.0F)
                            ? npc.cover_cycle_seconds
                            : 0.0F;
                    float wrapped =
                        std::fmod(base_cycle + dt, kMissionNpcCoverCycleDurationSeconds);
                    if (!std::isfinite(wrapped) || wrapped <= 0.0F)
                        wrapped = 0.0F;
                    npc.cover_cycle_seconds = wrapped;
                }
                const bool now_peeking =
                    (npc.cover_cycle_seconds >= kMissionNpcCoverHideDurationSeconds);
                npc.peeking_from_cover = now_peeking;
                if (!was_peeking && now_peeking)
                {
                    npc.burst_shots_remaining = kMissionNpcCoverBurstShots;
                    npc.weapon.cooldown_seconds = 0.0F;
                }
                else if (was_peeking && !now_peeking)
                {
                    npc.burst_shots_remaining = 0U;
                }

                if (now_peeking)
                {
                    if (engaging)
                        any_direct_threat = true;
                    else
                        any_indirect_threat = true;

                    const gameplay::WeaponParams burst_params{
                        .damage = npc.weapon_params.damage,
                        .aim_up_seconds = 0.0F,
                        .cooldown_seconds = std::min(
                            npc.weapon_params.cooldown_seconds,
                            kMissionNpcCoverBurstCooldownSeconds),
                    };
                    const bool trigger_held = engaging && (npc.burst_shots_remaining > 0U);
                    const gameplay::WeaponStep burst_step =
                        gameplay::StepPlayerWeapon(npc.weapon, trigger_held, dt, burst_params);
                    npc.weapon = burst_step.state;
                    if (burst_step.fired)
                    {
                        if (npc.burst_shots_remaining > 0U)
                            --npc.burst_shots_remaining;
                        shot_fired = true;
                    }
                }
                else
                {
                    any_indirect_threat = true;
                    npc.weapon.aim_seconds = 0.0F;
                    const float cd =
                        (std::isfinite(npc.weapon.cooldown_seconds) &&
                         npc.weapon.cooldown_seconds > dt)
                            ? (npc.weapon.cooldown_seconds - dt)
                            : 0.0F;
                    npc.weapon.cooldown_seconds = cd;
                }
            }
            else
            {
                if (engaging)
                {
                    any_direct_threat = true;
                }
                else if (suspicious_or_alert)
                {
                    any_indirect_threat = true;
                }
                const bool can_fire_while_moving = (npc.cover_box_index < 0);
                const gameplay::WeaponStep npc_shot = gameplay::StepNpcWeapon(
                    npc.weapon, engaging && can_fire_while_moving, dt, npc.weapon_params);
                npc.weapon = npc_shot.state;
                shot_fired = npc_shot.fired;
            }

            if (shot_fired)
            {
                result.npc_fired = true;
                if (!result.firing_npc_muzzle_pos.has_value() &&
                    IsFiniteFloat3(npc.character.position))
                {
                    result.firing_npc_muzzle_pos = asset::Float3IR{
                        .x = npc.character.position.x,
                        .y = npc.character.position.y,
                        .z = npc.character.position.z + kMissionNpcMuzzleHeightOffset,
                    };
                }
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
                (void)mission_graph_->NotifyInteracted(trigger.zone_id);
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

        if (collected_pickup_count() >= 1U)
        {
            if (const auto bonus_state =
                    mission_graph_->StateOf(kMissionSupplyBonusObjectiveId);
                bonus_state.has_value() &&
                *bonus_state == gameplay::MissionObjectiveState::Active)
            {
                (void)mission_graph_->NotifyOptionalBonusCompleted(kMissionSupplyBonusId);
            }
        }

        EvaluateActiveTriggers(session.character.position);

        if (const auto neutralize_state = mission_graph_->StateOf(kMissionNeutralizeObjectiveId);
            neutralize_state.has_value() &&
            *neutralize_state == gameplay::MissionObjectiveState::Active &&
            live_npc_count() == 0U)
        {
            (void)mission_graph_->NotifyGroupEliminated(kMissionHostileGroupId);
            // Re-evaluate triggers in case a downstream stage became active while the
            // player is already standing inside its zone.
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

    struct PendingWeaponSpecs final
    {
        gameplay::InventoryItemSpec primary{};
        gameplay::InventoryItemSpec sidearm{};
    };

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
    std::uint32_t shots_hit_ = 0U;
    std::uint32_t npcs_neutralized_ = 0U;
    float total_damage_taken_ = 0.0F;
    struct TransientSessionBinding final
    {
        TacticalGameplaySession* ptr = nullptr;

        constexpr TransientSessionBinding() noexcept = default;
        constexpr TransientSessionBinding(const TransientSessionBinding&) noexcept : ptr(nullptr) {}
        constexpr TransientSessionBinding(TransientSessionBinding&& other) noexcept : ptr(nullptr)
        {
            other.ptr = nullptr;
        }
        constexpr TransientSessionBinding& operator=(const TransientSessionBinding&) noexcept
        {
            ptr = nullptr;
            return *this;
        }
        constexpr TransientSessionBinding& operator=(TransientSessionBinding&& other) noexcept
        {
            ptr = nullptr;
            other.ptr = nullptr;
            return *this;
        }
    };

    bool used_pop_player_spawn_ = false;
    std::size_t nav_linked_npc_count_ = 0U;
    float resolved_initial_yaw_radians_ = 0.0F;
    TransientSessionBinding bound_session_{};
    std::optional<PendingWeaponSpecs> pending_weapon_specs_{};
    std::vector<std::uint32_t> nearby_triangle_indices_;
    std::vector<gameplay::CollisionTriangle> nearby_triangles_;
};
} // namespace omega::app
