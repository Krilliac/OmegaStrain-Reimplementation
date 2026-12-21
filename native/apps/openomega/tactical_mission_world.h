#pragma once

#include "mounted_ground.h"
#include "pop_door_names.h"
#include "tactical_gameplay_session.h"

#include "omega/gameplay/character_controller.h"
#include "omega/gameplay/combat.h"
#include "omega/gameplay/debrief_objectives.h"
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
inline constexpr std::size_t kMaxMissionDoors = 32U;
inline constexpr std::size_t kMaxMissionLadders = 64U;
inline constexpr float kMissionDoorPadlockMaxHp = 1.0F;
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

inline constexpr float kMissionPlayerColliderRadius = 1.6F;
inline constexpr float kMissionDefaultTriggerRadius = 18.0F;
inline constexpr float kMissionSpawnFloorProbeUp = 3.0F;
inline constexpr float kMissionSpawnFloorExtendedProbeUp = 18.0F;
inline constexpr float kMissionSpawnFloorProbeRange = 24.0F;
inline constexpr float kMissionSpawnFloorExtendedProbeRange = 42.0F;
inline constexpr float kMissionSpawnFloorPreferredMaxDeltaZ = 12.0F;
inline constexpr float kMissionSpawnFloorIdealMaxDeltaZ = 5.0F;
inline constexpr float kMissionSpawnSameLevelMaxStepZ = 0.55F;
inline constexpr float kMissionSpawnWalkableNormalZ = 0.55F;
inline constexpr float kMissionSpawnContinuityRingRadius = 2.2F;
inline constexpr float kMissionSpawnOuterContinuityRingRadius = 3.4F;
inline constexpr float kMissionSpawnEyeHeightAboveFeet = 2.2F;
inline constexpr float kMissionSpawnWaistProbeHeightAboveFeet = 1.2F;
inline constexpr float kMissionSpawnChestProbeHeightAboveFeet = 2.5F;
inline constexpr float kMissionSpawnRadialClearanceDist = 2.0F;
inline constexpr std::uint32_t kMissionSpawnMinOpenRadialDirections = 5U;
inline constexpr float kMissionSpawnCoverBoxOverlapMargin = 0.6F;
inline constexpr float kMissionSpawnSightlineShoulderOffset = 0.55F;
inline constexpr float kMissionSpawnMinWallClearance = 10.0F;
inline constexpr float kMissionSpawnMinSafeYawClearance = 4.5F;
inline constexpr float kMissionSpawnAheadFloorProbeDist = 5.0F;
inline constexpr float kMissionNpcCoverPhaseStaggerStepSeconds = 0.67F;
inline constexpr float kMissionHitscanMaxRange = 400.0F;
inline constexpr float kMissionNpcHitRadius = 6.0F;
inline constexpr float kMissionActorHeight = 5.26F;
inline constexpr float kMissionNpcCoverHeightScale = 0.68F;
static_assert(kMissionActorHeight * kMissionNpcCoverHeightScale >=
              2.0F * kMissionPlayerColliderRadius);
inline constexpr float kMissionNpcMoveSpeed = 24.0F;
inline constexpr float kMissionNpcArriveRadius = 4.0F;
inline constexpr float kMissionActorGravity = 30.0F;
inline constexpr float kMissionLadderClimbSpeed = 18.0F;
inline constexpr float kMissionLadderGrabReachPad = 1.2F;
inline constexpr float kMissionMantleMaxHeight = kMissionActorHeight + 0.1F;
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
inline constexpr float kMissionNpcCoverCloseQuartersBreakDistance = 2.2F;
inline constexpr float kMissionNpcCoverBurstCooldownSeconds = 0.30F;
inline constexpr float kMissionNpcMuzzleHeightOffset = 1.45F;
inline constexpr float kMissionPlayerStandingMuzzleHeightAboveFeet = 4.0F;
inline constexpr float kMissionPlayerCrouchingMuzzleHeightAboveFeet = 3.0F;
inline constexpr float kMissionActorTorsoTargetHeightAboveFeet = 3.2F;
inline constexpr float kMissionActorLosTargetHeightAboveFeet = 3.6F;
inline constexpr std::uint8_t kMissionNpcCoverBurstShots = 2U;
inline constexpr std::size_t kMaxNpcsPerPopCoverBox = 2U;

enum class MissionSightMode : std::uint8_t
{
    Manual,
    TargetLock,
};

enum class MissionNpcAwareness : std::uint8_t
{
    Hidden = 0U,
    Suspicious = 1U,
    Alert = 2U,
};

enum class MissionNpcAnimPose : std::uint8_t
{
    Idle = 0U,
    Patrol = 1U,
    CrouchCover = 2U,
    PeekAimFire = 3U,
    Downed = 4U,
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

    [[nodiscard]] bool is_alive() const noexcept { return !defeated && health.alive; }

    [[nodiscard]] double distance_squared_to(const asset::Float3IR& origin) const noexcept
    {
        const double dx = static_cast<double>(character.position.x) - origin.x;
        const double dy = static_cast<double>(character.position.y) - origin.y;
        const double dz = static_cast<double>(character.position.z) - origin.z;
        return dx * dx + dy * dy + dz * dz;
    }

    [[nodiscard]] float horizontal_speed() const noexcept
    {
        if (!std::isfinite(character.velocity.x) || !std::isfinite(character.velocity.y))
            return 0.0F;
        const float spd = std::hypot(character.velocity.x, character.velocity.y);
        return (std::isfinite(spd) && spd > 0.0F) ? spd : 0.0F;
    }

    [[nodiscard]] bool is_moving(const float min_speed = 0.25F) const noexcept
    {
        return is_alive() && std::isfinite(min_speed) && horizontal_speed() > min_speed;
    }

    [[nodiscard]] bool peeking() const noexcept
    {
        return is_alive() && in_cover && peeking_from_cover;
    }

    [[nodiscard]] bool hiding_in_cover() const noexcept
    {
        return is_alive() && in_cover && !peeking_from_cover;
    }

    [[nodiscard]] float upper_cap_centre_z() const noexcept
    {
        const float height = kMissionActorHeight *
            (hiding_in_cover() ? kMissionNpcCoverHeightScale : 1.0F);
        return character.position.z + (height - 2.0F * kMissionPlayerColliderRadius);
    }

    [[nodiscard]] bool firing() const noexcept
    {
        if (!is_alive())
            return false;
        if (in_cover && peeking_from_cover)
            return true;
        const bool cd_active =
            std::isfinite(weapon.cooldown_seconds) && weapon.cooldown_seconds > 0.0F;
        const bool aim_active =
            std::isfinite(weapon.aim_seconds) && weapon.aim_seconds > 0.0F;
        return cd_active || aim_active;
    }

    [[nodiscard]] MissionNpcAwareness awareness() const noexcept
    {
        if (!is_alive())
            return MissionNpcAwareness::Hidden;
        if (ai.state == gameplay::NpcState::Alerted ||
            ai.state == gameplay::NpcState::Chasing)
        {
            return MissionNpcAwareness::Alert;
        }
        if (ai.state == gameplay::NpcState::Searching)
            return MissionNpcAwareness::Suspicious;
        return MissionNpcAwareness::Hidden;
    }

    [[nodiscard]] MissionNpcAnimPose anim_pose() const noexcept
    {
        if (!is_alive())
            return MissionNpcAnimPose::Downed;
        if (in_cover)
        {
            return peeking_from_cover ? MissionNpcAnimPose::PeekAimFire
                                      : MissionNpcAnimPose::CrouchCover;
        }
        // A guard can advance between shots while maintaining aim. A
        // cooldown alone also survives loss of sight and must not keep
        // a searching guard in the firing pose.
        if (is_moving())
            return std::isfinite(weapon.aim_seconds) && weapon.aim_seconds > 0.0F
                ? MissionNpcAnimPose::PeekAimFire : MissionNpcAnimPose::Patrol;
        if (ai.state == gameplay::NpcState::Alerted ||
            ai.state == gameplay::NpcState::Chasing || firing())
        {
            return MissionNpcAnimPose::PeekAimFire;
        }
        if (ai.state == gameplay::NpcState::Searching)
            return MissionNpcAnimPose::CrouchCover;
        return MissionNpcAnimPose::Idle;
    }

    [[nodiscard]] bool operator==(const MissionNpcEntry&) const = default;
};

using MissionNpcState = MissionNpcEntry;

struct MissionWaypoint final
{
    asset::Float3IR position{};
    std::optional<float> npc_top_z;
    std::uint32_t npc_id = 0U;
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

struct DestructibleDoorBarrier final
{
    std::uint32_t id = 0U;
    std::uint32_t pair_object_id_a = 0U;
    std::uint32_t pair_object_id_b = 0U;
    asset::Float3IR center{};
    asset::Float3IR axis_u{.x = 1.0F, .y = 0.0F, .z = 0.0F};
    asset::Float3IR normal_n{.x = 0.0F, .y = 1.0F, .z = 0.0F};
    float half_span = 2.6F;
    float slab_half_thickness = 1.25F;
    float sill_min_z = 0.0F;
    float head_max_z = 0.0F;
    float padlock_min_z = 0.0F;
    float padlock_max_z = 0.0F;
    float padlock_half_width = 1.20F;
    float padlock_hp = kMissionDoorPadlockMaxHp;
    bool unlocked = false;
    bool opened = false;
    bool is_interact_door = false;
    std::vector<std::uint32_t> blocked_triangle_indices{};

    [[nodiscard]] bool operator==(const DestructibleDoorBarrier&) const = default;
};

struct LadderVolume final
{
    float min_x = 0.0F;
    float max_x = 0.0F;
    float min_y = 0.0F;
    float max_y = 0.0F;
    float base_z = 0.0F;
    float top_z = 0.0F;
    float center_x = 0.0F;
    float center_y = 0.0F;
    std::uint32_t rung_count = 0U;

    [[nodiscard]] bool operator==(const LadderVolume&) const = default;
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
    // The app owns the live look direction. The spawn yaw is separate.
    std::optional<std::array<float, 3>> mounted_aim{};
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
    std::uint32_t opened_door_mask = 0U;

    [[nodiscard]] bool operator==(const TacticalWorldSnapshot&) const = default;
};

// Value-owned endpoints for presentation of one resolved player shot.
// Produced and consumed on the simulation thread, with ordinary value copying.
struct PlayerShotSegment final
{
    asset::Float3IR start{};
    asset::Float3IR end{};

    [[nodiscard]] bool operator==(const PlayerShotSegment&) const = default;
};

struct TacticalWorldStepResult final
{
    TacticalStepResult player_result{};
    bool hit_npc = false;
    bool defeated_npc = false;
    bool player_hit_enemy = false;
    bool player_eliminated_enemy = false;
    bool player_stepped_on_ground = false;
    // Accepted motion before cover snapping. Never carry across frames.
    std::array<float, 2> player_travel{};
    std::optional<PlayerShotSegment> player_shot{};
    bool player_jumped = false;
    bool player_landed = false;
    bool player_recovered = false;
    float player_landing_speed = 0.0F;
    bool npc_alerted = false;
    bool npc_re_alerted = false;
    bool npc_entered_cover = false;
    bool npc_flanked_out_of_cover = false;
    bool npc_suppressed = false;
    bool npc_fired = false;
    bool player_hit = false;
    bool cover_snapped = false;
    bool pickup_collected = false;
    bool objective_advanced = false;
    bool mission_just_completed = false;
    std::uint32_t active_checkpoint_mask = 0U;
    std::optional<asset::Float3IR> firing_npc_muzzle_pos{};
    // Same first firing guard as the simulation muzzle, for this step only.
    std::optional<std::size_t> firing_npc_index{};
    asset::Float3IR firing_npc_endpoint{};
    bool firing_npc_hit_player = false;
    bool door_opened = false;
    std::uint32_t opened_door_id = 0U;

    [[nodiscard]] bool operator==(const TacticalWorldStepResult&) const = default;
};

struct NonSandboxThrowableSplashHit final
{
    std::uint32_t npc_index = 0U;
    float damage_applied = 0.0F;
    float remaining_hp = 0.0F;
    bool neutralized = false;

    [[nodiscard]] bool operator==(const NonSandboxThrowableSplashHit&) const = default;
};

struct NonSandboxThrowableStepResult final
{
    bool spawned = false;
    gameplay::ProjectileHandle spawned_handle{};
    std::uint32_t bounce_count = 0U;
    std::uint32_t detonation_count = 0U;
    std::uint32_t splash_npc_hits = 0U;
    std::uint32_t splash_npc_neutralized = 0U;
    asset::Float3IR launch_origin{};
    asset::Float3IR launch_velocity{};
    float fuse_seconds = 0.0F;
    std::optional<asset::Float3IR> last_bounce_pos{};
    asset::Float3IR last_detonation_pos{};
    bool alerted_npc = false;
    std::array<NonSandboxThrowableSplashHit, 4U> hit_npcs{};
    std::size_t hit_npc_count = 0U;

    [[nodiscard]] bool operator==(const NonSandboxThrowableStepResult&) const = default;
};

// Externally serialized on the owning simulation/UI thread. Heap-allocated by
// callers with tight stack budgets (e.g. via std::unique_ptr).
class TacticalMissionWorld final
{
public:
    static constexpr std::uint32_t kMaxPlayerArmor = kMaxMissionPlayerArmor;

    [[nodiscard]] static constexpr float PlayerColliderRadius() noexcept
    {
        return kMissionPlayerColliderRadius;
    }

    [[nodiscard]] static float DeterministicNpcCoverPhaseOffsetSeconds(
        const std::size_t npc_index) noexcept
    {
        const float raw =
            static_cast<float>(npc_index) * kMissionNpcCoverPhaseStaggerStepSeconds;
        if (!std::isfinite(raw) || raw <= 0.0F)
            return 0.0F;
        const float wrapped = std::fmod(raw, kMissionNpcCoverCycleDurationSeconds);
        return (std::isfinite(wrapped) && wrapped >= 0.0F &&
                wrapped < kMissionNpcCoverCycleDurationSeconds)
                   ? wrapped
                   : 0.0F;
    }

    void BuildCollisionFromSpatialMeshes(const std::span<const asset::SpatialMeshIR> meshes)
    {
        bvh_ = {};
        supported_player_spawn_.reset();
        patrol_recovery_ = {};
        cover_segments_.clear();
        ladders_.clear();
        in_cover_ = false;
        active_cover_segment_index_.reset();
        active_pop_cover_box_index_.reset();
        nearby_triangle_indices_.clear();
        nearby_triangles_.clear();
        doors_.clear();
        exempt_triangle_flags_.clear();
        active_bvh_ = {};
        any_door_opened_ = false;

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
            ExtractLadderVolumesFromTriangles(bvh_.triangles());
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

    void ClearNpcs() noexcept
    {
        npcs_.clear();
        patrol_recovery_ = {};
    }

    [[nodiscard]] static asset::Float3IR PatrolFacing(
        const std::array<float, 3>& start, const std::array<float, 3>& end) noexcept
    {
        const float dx = end[0] - start[0];
        const float dy = end[1] - start[1];
        const float length = std::hypot(dx, dy);
        if (std::isfinite(length) && length > 1.0e-4F)
            return {.x = dx / length, .y = dy / length, .z = 0.0F};
        return {.x = 1.0F, .y = 0.0F, .z = 0.0F};
    }

    // Level-independent checks also run when parsing a slot before mounting its level.
    [[nodiscard]] static bool IsValidNpcSnapshot(const MissionNpcEntry& npc) noexcept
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
        MissionNpcEntry entry{};
        entry.id = static_cast<std::uint32_t>(npcs_.size() + 1U);
        entry.character.position = start_f;
        entry.character.velocity = {};
        entry.character.grounded = true;
        entry.ai = {};
        entry.health = gameplay::HealthState{.hitpoints = clean_health, .alive = true};
        entry.facing = PatrolFacing(clean_start, clean_end);
        entry.patrol_a = clean_start;
        entry.patrol_b = clean_end;
        // Cache only verified starts from this level, never a saved position.
        if (!bvh_.empty() && !patrol_recovery_[npcs_.size()])
        {
            const auto z = SupportedPatrolZ(clean_start[0], clean_start[1], clean_start[2],
                kMissionPlayerColliderRadius + 0.25F);
            if (z && std::fabs(*z - clean_start[2]) <= 0.25F)
                patrol_recovery_[npcs_.size()] = PatrolRecovery{clean_start, false};
        }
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
        projectiles_.Clear();
        throwables_spawned_ = 0U;
        throwable_bounces_ = 0U;
        throwable_detonations_ = 0U;
        throwable_splash_hits_ = 0U;

        BuildCollisionFromSpatialMeshes(spatial_meshes);
        BuildDestructibleDoorsFromPop(pop);

        // 0b. INL: chest-high / prop-sized cover AABBs (bounded to kMaxPopCoverBoxes),
        // populated before PLR: spawn evaluation so spawns embedded in props are penalized.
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

        // 1. Player spawn resolution:
        //    Priority 1: Authoritative player-start NPC: record (handle id 0x0801U).
        //    Priority 2: Non-particle-emitter PLR: record (skipping `.par` particle emitters).
        //    Priority 3: Walkable NOD:/INV: anchor floor fallback or fallback_spawn.
        asset::Float3IR spawn =
            IsFiniteFloat3(fallback_spawn) ? fallback_spawn : asset::Float3IR{};
        bool spawn_has_z_up_floor = false;

        if (const auto* player_npc = FindPrimaryPlayerStartNpcRecord(pop);
            player_npc != nullptr)
        {
            used_pop_player_spawn_ = true;
            spawn = player_npc->position;
            if constexpr (requires {
                              player_npc->has_basis_3x3;
                              player_npc->basis_3x3;
                          })
            {
                if (player_npc->has_basis_3x3)
                {
                    resolved_initial_yaw_radians_ =
                        ExtractSpawnYawFromBasis3x3(player_npc->basis_3x3);
                }
            }

            if (!bvh_.empty())
            {
                // Preserve the authored player-start (x, y) and orientation even in enclosed
                // alleys/corridors; only snap Z locally to the walkable floor beneath (x, y).
                if (const auto floor_z = FindLocalWalkableFloorZ(spawn); floor_z.has_value())
                {
                    spawn.z = *floor_z + kMissionPlayerColliderRadius;
                    spawn_has_z_up_floor = true;
                }
                else
                {
                    const asset::Float3IR y_origin{
                        .x = spawn.x, .y = spawn.y + 2.0F, .z = spawn.z};
                    if (const auto y_hit = bvh_.Raycast(
                            y_origin, {.x = 0.0F, .y = -1.0F, .z = 0.0F}, 8.0F);
                        y_hit.has_value() && std::fabs(y_hit->normal.y) > 0.5F)
                    {
                        const float floor_y = y_origin.y - y_hit->distance;
                        if (std::isfinite(floor_y))
                            spawn.y = floor_y;
                    }
                }
            }
        }
        else
        {
            std::optional<std::size_t> first_finite_plr_idx;
            for (std::size_t i = 0U; i < pop.player_spawns.size(); ++i)
            {
                if (IsFiniteFloat3(pop.player_spawns[i].position) &&
                    !IsParticleEmitterPlayerSpawn(pop.player_spawns[i]))
                {
                    first_finite_plr_idx = i;
                    break;
                }
            }

            if (first_finite_plr_idx.has_value())
            {
                used_pop_player_spawn_ = true;
                const auto& first_plr = pop.player_spawns[*first_finite_plr_idx];
                spawn = first_plr.position;
                resolved_initial_yaw_radians_ = ExtractSpawnYawFromBasis3x3(first_plr.basis_3x3);

                if (!bvh_.empty())
                {
                    std::optional<std::size_t> best_plr_idx;
                    SpawnFloorEvaluation best_plr_ev{};
                    for (std::size_t i = *first_finite_plr_idx; i < pop.player_spawns.size(); ++i)
                    {
                        const auto& plr = pop.player_spawns[i];
                        if (!IsFiniteFloat3(plr.position) || IsParticleEmitterPlayerSpawn(plr))
                            continue;

                        const SpawnFloorEvaluation ev = EvaluateSpawnFloorCandidate(plr.position);
                        if (!ev.hit_walkable_z_floor)
                            continue;

                        if (ev.quality_tier == 0U && !ev.is_enclosed_clutter)
                        {
                            best_plr_idx = i;
                            best_plr_ev = ev;
                            break;
                        }
                        if (!best_plr_idx.has_value() ||
                            IsBetterSpawnFloorEvaluation(ev, best_plr_ev))
                        {
                            best_plr_idx = i;
                            best_plr_ev = ev;
                        }
                    }

                    if (best_plr_idx.has_value())
                    {
                        if (best_plr_ev.is_enclosed_clutter)
                        {
                            if (const auto anchor_ev = FindBestAnchorFloorSpawn(pop);
                                anchor_ev.has_value() && anchor_ev->quality_tier <= 1U &&
                                !anchor_ev->is_enclosed_clutter)
                            {
                                spawn = anchor_ev->resolved_spawn;
                                spawn_has_z_up_floor = true;
                            }
                            else
                            {
                                spawn = best_plr_ev.resolved_spawn;
                                spawn_has_z_up_floor = true;
                                resolved_initial_yaw_radians_ = ExtractSpawnYawFromBasis3x3(
                                    pop.player_spawns[*best_plr_idx].basis_3x3);
                            }
                        }
                        else
                        {
                            spawn = best_plr_ev.resolved_spawn;
                            spawn_has_z_up_floor = true;
                            resolved_initial_yaw_radians_ = ExtractSpawnYawFromBasis3x3(
                                pop.player_spawns[*best_plr_idx].basis_3x3);
                        }
                    }
                    else if (const auto anchor_ev = FindBestAnchorFloorSpawn(pop);
                             anchor_ev.has_value())
                    {
                        spawn = anchor_ev->resolved_spawn;
                        spawn_has_z_up_floor = true;
                    }
                    else
                    {
                        const asset::Float3IR y_origin{
                            .x = spawn.x, .y = spawn.y + 2.0F, .z = spawn.z};
                        if (const auto y_hit = bvh_.Raycast(
                                y_origin, {.x = 0.0F, .y = -1.0F, .z = 0.0F}, 8.0F);
                            y_hit.has_value() && std::fabs(y_hit->normal.y) > 0.5F)
                        {
                            const float floor_y = y_origin.y - y_hit->distance;
                            if (std::isfinite(floor_y))
                                spawn.y = floor_y;
                        }
                    }
                }
            }
            else if (!bvh_.empty())
            {
                // Levels authored without a usable player-start NPC or non-emitter PLR: select
                // the first Tier-0/1 (or best Tier-2) walkable .COL floor across NOD: nav_nodes,
                // then INV: pickups, then fallback_spawn.
                if (const auto anchor_ev = FindBestAnchorFloorSpawn(pop); anchor_ev.has_value())
                {
                    spawn = anchor_ev->resolved_spawn;
                    spawn_has_z_up_floor = true;
                }
                else if (const SpawnFloorEvaluation fb_ev = EvaluateSpawnFloorCandidate(spawn);
                         fb_ev.hit_walkable_z_floor)
                {
                    spawn = fb_ev.resolved_spawn;
                    spawn_has_z_up_floor = true;
                }
            }
        }

        session.Initialize({spawn.x, spawn.y, spawn.z});
        if (spawn_has_z_up_floor)
            supported_player_spawn_ = spawn;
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

        // 3. NPC: spawns with NOD:-linked neighbor patrol waypoints (excluding player-start NPCs).
        for (const auto& npc_spawn : pop.npc_spawns)
        {
            if (npcs_.size() >= kMaxMissionNpcs)
                break;
            if (IsPlayerStartNpcRecord(npc_spawn))
                continue;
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

            auto snapped_start = start;
            auto snapped_end = patrol_end;
            const auto start_z = SnapNpcFloorZ(start);
            const auto end_z = patrol_end == start ? start_z : SnapNpcFloorZ(patrol_end);
            if (start_z)
                snapped_start[2] = *start_z;
            if (end_z)
                snapped_end[2] = *end_z;
            if (!start_z && RepairPatrolStart(snapped_start, snapped_end, end_z.has_value()))
                patrol_recovery_[npcs_.size()] = PatrolRecovery{snapped_start, true};
            AddPatrolNpc(snapped_start, snapped_end, 100.0F);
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

        // 4b. Stagger NPC cover phase offsets across the INL: cover boxes populated in step 0b.
        if (!pop_cover_boxes_.empty())
        {
            for (std::size_t npc_idx = 0U; npc_idx < npcs_.size(); ++npc_idx)
            {
                npcs_[npc_idx].cover_cycle_seconds =
                    DeterministicNpcCoverPhaseOffsetSeconds(npc_idx);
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

        // 6. Sightline & navigable-floor-ahead guard: when Z-up .COL geometry is mounted and the
        //    initial yaw stares into an immediate wall (< 10m) or off an unwalkable deck edge,
        //    re-orient cleanly toward open walkable corridor aligned with mission flow.
        if (!bvh_.empty() && spawn_has_z_up_floor)
        {
            resolved_initial_yaw_radians_ =
                ResolveSafeSpawnYaw(pop, spawn, resolved_initial_yaw_radians_);
        }
    }

    // The presentation can refine a POP start for camera clearance. Call
    // once after that pass, before loading any saved player position.
    void ConfirmPlayerSpawnFloor(const asset::Float3IR& position) noexcept
    {
        const auto floor = RaycastWalkableZFloorDown(position, kMissionPlayerColliderRadius + 0.25F);
        if (floor && std::fabs(floor->distance - kMissionPlayerColliderRadius) <= 0.25F &&
            HasClearFloorHeadroom(position.x, position.y, position.z - floor->distance))
            supported_player_spawn_ = position;
    }

    [[nodiscard]] TacticalWorldStepResult StepWorld(
        TacticalGameplaySession& session,
        const TacticalStepInput& input,
        const std::array<float, 3>& aim_forward,
        const bool toggle_cover_pressed,
        std::optional<asset::Float3IR> sight_point = std::nullopt,
        const MissionSightMode sight_mode = MissionSightMode::Manual)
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

        // 1. Broadphase query around the player and step the kinematic session using
        //    kMissionPlayerColliderRadius (keeping TacticalGameplaySession's standalone
        //    default CharacterControllerParams untouched for unit tests outside TacticalMissionWorld).
        const float player_query_pad =
            kMissionPlayerColliderRadius +
            (kTacticalBaseMoveSpeed * kTacticalSprintSpeedScale * dt) + 8.0F;
        gameplay::CharacterState pre_step_character = session.character;
        QueryActorTriangles(pre_step_character, player_query_pad, dt);
        result.player_result = session.Step(input);
        if (!bvh_.empty())
        {
            // A gap in a mounted level is still subject to gravity. Older saves
            // can report a ground contact even when no surface is in reach.
            if (nearby_triangles_.empty())
                pre_step_character.grounded = false;
            const float fwd = std::isfinite(input.move_forward)
                                  ? std::clamp(input.move_forward, -1.0F, 1.0F)
                                  : 0.0F;
            const float right = std::isfinite(input.move_right)
                                    ? std::clamp(input.move_right, -1.0F, 1.0F)
                                    : 0.0F;
            const float magnitude = std::min(1.0F, std::hypot(right, fwd));
            const float stance_scale =
                session.crouching ? kTacticalCrouchSpeedScale
                                  : (session.sprinting ? kTacticalSprintSpeedScale : 1.0F);
            gameplay::CharacterControllerParams player_params{};
            player_params.radius = kMissionPlayerColliderRadius;
            if (input.jump_pressed && pre_step_character.grounded && !session.crouching)
            {
                // A broadphase candidate can be a wall or a floor well below
                // the feet. Confirm contact before trusting a saved jump flag.
                pre_step_character.grounded = HasPlayerGroundContact(pre_step_character);
            }
            player_params.move_speed = kTacticalBaseMoveSpeed * stance_scale * magnitude;
            player_params.gravity = kMissionActorGravity;
            player_params.jump_speed = 14.0F;
            const gameplay::CharacterInput char_input{
                .move = {.x = right, .y = fwd, .z = 0.0F},
                .jump_requested = input.jump_pressed && !session.crouching,
            };
            bool stepped_on_ladder = false;
            if (!ladders_.empty() && !session.crouching)
            {
                stepped_on_ladder = TryStepOnLadder(
                    pre_step_character, right, fwd, input.jump_pressed, dt, session.character);
            }
            if (!stepped_on_ladder)
            {
                session.character = StepCharacterSubstepped(
                    pre_step_character, char_input, player_params, nearby_triangles_, dt,
                    &collision_bvh());
                if (input.jump_pressed && !session.crouching && magnitude > 0.1F)
                {
                    TryMantleReachableLedge(
                        pre_step_character, right / magnitude, fwd / magnitude, session.character);
                }
            }

            // Leave lower storeys and normal drops alone. Only recover after
            // the entire collider has passed below all mounted geometry.
            if (const auto bounds = bvh_.bounds(); supported_player_spawn_ && bounds &&
                session.character.velocity.z < 0.0F &&
                session.character.position.z + kMissionPlayerColliderRadius < bounds->minimum.z)
            {
                session.character.position = *supported_player_spawn_;
                session.character.velocity = {};
                session.character.grounded = true;
                in_cover_ = false;
                active_cover_segment_index_.reset();
                active_pop_cover_box_index_.reset();
                result.player_recovered = true;
            }
        }
        last_player_position_ = session.character.position;

        // 2. Tactical cover snap / release. Recovery is not walking or landing.
        if (!result.player_recovered)
        {
            result.player_travel = {
                session.character.position.x - pre_step_character.position.x,
                session.character.position.y - pre_step_character.position.y};
            UpdatePlayerCover(session, input, toggle_cover_pressed, result);
            // A cover snap can carry the player beyond the previous floor.
            // Refresh the candidates at the destination before trusting contact.
            if (result.cover_snapped && session.character.grounded && !bvh_.empty() &&
                session.character.position != last_player_position_)
            {
                QueryNearbyTriangles(session.character.position, player_query_pad);
                session.character.grounded = HasPlayerGroundContact(session.character);
            }
        }
        last_player_position_ = session.character.position;

        const float player_horiz_speed =
            std::hypot(session.character.velocity.x, session.character.velocity.y);
        result.player_stepped_on_ground =
            session.character.grounded && std::isfinite(player_horiz_speed) &&
            player_horiz_speed > kMissionGroundStepMinSpeed;
        result.player_jumped =
            pre_step_character.grounded && !session.character.grounded &&
            input.jump_pressed && !session.crouching;
        result.player_landed =
            !result.player_recovered && !pre_step_character.grounded && session.character.grounded;
        if (result.player_landed && std::isfinite(pre_step_character.velocity.z) &&
            pre_step_character.velocity.z < 0.0F)
        {
            result.player_landing_speed = -pre_step_character.velocity.z;
        }

        // 2b. Collect nearby INV: world pickups (bounded heal + reserve ammo).
        UpdatePickups(session, result);

        // 2c. Open nearby interactable framed cell doors (I_Door).
        if (input.interact_pressed && session.health.alive && !doors_.empty())
            TryInteractNearestDoor(session, result);

        // 3. Player hitscan fire (BVH wall-occluded) + auditory alert propagation.
        if (result.player_result.fired)
        {
            ResolvePlayerShot(session, aim_forward, sight_point, sight_mode, result);
        }

        // 4. Advance live NPC vision, awareness, pursuit/patrol, and movement.
        StepNpcs(session, dt, result);

        // 5. Advance trigger zones and the mission objective DAG.
        StepMissionObjectives(session, dt, result);

        return result;
    }

    // [simulation thread; zero-alloc] Applies a replicated remote peer damage
    // event to `npcs_[npc_index]`. Bounds-checked and fail-closed on invalid
    // index, negative/non-finite damage, or already-defeated NPCs. Returns true
    // iff live NPC state changed.
    [[nodiscard]] bool ApplyRemoteNpcDamage(
        const std::size_t npc_index,
        const float damage,
        const bool neutralized) noexcept
    {
        if (npc_index >= npcs_.size())
            return false;
        MissionNpcEntry& target = npcs_[npc_index];
        if (target.defeated || !target.health.alive ||
            !std::isfinite(target.health.hitpoints))
        {
            return false;
        }
        if (!std::isfinite(damage) || damage < 0.0F)
            return false;

        const float clamped_damage = std::clamp(damage, 0.0F, 1000.0F);
        if (clamped_damage <= 0.0F && !neutralized)
            return false;

        const float prev_hp = target.health.hitpoints;
        target.health.hitpoints =
            neutralized ? 0.0F : gameplay::ApplyDamage(prev_hp, clamped_damage);
        if (neutralized || !(target.health.hitpoints > 0.0F))
        {
            target.health.hitpoints = 0.0F;
            target.health.alive = false;
            target.defeated = true;
            ReleaseNpcCover(target);
            if (npcs_neutralized_ < std::numeric_limits<std::uint32_t>::max())
                ++npcs_neutralized_;
            if (mission_graph_.has_value())
            {
                if (const auto neutralize_state =
                        mission_graph_->StateOf(kMissionNeutralizeObjectiveId);
                    neutralize_state.has_value() &&
                    *neutralize_state == gameplay::MissionObjectiveState::Active &&
                    live_npc_count() == 0U)
                {
                    (void)mission_graph_->NotifyGroupEliminated(kMissionHostileGroupId);
                }
            }
            return true;
        }
        return target.health.hitpoints != prev_hp;
    }

    // [simulation thread; zero-alloc] Deterministically completes active
    // MissionGraphRuntime nodes whose checkpoint_bit (or node index fallback)
    // is set in `shared_mask` using a bounded fixed-point loop so chained
    // prerequisites unlock cleanly. Idempotent on repeat calls; returns count
    // of newly completed objective nodes.
    [[nodiscard]] std::size_t SyncSharedObjectiveMask(
        TacticalGameplaySession& session,
        const std::uint32_t shared_mask) noexcept
    {
        if (!mission_graph_.has_value() || shared_mask == 0U ||
            mission_graph_->Outcome() != gameplay::MissionOutcome::InProgress)
        {
            return 0U;
        }

        const auto count = ApplyObjectiveMask(*mission_graph_, triggers_, shared_mask);
        if (mission_graph_->Outcome() == gameplay::MissionOutcome::Succeeded)
            session.mission_completed = true;
        return count;
    }

    // Earlier PC slots stored only the objective bits. Rebuild from the
    // destination's initial graph rather than the live player's progress.
    [[nodiscard]] bool RestoreLegacyObjectives(TacticalWorldSnapshot& snap,
        std::uint32_t mask) const noexcept
    {
        if (!mission_graph_)
            return mask == 0U && !snap.has_mission_graph;
        if (!snap.has_mission_graph)
            return false;
        auto graph = *mission_graph_;
        graph.Reset();
        for (auto& trigger : snap.triggers)
            trigger.triggered = false;
        // Optional nodes must be replayed before the final required node
        // closes the graph to further notifications.
        std::uint32_t bonus = 0;
        for (const auto& node : graph.Nodes())
            if (!node.required && node.checkpoint_bit)
                bonus |= 1U << *node.checkpoint_bit;
        ApplyObjectiveMask(graph, snap.triggers, mask & bonus);
        ApplyObjectiveMask(graph, snap.triggers, mask);
        if (graph.CheckpointMask() != mask)
            return false;
        if (!snap.health.alive)
            graph.NotifyPlayerDefeated();
        snap.mission_checkpoint = graph.CaptureCheckpoint();
        snap.active_checkpoint_mask = mask;
        return true;
    }

private:
    static std::size_t ApplyObjectiveMask(gameplay::MissionGraphRuntime& graph,
        std::span<MissionTriggerEntry> triggers, std::uint32_t shared_mask) noexcept
    {
        const std::uint32_t initial_completed = graph.CompletedMask();
        for (std::size_t pass = 0U; pass < gameplay::kMaxMissionObjectives; ++pass)
        {
            bool progressed = false;
            const std::span<const gameplay::MissionObjectiveNode> nodes =
                graph.Nodes();
            const std::uint32_t active_mask = graph.ActiveMask();
            const std::size_t node_count =
                std::min(nodes.size(), gameplay::kMaxMissionObjectives);

            for (std::size_t i = 0U; i < node_count; ++i)
            {
                const std::uint32_t node_bit =
                    std::uint32_t{1U} << static_cast<std::uint32_t>(i);
                if ((active_mask & node_bit) == 0U)
                    continue;

                const std::uint32_t mask_bit =
                    (nodes[i].checkpoint_bit.has_value() && *nodes[i].checkpoint_bit < 32U)
                        ? (std::uint32_t{1U} << static_cast<std::uint32_t>(*nodes[i].checkpoint_bit))
                        : node_bit;
                if ((shared_mask & mask_bit) == 0U)
                    continue;

                std::size_t completed_now = 0U;
                switch (nodes[i].kind)
                {
                case gameplay::MissionObjectiveKind::ReachZone:
                    completed_now = graph.NotifyZoneReached(nodes[i].target_id);
                    break;
                case gameplay::MissionObjectiveKind::EliminateGroup:
                    completed_now = graph.NotifyGroupEliminated(nodes[i].target_id);
                    break;
                case gameplay::MissionObjectiveKind::Interact:
                    completed_now = graph.NotifyInteracted(nodes[i].target_id);
                    break;
                case gameplay::MissionObjectiveKind::OptionalBonus:
                    completed_now =
                        graph.NotifyOptionalBonusCompleted(nodes[i].target_id);
                    break;
                case gameplay::MissionObjectiveKind::SurviveTimer:
                    if (nodes[i].time_limit_seconds > 0.0F)
                    {
                        const std::uint32_t before = graph.CompletedMask();
                        (void)graph.Step(nodes[i].time_limit_seconds);
                        if ((graph.CompletedMask() & ~before) != 0U)
                            completed_now = 1U;
                    }
                    break;
                }
                if (completed_now > 0U)
                {
                    progressed = true;
                    for (MissionTriggerEntry& trigger : triggers)
                    {
                        if (trigger.objective_id == nodes[i].id)
                            trigger.triggered = true;
                    }
                }
            }

            if (!progressed ||
                graph.Outcome() != gameplay::MissionOutcome::InProgress)
            {
                break;
            }
        }

        const std::uint32_t newly_completed =
            graph.CompletedMask() & ~initial_completed;
        return static_cast<std::size_t>(std::popcount(newly_completed));
    }

public:
    // [simulation thread; zero-alloc] Spawns a visual/audio-only replicated
    // remote co-op throwable (zero damage, zero splash radius).
    [[nodiscard]] std::optional<gameplay::ProjectileHandle> SpawnRemoteThrowable(
        const asset::Float3IR& origin,
        const asset::Float3IR& velocity,
        const float fuse_seconds,
        const std::uint32_t owner_id) noexcept
    {
        if (!IsFiniteFloat3(origin) || !IsFiniteFloat3(velocity))
            return std::nullopt;
        const float safe_fuse =
            (std::isfinite(fuse_seconds) && fuse_seconds > 0.0F)
                ? std::clamp(fuse_seconds, 0.05F, 10.0F)
                : 1.25F;
        return projectiles_.Spawn(gameplay::ProjectileDesc{
            .kind = gameplay::ProjectileKind::ArcingThrowable,
            .position = origin,
            .velocity = velocity,
            .gravity = 24.0F,
            .max_lifetime_seconds = std::max(4.0F, safe_fuse + 1.0F),
            .fuse_seconds = safe_fuse,
            .restitution = 0.45F,
            .max_bounces = 4U,
            .splash_radius = 0.0F,
            .damage = 0.0F,
            .owner_id = owner_id,
        });
    }

    // [simulation thread; zero-alloc] Spawns and steps zero-heap arcing
    // throwables against `bvh_` with bounce/impact distraction noise and
    // BVH-occluded detonation splash damage against live NPCs.
    [[nodiscard]] NonSandboxThrowableStepResult StepThrowables(
        TacticalGameplaySession& session,
        const float dt_seconds,
        const bool throw_pressed,
        const std::array<float, 3>& aim_forward) noexcept
    {
        NonSandboxThrowableStepResult result{};

        if (throw_pressed && session.active && session.health.alive &&
            IsFiniteFloat3(session.character.position))
        {
            const asset::Float3IR fwd = NormalizeDirectionOrDefault(aim_forward);
            const asset::Float3IR launch_origin{
                .x = session.character.position.x +
                     fwd.x * (kMissionPlayerColliderRadius + 0.5F),
                .y = session.character.position.y +
                     fwd.y * (kMissionPlayerColliderRadius + 0.5F),
                .z = session.character.position.z + 1.0F,
            };
            const asset::Float3IR launch_velocity{
                .x = fwd.x * 18.0F,
                .y = fwd.y * 18.0F,
                .z = 10.0F,
            };
            constexpr float kThrowableFuseSeconds = 1.25F;
            if (const auto spawned = projectiles_.Spawn(gameplay::ProjectileDesc{
                    .kind = gameplay::ProjectileKind::ArcingThrowable,
                    .position = launch_origin,
                    .velocity = launch_velocity,
                    .gravity = 24.0F,
                    .max_lifetime_seconds = 4.0F,
                    .fuse_seconds = kThrowableFuseSeconds,
                    .restitution = 0.45F,
                    .max_bounces = 4U,
                    .splash_radius = 12.0F,
                    .damage = 65.0F,
                    .owner_id = 1U,
                }))
            {
                result.spawned = true;
                result.spawned_handle = *spawned;
                result.launch_origin = launch_origin;
                result.launch_velocity = launch_velocity;
                result.fuse_seconds = kThrowableFuseSeconds;
                if (throwables_spawned_ < std::numeric_limits<std::uint32_t>::max())
                    ++throwables_spawned_;
            }
        }

        if (projectiles_.ActiveCount() == 0U || !std::isfinite(dt_seconds) || !(dt_seconds > 0.0F))
            return result;

        const float safe_dt = std::min(dt_seconds, 0.25F);
        std::array<gameplay::ProjectileEvent, 32U> proj_events{};
        const gameplay::SpatialBvh& active = collision_bvh();
        const std::size_t event_count = projectiles_.StepProjectiles(
            safe_dt, active.empty() ? nullptr : &active, proj_events);

        auto propagate_noise = [&](const gameplay::StealthNoiseEvent& noise) noexcept {
            for (MissionNpcEntry& npc : npcs_)
            {
                if (npc.defeated || !npc.health.alive)
                    continue;
                float attenuation = 1.0F;
                const asset::Float3IR npc_los_pos{
                    .x = npc.character.position.x,
                    .y = npc.character.position.y,
                    .z = npc.character.position.z +
                         (kMissionActorLosTargetHeightAboveFeet - kMissionPlayerColliderRadius),
                };
                if (!bvh_.empty() && IsSegmentOccludedByBvh(noise.position, npc_los_pos))
                    attenuation = kMissionOccludedNoiseAttenuation;

                const gameplay::NoiseStimulusResult stimulus =
                    gameplay::EvaluateNoiseStimulus(npc.character.position, noise, attenuation);
                if (stimulus.triggers_investigation)
                {
                    npc.ai.last_seen_player_pos = noise.position;
                    npc.ai.has_last_seen = true;
                    if (npc.ai.state == gameplay::NpcState::Patrol)
                    {
                        npc.ai.state = gameplay::NpcState::Alerted;
                        npc.ai.timer = 0.0F;
                        npc.was_alerted = true;
                        result.alerted_npc = true;
                    }
                    else if (npc.ai.state == gameplay::NpcState::Searching)
                    {
                        npc.ai.state = gameplay::NpcState::Chasing;
                        npc.ai.timer = 0.0F;
                    }
                }
            }
        };

        for (std::size_t e = 0U; e < event_count; ++e)
        {
            const gameplay::ProjectileEvent& ev = proj_events[e];
            const bool is_local = (ev.owner_id == 1U);
            switch (ev.kind)
            {
            case gameplay::ProjectileEventKind::Bounce:
                if (is_local)
                {
                    ++result.bounce_count;
                    result.last_bounce_pos = ev.position;
                    if (throwable_bounces_ < std::numeric_limits<std::uint32_t>::max())
                        ++throwable_bounces_;
                    propagate_noise(gameplay::StealthNoiseEvent{
                        .kind = gameplay::StealthNoiseKind::Impact,
                        .position = ev.position,
                        .radius = gameplay::DefaultNoiseRadius(gameplay::StealthNoiseKind::Impact),
                        .intensity_scale = 1.0F,
                    });
                }
                break;
            case gameplay::ProjectileEventKind::Impact:
                if (is_local)
                {
                    propagate_noise(gameplay::StealthNoiseEvent{
                        .kind = gameplay::StealthNoiseKind::Impact,
                        .position = ev.position,
                        .radius = gameplay::DefaultNoiseRadius(gameplay::StealthNoiseKind::Impact),
                        .intensity_scale = 1.0F,
                    });
                }
                break;
            case gameplay::ProjectileEventKind::Detonated:
            {
                ++result.detonation_count;
                result.last_detonation_pos = ev.position;
                if (is_local && ev.splash_radius > 0.0F)
                {
                    if (throwable_detonations_ < std::numeric_limits<std::uint32_t>::max())
                        ++throwable_detonations_;
                    propagate_noise(gameplay::StealthNoiseEvent{
                        .kind = gameplay::StealthNoiseKind::Distraction,
                        .position = ev.position,
                        .radius = 28.0F,
                        .intensity_scale = 1.0F,
                    });

                    if (!npcs_.empty() && ev.damage > 0.0F)
                    {
                        std::array<asset::Float3IR, kMaxMissionNpcs> npc_positions{};
                        const std::size_t npc_count = std::min(npcs_.size(), kMaxMissionNpcs);
                        for (std::size_t i = 0U; i < npc_count; ++i)
                            npc_positions[i] = npcs_[i].character.position;

                        std::array<gameplay::SplashHit, kMaxMissionNpcs> splash_hits{};
                        const std::size_t splash_count = gameplay::QuerySplashRadius(
                            ev.position,
                            ev.splash_radius,
                            std::span<const asset::Float3IR>(npc_positions.data(), npc_count),
                            active.empty() ? nullptr : &active,
                            splash_hits);

                        for (std::size_t h = 0U; h < splash_count; ++h)
                        {
                            const std::uint32_t idx = splash_hits[h].target_index;
                            if (idx >= npcs_.size())
                                continue;
                            MissionNpcEntry& target = npcs_[idx];
                            if (target.defeated || !target.health.alive)
                                continue;
                            const float applied = ev.damage * splash_hits[h].damage_scale;
                            if (!(applied > 0.0F) || !std::isfinite(applied))
                                continue;

                            const float prev_hp = target.health.hitpoints;
                            target.health = gameplay::ApplyDamageToHealth(target.health, applied);
                            const float dmg_delta = std::max(0.0F, prev_hp - target.health.hitpoints);
                            const bool newly_neutralized = !target.health.alive;
                            if (newly_neutralized)
                            {
                                target.defeated = true;
                                ReleaseNpcCover(target);
                                if (npcs_neutralized_ < std::numeric_limits<std::uint32_t>::max())
                                    ++npcs_neutralized_;
                                ++result.splash_npc_neutralized;
                            }
                            ++result.splash_npc_hits;
                            if (throwable_splash_hits_ < std::numeric_limits<std::uint32_t>::max())
                                ++throwable_splash_hits_;
                            if (result.hit_npc_count < result.hit_npcs.size())
                            {
                                result.hit_npcs[result.hit_npc_count++] =
                                    NonSandboxThrowableSplashHit{
                                        .npc_index = idx,
                                        .damage_applied = dmg_delta,
                                        .remaining_hp = target.health.hitpoints,
                                        .neutralized = newly_neutralized,
                                    };
                            }
                        }

                        if (mission_graph_.has_value())
                        {
                            if (const auto neutralize_state =
                                    mission_graph_->StateOf(kMissionNeutralizeObjectiveId);
                                neutralize_state.has_value() &&
                                *neutralize_state == gameplay::MissionObjectiveState::Active &&
                                live_npc_count() == 0U)
                            {
                                (void)mission_graph_->NotifyGroupEliminated(
                                    kMissionHostileGroupId);
                            }
                            if (mission_graph_->Outcome() == gameplay::MissionOutcome::Succeeded)
                                session.mission_completed = true;
                        }
                    }
                }
                break;
            }
            case gameplay::ProjectileEventKind::Expired:
                break;
            }
        }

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
        snapshot.opened_door_mask = opened_door_mask();
        return snapshot;
    }

    // Fail-closed transactional restore: validates every session, NPC, trigger,
    // cover, and mission-graph invariant BEFORE mutating live state.
    [[nodiscard]] bool RestoreCheckpoint(
        TacticalGameplaySession& session,
        const TacticalWorldSnapshot& snapshot)
    {
        return RestoreCheckpointIf(session, snapshot, []() noexcept { return true; });
    }

    // The caller may need to stage an associated presentation change. Invoke
    // its guard once after validation and allocations, before changing live state.
    template <typename BeforeCommit>
    [[nodiscard]] bool RestoreCheckpointIf(
        TacticalGameplaySession& session, const TacticalWorldSnapshot& snapshot,
        BeforeCommit&& before_commit)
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
            if (!IsValidNpcSnapshot(npc))
                return false;
            if (npc.cover_box_index >= 0 &&
                static_cast<std::size_t>(npc.cover_box_index) >= pop_cover_boxes_.size())
            {
                return false;
            }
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
        if (doors_.size() < 32U && (snapshot.opened_door_mask >> doors_.size()) != 0U)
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
        for (std::size_t i = 0U; i < npcs_copy.size(); ++i)
            RecoverFallenPatrol(i, npcs_copy[i]);
        std::vector<MissionTriggerEntry> triggers_copy = snapshot.triggers;
        std::vector<MissionPickupState> pickups_copy = snapshot.pickups;

        if (!before_commit())
            return false;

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
        for (std::size_t i = 0U; i < doors_.size(); ++i)
        {
            const bool is_open = ((snapshot.opened_door_mask >> i) & 1U) != 0U;
            doors_[i].unlocked = is_open;
            doors_[i].opened = is_open;
            doors_[i].padlock_hp = is_open ? 0.0F : kMissionDoorPadlockMaxHp;
        }
        RefreshDoorExemptions();
        projectiles_.Clear();

        return true;
    }

    [[nodiscard]] std::span<const MissionNpcEntry> npcs() const noexcept { return npcs_; }

    // The lock previews an unspread shot. It never steers the weapon, changes
    // simulation state or keeps a stale index after the line of sight changes.
    [[nodiscard]] std::optional<std::size_t> SelectTargetLock(
        const TacticalGameplaySession& session, const std::array<float, 3>& aim_forward,
        std::optional<asset::Float3IR> sight_point = std::nullopt,
        std::optional<asset::Float3IR> camera_eye = std::nullopt) const noexcept
    {
        constexpr float lock_range = 45.0F;
        if (!session.active || !session.health.alive || !IsFiniteArray3(aim_forward) ||
            !IsFiniteFloat3(session.character.position) || npcs_.empty())
            return std::nullopt;
        const float length = std::hypot(aim_forward[0], aim_forward[1], aim_forward[2]);
        if (!std::isfinite(length) || length <= 1.0e-4F)
            return std::nullopt;

        const auto muzzle = PlayerMuzzle(session);
        const auto forward = NormalizeDirectionOrDefault(aim_forward);
        const auto direction = SightDirection(muzzle, forward, sight_point).value_or(forward);
        float range = lock_range;
        if (const auto item = gameplay::GetEquippedItem(session.loadout, session.loadout.active_slot);
            item && std::isfinite(item->spec.effective_range) && item->spec.effective_range > 0.0F)
            range = std::clamp(item->spec.effective_range, 0.1F, lock_range);
        const auto hit = TracePlayerShot(muzzle, direction, range, /*manual_aim=*/false).npc;
        if (!hit.hit || hit.target >= npcs_.size())
            return std::nullopt;
        const auto& target = npcs_[hit.target];
        if (target.distance_squared_to(session.character.position) > lock_range * lock_range)
            return std::nullopt;
        if (camera_eye)
        {
            auto torso = target.character.position;
            torso.z += kMissionActorTorsoTargetHeightAboveFeet - kMissionPlayerColliderRadius;
            if (!IsFiniteFloat3(*camera_eye) || IsSegmentOccludedByBvh(*camera_eye, torso))
                return std::nullopt;
        }
        return hit.target;
    }

    // Use the objective's 3D distance and break ties by spawn order. Preserve
    // that order among retained contacts so clustered markers keep their bearings.
    [[nodiscard]] std::size_t SelectRadarNpcs(
        const asset::Float3IR& player, std::span<std::size_t> indices) const noexcept
    {
        if (indices.empty())
            return 0U;
        std::array<std::pair<double, std::size_t>, kMaxMissionNpcs> candidates{};
        std::size_t count = 0U;
        for (std::size_t i = 0U; i < npcs_.size(); ++i)
        {
            if (!npcs_[i].is_alive())
                continue;
            const double distance = npcs_[i].distance_squared_to(player);
            if (std::isfinite(distance))
                candidates[count++] = {distance, i};
        }
        const auto kept = std::min(count, indices.size());
        if (kept < count)
            std::partial_sort(candidates.begin(), candidates.begin() + kept, candidates.begin() + count);
        for (std::size_t i = 0U; i < kept; ++i)
            indices[i] = candidates[i].second;
        if (kept < count)
            std::sort(indices.begin(), indices.begin() + kept);
        return kept;
    }

    [[nodiscard]] std::span<const MissionTriggerEntry> triggers() const noexcept
    {
        return triggers_;
    }

    [[nodiscard]] std::span<const gameplay::CoverSegment> cover_segments() const noexcept
    {
        return cover_segments_;
    }

    [[nodiscard]] std::span<const LadderVolume> ladders() const noexcept
    {
        return ladders_;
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

    [[nodiscard]] std::optional<MissionWaypoint> active_objective_waypoint() const noexcept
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
                    return MissionWaypoint{ToFloat3(trigger.center), std::nullopt};
            }

            if (const auto neutralize_state =
                    mission_graph_->StateOf(kMissionNeutralizeObjectiveId);
                neutralize_state.has_value() &&
                *neutralize_state == gameplay::MissionObjectiveState::Active)
            {
                return NearestAliveNpcWaypoint();
            }
        }

        for (const MissionTriggerEntry& trigger : triggers_)
        {
            if (!trigger.triggered && IsFiniteArray3(trigger.center))
                return MissionWaypoint{ToFloat3(trigger.center), std::nullopt};
        }

        return NearestAliveNpcWaypoint();
    }

    [[nodiscard]] std::optional<asset::Float3IR> active_objective_target() const noexcept
    {
        if (const auto waypoint = active_objective_waypoint())
            return waypoint->position;
        return std::nullopt;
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

    [[nodiscard]] const gameplay::SpatialBvh& collision_bvh() const noexcept
    {
        return (any_door_opened_ && !active_bvh_.empty()) ? active_bvh_ : bvh_;
    }
    [[nodiscard]] std::span<const DestructibleDoorBarrier> doors() const noexcept { return doors_; }
    [[nodiscard]] std::uint32_t opened_door_mask() const noexcept
    {
        std::uint32_t mask = 0U;
        const std::size_t n = std::min<std::size_t>(doors_.size(), 32U);
        for (std::size_t i = 0U; i < n; ++i)
        {
            if (doors_[i].opened)
                mask |= (std::uint32_t{1U} << static_cast<std::uint32_t>(i));
        }
        return mask;
    }
    void RegisterFramedCellPortals(
        const std::span<const pop_objects::FramedCellPortalSpec> portals)
    {
        if (bvh_.empty() || portals.empty())
            return;
        const auto all_triangles = bvh_.triangles();
        if (all_triangles.empty())
            return;

        bool added_any = false;
        for (const pop_objects::FramedCellPortalSpec& spec : portals)
        {
            if (doors_.size() >= kMaxMissionDoors)
                break;
            if (spec.portal_id == 0U ||
                !std::isfinite(spec.center[0]) || !std::isfinite(spec.center[1]) ||
                !std::isfinite(spec.center[2]) || !std::isfinite(spec.axis_u[0]) ||
                !std::isfinite(spec.axis_u[1]) || !std::isfinite(spec.normal_n[0]) ||
                !std::isfinite(spec.normal_n[1]) || !std::isfinite(spec.half_span) ||
                !std::isfinite(spec.sill_min_z) || !std::isfinite(spec.head_max_z) ||
                spec.half_span < kMissionPlayerColliderRadius ||
                spec.head_max_z <= spec.sill_min_z)
            {
                continue;
            }
            const float u_len = std::hypot(spec.axis_u[0], spec.axis_u[1]);
            const float n_len = std::hypot(spec.normal_n[0], spec.normal_n[1]);
            if (!(u_len > 0.5F) || !(n_len > 0.5F))
                continue;

            const asset::Float3IR center{spec.center[0], spec.center[1], spec.center[2]};
            const asset::Float3IR axis_u{spec.axis_u[0] / u_len, spec.axis_u[1] / u_len, 0.0F};
            const asset::Float3IR normal_n{
                spec.normal_n[0] / n_len, spec.normal_n[1] / n_len, 0.0F};

            const bool duplicate = std::any_of(doors_.begin(), doors_.end(),
                [&](const DestructibleDoorBarrier& existing) noexcept {
                    return existing.id == spec.portal_id ||
                        (std::fabs(existing.center.x - center.x) < 0.5F &&
                         std::fabs(existing.center.y - center.y) < 0.5F &&
                         std::fabs(existing.center.z - center.z) < 1.0F);
                });
            if (duplicate)
                continue;

            // Require walkable floor on BOTH sides of the framed leaf so solid walls
            // or decorative facade panels never become passable portals.
            const float probe_z = spec.sill_min_z + 2.5F;
            const auto floor_plus = bvh_.Raycast(
                {center.x + normal_n.x * 2.5F, center.y + normal_n.y * 2.5F, probe_z},
                {0.0F, 0.0F, -1.0F}, 6.0F);
            const auto floor_minus = bvh_.Raycast(
                {center.x - normal_n.x * 2.5F, center.y - normal_n.y * 2.5F, probe_z},
                {0.0F, 0.0F, -1.0F}, 6.0F);
            if (!floor_plus || !floor_minus ||
                floor_plus->normal.z < kMissionSpawnWalkableNormalZ ||
                floor_minus->normal.z < kMissionSpawnWalkableNormalZ)
            {
                continue;
            }
            const float z_plus = probe_z - floor_plus->distance;
            const float z_minus = probe_z - floor_minus->distance;
            if (std::fabs(z_plus - spec.sill_min_z) > 1.2F ||
                std::fabs(z_minus - spec.sill_min_z) > 1.2F)
            {
                continue;
            }

            DestructibleDoorBarrier door{};
            door.id = spec.portal_id;
            door.pair_object_id_a = spec.portal_id;
            door.pair_object_id_b = spec.portal_id;
            door.center = center;
            door.axis_u = axis_u;
            door.normal_n = normal_n;
            door.half_span = spec.half_span;
            door.slab_half_thickness = 0.35F;
            door.sill_min_z = spec.sill_min_z;
            door.head_max_z = spec.head_max_z;
            door.padlock_hp = kMissionDoorPadlockMaxHp;
            door.is_interact_door = true;

            const float query_r = door.half_span + door.slab_half_thickness + 0.5F;
            std::vector<std::uint32_t> candidates;
            bvh_.QueryAabb(
                {door.center.x - query_r, door.center.y - query_r, door.sill_min_z - 0.25F},
                {door.center.x + query_r, door.center.y + query_r, door.head_max_z + 0.25F},
                candidates);
            for (const std::uint32_t idx : candidates)
            {
                if (idx >= all_triangles.size())
                    continue;
                const gameplay::CollisionTriangle& tri = all_triangles[idx];
                const asset::Float3IR centroid{
                    .x = (tri.a.x + tri.b.x + tri.c.x) / 3.0F,
                    .y = (tri.a.y + tri.b.y + tri.c.y) / 3.0F,
                    .z = (tri.a.z + tri.b.z + tri.c.z) / 3.0F,
                };
                const float rx = centroid.x - door.center.x;
                const float ry = centroid.y - door.center.y;
                const float du = rx * door.axis_u.x + ry * door.axis_u.y;
                const float dn = rx * door.normal_n.x + ry * door.normal_n.y;
                const float du_a = (tri.a.x - door.center.x) * door.axis_u.x +
                    (tri.a.y - door.center.y) * door.axis_u.y;
                const float du_b = (tri.b.x - door.center.x) * door.axis_u.x +
                    (tri.b.y - door.center.y) * door.axis_u.y;
                const float du_c = (tri.c.x - door.center.x) * door.axis_u.x +
                    (tri.c.y - door.center.y) * door.axis_u.y;
                const float max_abs_du =
                    std::max({std::fabs(du_a), std::fabs(du_b), std::fabs(du_c)});
                if (std::fabs(du) > door.half_span || max_abs_du > door.half_span + 0.25F ||
                    std::fabs(dn) > door.slab_half_thickness ||
                    centroid.z < door.sill_min_z - 0.05F || centroid.z > door.head_max_z + 0.05F)
                {
                    continue;
                }
                const float ex1 = tri.b.x - tri.a.x;
                const float ey1 = tri.b.y - tri.a.y;
                const float ez1 = tri.b.z - tri.a.z;
                const float ex2 = tri.c.x - tri.a.x;
                const float ey2 = tri.c.y - tri.a.y;
                const float ez2 = tri.c.z - tri.a.z;
                const float nx = ey1 * ez2 - ez1 * ey2;
                const float ny = ez1 * ex2 - ex1 * ez2;
                const float nz = ex1 * ey2 - ey1 * ex2;
                const float tri_n_len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (!(tri_n_len > 1.0e-5F))
                    continue;
                if (std::fabs(nz / tri_n_len) >= 0.85F)
                {
                    const float tri_z_min = std::min({tri.a.z, tri.b.z, tri.c.z});
                    const float dn_a = (tri.a.x - door.center.x) * door.normal_n.x +
                        (tri.a.y - door.center.y) * door.normal_n.y;
                    const float dn_b = (tri.b.x - door.center.x) * door.normal_n.x +
                        (tri.b.y - door.center.y) * door.normal_n.y;
                    const float dn_c = (tri.c.x - door.center.x) * door.normal_n.x +
                        (tri.c.y - door.center.y) * door.normal_n.y;
                    const float dn_span =
                        std::max({dn_a, dn_b, dn_c}) - std::min({dn_a, dn_b, dn_c});
                    if (tri_z_min <= door.sill_min_z + 0.05F || dn_span > 0.50F)
                        continue;
                }
                door.blocked_triangle_indices.push_back(idx);
            }
            if (door.blocked_triangle_indices.empty())
                continue;
            std::sort(
                door.blocked_triangle_indices.begin(), door.blocked_triangle_indices.end());
            doors_.push_back(std::move(door));
            added_any = true;
        }
        if (added_any && exempt_triangle_flags_.size() != all_triangles.size())
            exempt_triangle_flags_.assign(all_triangles.size(), std::uint8_t{0U});
    }

    [[nodiscard]] bool IsDoorObjectOpened(const std::uint32_t object_id) const noexcept
    {
        if (object_id == 0U)
            return false;
        for (const DestructibleDoorBarrier& door : doors_)
        {
            if (door.opened &&
                (door.pair_object_id_a == object_id || door.pair_object_id_b == object_id))
            {
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] static bool IsPortalClearForPlayer(
        const DestructibleDoorBarrier& door) noexcept
    {
        return (2.0F * door.half_span) >= (2.0F * kMissionPlayerColliderRadius);
    }
    [[nodiscard]] std::optional<gameplay::SpatialRaycastHit> RaycastActiveBvh(
        const asset::Float3IR& origin,
        const asset::Float3IR& direction,
        const float max_distance) const noexcept
    {
        if (bvh_.empty())
            return std::nullopt;
        if (any_door_opened_)
        {
            if (!active_bvh_.empty())
                return active_bvh_.Raycast(origin, direction, max_distance);
            return bvh_.RaycastFiltered(
                origin, direction, max_distance, &FilterOpenDoorTriangle, this);
        }
        return bvh_.Raycast(origin, direction, max_distance);
    }

    [[nodiscard]] bool in_cover() const noexcept { return in_cover_; }

    [[nodiscard]] std::uint32_t player_armor() const noexcept { return player_armor_; }

    [[nodiscard]] std::uint32_t player_armor_percent() const noexcept { return player_armor_; }

    [[nodiscard]] float danger_level() const noexcept { return danger_level_; }

    [[nodiscard]] std::uint32_t shots_hit() const noexcept { return shots_hit_; }

    [[nodiscard]] std::uint32_t npcs_neutralized() const noexcept { return npcs_neutralized_; }

    [[nodiscard]] float total_damage_taken() const noexcept { return total_damage_taken_; }

    [[nodiscard]] const gameplay::BallisticProjectilePool& projectiles() const noexcept
    {
        return projectiles_;
    }

    [[nodiscard]] std::size_t active_throwable_count() const noexcept
    {
        return projectiles_.ActiveCount();
    }

    [[nodiscard]] std::uint32_t throwables_spawned() const noexcept
    {
        return throwables_spawned_;
    }

    [[nodiscard]] std::uint32_t throwable_bounces() const noexcept
    {
        return throwable_bounces_;
    }

    [[nodiscard]] std::uint32_t throwable_detonations() const noexcept
    {
        return throwable_detonations_;
    }

    [[nodiscard]] std::uint32_t throwable_splash_hits() const noexcept
    {
        return throwable_splash_hits_;
    }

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

    // [any thread; reentrant] Pure read-only partition of live mission graph
    // objectives into Completed (01) vs Failed/Pending (02) buckets for Debrief.
    [[nodiscard]] gameplay::DebriefObjectivePartition BuildDebriefObjectivePartition() const noexcept
    {
        if (!mission_graph_.has_value())
            return {};
        return gameplay::PartitionMissionGraphObjectives(*mission_graph_);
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

    static void ReleaseNpcCover(MissionNpcEntry& npc) noexcept
    {
        npc.cover_box_index = -1;
        npc.in_cover = false;
        npc.peeking_from_cover = false;
        npc.cover_cycle_seconds = 0.0F;
        npc.burst_shots_remaining = 0U;
    }

    [[nodiscard]] static gameplay::CharacterState StepCharacterSubstepped(
        gameplay::CharacterState state,
        const gameplay::CharacterInput& input,
        const gameplay::CharacterControllerParams& params,
        const std::span<const gameplay::CollisionTriangle> triangles,
        const float dt,
        const gameplay::SpatialBvh* const ground_follow_bvh = nullptr) noexcept
    {
        if (triangles.empty() || !std::isfinite(dt) || !(dt > 0.0F) ||
            !std::isfinite(params.radius) || !(params.radius > 0.0F))
        {
            return gameplay::StepCharacter(state, input, params, triangles, dt);
        }

        const float max_step_disp = 0.5F * params.radius;
        const float horiz_disp =
            std::isfinite(params.move_speed) ? (std::fabs(params.move_speed) * dt) : 0.0F;
        const float init_vz =
            std::isfinite(state.velocity.z) ? std::fabs(state.velocity.z) : 0.0F;
        const float jump_vz =
            (input.jump_requested && state.grounded && std::isfinite(params.jump_speed) &&
             params.jump_speed > 0.0F)
                ? std::max(init_vz, params.jump_speed)
                : init_vz;
        const float grav = std::isfinite(params.gravity) ? std::fabs(params.gravity) : 0.0F;
        const float vert_disp = (jump_vz * dt) + (0.5F * grav * dt * dt);
        const float max_disp = std::max(horiz_disp, vert_disp);

        std::uint32_t substeps = 1U;
        if (std::isfinite(max_disp) && max_disp > max_step_disp && max_step_disp > 1.0e-4F)
        {
            const float needed = std::ceil(max_disp / max_step_disp);
            if (std::isfinite(needed) && needed > 1.0F)
            {
                substeps = std::clamp<std::uint32_t>(
                    (needed >= 32.0F) ? 32U : static_cast<std::uint32_t>(needed),
                    1U,
                    32U);
            }
        }

        const float sub_dt = dt / static_cast<float>(substeps);
        for (std::uint32_t s = 0U; s < substeps; ++s)
        {
            const gameplay::CharacterInput sub_input{
                .move = input.move,
                .jump_requested = (s == 0U) && input.jump_requested,
            };
            const gameplay::CharacterState before_sub = state;
            const gameplay::CharacterState stepped_sub =
                gameplay::StepCharacter(before_sub, sub_input, params, triangles, sub_dt);
            state = (ground_follow_bvh != nullptr && !ground_follow_bvh->empty())
                ? KeepMountedGroundContact(
                      *ground_follow_bvh, before_sub, stepped_sub, sub_input, params, triangles)
                : stepped_sub;
        }
        return state;
    }

    static void InitializeNpcCoverCycleForIndex(
        MissionNpcEntry& npc,
        const std::size_t npc_index,
        const bool enter_cover_now) noexcept
    {
        const float phase = DeterministicNpcCoverPhaseOffsetSeconds(npc_index);
        npc.cover_cycle_seconds = phase;
        if (enter_cover_now)
        {
            npc.in_cover = true;
            const bool start_peeking = (phase >= kMissionNpcCoverHideDurationSeconds);
            npc.peeking_from_cover = start_peeking;
            npc.burst_shots_remaining = start_peeking ? kMissionNpcCoverBurstShots : 0U;
            if (start_peeking)
                npc.weapon.cooldown_seconds = 0.0F;
        }
        else
        {
            npc.in_cover = false;
            npc.peeking_from_cover = false;
            npc.burst_shots_remaining = 0U;
        }
    }

    struct SpawnFloorEvaluation final
    {
        asset::Float3IR resolved_spawn{};
        float floor_z = 0.0F;
        float abs_dz = std::numeric_limits<float>::infinity();
        std::uint32_t same_level_support = 0U;
        std::uint32_t open_radial_dirs = 8U;
        bool hit_walkable_z_floor = false;
        bool clear_headroom = false;
        bool is_isolated_prop_top = false;
        bool overlaps_cover_box = false;
        bool is_enclosed_clutter = false;
        std::uint8_t quality_tier = 255U;
    };

    [[nodiscard]] static bool AcceptWalkableZTriangleFilter(
        const void* const context,
        const std::uint32_t triangle_index,
        const float /*u*/,
        const float /*v*/) noexcept
    {
        const auto* const bvh = static_cast<const gameplay::SpatialBvh*>(context);
        if (bvh == nullptr)
            return false;
        const auto tris = bvh->triangles();
        if (triangle_index >= tris.size())
            return false;
        const gameplay::CollisionTriangle& tri = tris[triangle_index];
        const double abx = static_cast<double>(tri.b.x) - tri.a.x;
        const double aby = static_cast<double>(tri.b.y) - tri.a.y;
        const double abz = static_cast<double>(tri.b.z) - tri.a.z;
        const double acx = static_cast<double>(tri.c.x) - tri.a.x;
        const double acy = static_cast<double>(tri.c.y) - tri.a.y;
        const double acz = static_cast<double>(tri.c.z) - tri.a.z;
        const double nx = aby * acz - abz * acy;
        const double ny = abz * acx - abx * acz;
        const double nz = abx * acy - aby * acx;
        const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (!std::isfinite(len) || len <= 1.0e-9)
            return false;
        return (std::fabs(nz) / len) > static_cast<double>(kMissionSpawnWalkableNormalZ);
    }

    [[nodiscard]] std::optional<gameplay::SpatialRaycastHit> RaycastWalkableZFloorDown(
        const asset::Float3IR& origin,
        const float max_distance) const noexcept
    {
        const gameplay::SpatialBvh& active = collision_bvh();
        if (active.empty() || !IsFiniteFloat3(origin) || !std::isfinite(max_distance) ||
            !(max_distance > 0.0F))
        {
            return std::nullopt;
        }
        const auto hit = active.RaycastFiltered(
            origin,
            {.x = 0.0F, .y = 0.0F, .z = -1.0F},
            max_distance,
            &AcceptWalkableZTriangleFilter,
            &active);
        if (!hit.has_value() || !(hit->normal.z > kMissionSpawnWalkableNormalZ))
            return std::nullopt;
        return hit;
    }

    [[nodiscard]] bool HasClearFloorHeadroom(
        const float x,
        const float y,
        const float floor_z) const noexcept
    {
        if (bvh_.empty())
            return true;
        const float min_clearance = std::max(3.2F, 2.0F * kMissionPlayerColliderRadius);
        const auto ceiling_hit = RaycastActiveBvh(
            {.x = x, .y = y, .z = floor_z + 0.25F},
            {.x = 0.0F, .y = 0.0F, .z = 1.0F},
            min_clearance);
        return !ceiling_hit.has_value();
    }

    [[nodiscard]] std::uint32_t CountSameLevelFloorSupport(
        const float cx,
        const float cy,
        const float floor_z,
        const float ring_radius) const noexcept
    {
        static constexpr std::array<std::pair<float, float>, 8U> kRingDirs{{
            {1.0F, 0.0F},
            {0.70710678F, 0.70710678F},
            {0.0F, 1.0F},
            {-0.70710678F, 0.70710678F},
            {-1.0F, 0.0F},
            {-0.70710678F, -0.70710678F},
            {0.0F, -1.0F},
            {0.70710678F, -0.70710678F},
        }};
        std::uint32_t same_level = 0U;
        for (const auto& [dx, dy] : kRingDirs)
        {
            const asset::Float3IR probe{
                .x = cx + dx * ring_radius,
                .y = cy + dy * ring_radius,
                .z = floor_z + 2.5F,
            };
            if (const auto hit = RaycastWalkableZFloorDown(probe, 8.0F))
            {
                const float ring_fz = probe.z - hit->distance;
                if (std::isfinite(ring_fz) &&
                    std::fabs(ring_fz - floor_z) <= kMissionSpawnSameLevelMaxStepZ)
                {
                    ++same_level;
                }
            }
        }
        return same_level;
    }

    // [simulation thread; reentrant; zero-alloc] Counts how many of the 8 horizontal
    // cardinal/diagonal directions are clear of .COL geometry at waist (floor_z + 1.2)
    // and chest (floor_z + 2.5) height out to kMissionSpawnRadialClearanceDist.
    [[nodiscard]] std::uint32_t CountOpenRadialDirections(
        const float cx,
        const float cy,
        const float floor_z) const noexcept
    {
        if (bvh_.empty())
            return 8U;
        static constexpr std::array<std::pair<float, float>, 8U> kRadialDirs{{
            {1.0F, 0.0F},
            {0.70710678F, 0.70710678F},
            {0.0F, 1.0F},
            {-0.70710678F, 0.70710678F},
            {-1.0F, 0.0F},
            {-0.70710678F, -0.70710678F},
            {0.0F, -1.0F},
            {0.70710678F, -0.70710678F},
        }};
        const asset::Float3IR waist_origin{
            .x = cx, .y = cy, .z = floor_z + kMissionSpawnWaistProbeHeightAboveFeet};
        const asset::Float3IR chest_origin{
            .x = cx, .y = cy, .z = floor_z + kMissionSpawnChestProbeHeightAboveFeet};
        std::uint32_t open_dirs = 0U;
        for (const auto& [dx, dy] : kRadialDirs)
        {
            const asset::Float3IR dir{.x = dx, .y = dy, .z = 0.0F};
            const bool waist_blocked =
                bvh_.Raycast(waist_origin, dir, kMissionSpawnRadialClearanceDist).has_value();
            if (waist_blocked)
                continue;
            const bool chest_blocked =
                bvh_.Raycast(chest_origin, dir, kMissionSpawnRadialClearanceDist).has_value();
            if (!chest_blocked)
                ++open_dirs;
        }
        return open_dirs;
    }

    // [simulation thread; reentrant; zero-alloc] Returns true if a candidate spawn
    // footprint overlaps any mounted INL: cover/prop AABB horizontally and vertically.
    [[nodiscard]] bool OverlapsPopCoverBox(
        const float cx,
        const float cy,
        const float floor_z) const noexcept
    {
        const float margin = kMissionSpawnCoverBoxOverlapMargin;
        const float actor_top_z = floor_z + 3.2F;
        for (const PopCoverBox& box : pop_cover_boxes_)
        {
            if (cx >= (box.min.x - margin) && cx <= (box.max.x + margin) &&
                cy >= (box.min.y - margin) && cy <= (box.max.y + margin) &&
                actor_top_z > box.min.z && floor_z < box.max.z)
            {
                return true;
            }
        }
        return false;
    }

    static constexpr std::uint32_t kPopPlayerStartNpcId = 0x0801U;

    [[nodiscard]] static constexpr bool IsParticleEmitterName(const std::string_view name) noexcept
    {
        if (name.size() < 4U)
            return false;
        const auto ascii_lower = [](const char ch) constexpr noexcept -> char {
            return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
        };
        const std::size_t n = name.size();
        return name[n - 4U] == '.' && ascii_lower(name[n - 3U]) == 'p' &&
               ascii_lower(name[n - 2U]) == 'a' && ascii_lower(name[n - 1U]) == 'r';
    }

    template <typename PlayerSpawnT>
    [[nodiscard]] static bool IsParticleEmitterPlayerSpawn(const PlayerSpawnT& plr) noexcept
    {
        if constexpr (requires { std::string_view(plr.name); })
        {
            return IsParticleEmitterName(std::string_view(plr.name));
        }
        else
        {
            return false;
        }
    }

    template <typename NpcSpawnT>
    [[nodiscard]] static bool IsPlayerStartNpcRecord(const NpcSpawnT& npc) noexcept
    {
        if constexpr (requires { npc.is_player_start; })
        {
            if (npc.is_player_start)
                return true;
        }
        if constexpr (requires { npc.id; })
        {
            if (npc.id == kPopPlayerStartNpcId)
                return true;
        }
        return false;
    }

    template <typename PopObjectsT>
    [[nodiscard]] static auto FindPrimaryPlayerStartNpcRecord(const PopObjectsT& pop) noexcept
        -> decltype(pop.npc_spawns.data())
    {
        for (const auto& npc : pop.npc_spawns)
        {
            if (IsPlayerStartNpcRecord(npc) && IsFiniteFloat3(npc.position))
                return &npc;
        }
        return nullptr;
    }

    [[nodiscard]] std::optional<float> FindLocalWalkableFloorZ(
        const asset::Float3IR& raw_pos) const noexcept
    {
        if (!IsFiniteFloat3(raw_pos) || bvh_.empty())
            return std::nullopt;

        float probe_z = raw_pos.z + kMissionSpawnFloorProbeUp;
        if (const auto up_hit = bvh_.Raycast(
                {.x = raw_pos.x, .y = raw_pos.y, .z = raw_pos.z + 0.25F},
                {.x = 0.0F, .y = 0.0F, .z = 1.0F},
                kMissionSpawnFloorProbeUp))
        {
            const float below_ceiling_z = (raw_pos.z + 0.25F) + up_hit->distance - 0.15F;
            if (std::isfinite(below_ceiling_z) && below_ceiling_z > raw_pos.z)
            {
                const float capped_range =
                    std::max(4.0F, kMissionSpawnFloorProbeRange - (probe_z - below_ceiling_z));
                if (const auto under_hit = RaycastWalkableZFloorDown(
                        {.x = raw_pos.x, .y = raw_pos.y, .z = below_ceiling_z}, capped_range))
                {
                    const float under_floor_z = below_ceiling_z - under_hit->distance;
                    // Only clamp below an overhead slab when a genuine interior floor exists at
                    // or right below authored feet (prevents snapping under a floor slab when Z
                    // is authored slightly beneath the room floor with an outer shell far below).
                    if (std::isfinite(under_floor_z) &&
                        under_floor_z >= raw_pos.z - 2.5F &&
                        under_floor_z <= raw_pos.z + 0.35F &&
                        HasClearFloorHeadroom(raw_pos.x, raw_pos.y, under_floor_z))
                    {
                        probe_z = below_ceiling_z;
                    }
                }
            }
        }

        const asset::Float3IR z_origin{
            .x = raw_pos.x,
            .y = raw_pos.y,
            .z = probe_z,
        };
        const auto z_hit = RaycastWalkableZFloorDown(z_origin, kMissionSpawnFloorProbeRange);
        std::optional<float> resolved_floor_z;
        if (z_hit.has_value())
        {
            const float primary_fz = z_origin.z - z_hit->distance;
            if (std::isfinite(primary_fz))
                resolved_floor_z = primary_fz;
        }

        // If [probe_z .. probe_z - 24m] missed, hit a zero-headroom sub-slab, or dropped > 5m
        // onto a distant sub-floor/outer hull (e.g. Z authored below the walkable room floor),
        // retry downward from raw_pos.z + 18m across 42m, peeling slabs to pick the clear-headroom
        // walkable floor closest to raw_pos.z.
        const bool primary_has_headroom =
            resolved_floor_z.has_value() &&
            HasClearFloorHeadroom(raw_pos.x, raw_pos.y, *resolved_floor_z);
        const float primary_dz = resolved_floor_z.has_value()
                                     ? std::fabs(*resolved_floor_z - raw_pos.z)
                                     : std::numeric_limits<float>::infinity();
        if (!primary_has_headroom || primary_dz > kMissionSpawnFloorIdealMaxDeltaZ)
        {
            float cur_top = raw_pos.z + kMissionSpawnFloorExtendedProbeUp;
            const float min_bottom = cur_top - kMissionSpawnFloorExtendedProbeRange;
            std::optional<float> best_ext_fz;
            float best_ext_dz = std::numeric_limits<float>::infinity();
            for (std::uint32_t pass = 0U; pass < 8U && cur_top > min_bottom + 0.2F; ++pass)
            {
                const auto ext_hit = RaycastWalkableZFloorDown(
                    {.x = raw_pos.x, .y = raw_pos.y, .z = cur_top}, cur_top - min_bottom);
                if (!ext_hit.has_value())
                    break;
                const float cand_fz = cur_top - ext_hit->distance;
                if (!std::isfinite(cand_fz))
                    break;
                if (HasClearFloorHeadroom(raw_pos.x, raw_pos.y, cand_fz))
                {
                    const float cand_dz = std::fabs(cand_fz - raw_pos.z);
                    if (!best_ext_fz.has_value() || cand_dz < best_ext_dz)
                    {
                        best_ext_fz = cand_fz;
                        best_ext_dz = cand_dz;
                    }
                }
                cur_top = cand_fz - 0.15F;
            }
            if (best_ext_fz.has_value() &&
                (!primary_has_headroom || (best_ext_dz + 1.0e-3F < primary_dz)))
            {
                resolved_floor_z = *best_ext_fz;
            }
        }

        if (!resolved_floor_z.has_value() || !std::isfinite(*resolved_floor_z))
            return std::nullopt;
        return *resolved_floor_z;
    }

    [[nodiscard]] SpawnFloorEvaluation EvaluateSpawnFloorCandidate(
        const asset::Float3IR& raw_pos) const noexcept
    {
        SpawnFloorEvaluation out{};
        const auto resolved_floor_z = FindLocalWalkableFloorZ(raw_pos);
        if (!resolved_floor_z.has_value())
            return out;

        const float floor_z = *resolved_floor_z;

        static constexpr std::array<std::pair<float, float>, 8U> kRingDirs{{
            {1.0F, 0.0F},
            {0.70710678F, 0.70710678F},
            {0.0F, 1.0F},
            {-0.70710678F, 0.70710678F},
            {-1.0F, 0.0F},
            {-0.70710678F, -0.70710678F},
            {0.0F, -1.0F},
            {0.70710678F, -0.70710678F},
        }};

        std::uint32_t same_level = 0U;
        std::uint32_t lower_floor_hits = 0U;
        std::uint32_t outer_same_level = 0U;
        std::uint32_t outer_lower_hits = 0U;
        std::array<asset::Float3IR, 16U> lower_candidates{};
        std::size_t lower_candidate_count = 0U;

        for (const auto& [dx, dy] : kRingDirs)
        {
            const float rx = raw_pos.x + dx * kMissionSpawnContinuityRingRadius;
            const float ry = raw_pos.y + dy * kMissionSpawnContinuityRingRadius;
            const asset::Float3IR probe{.x = rx, .y = ry, .z = floor_z + 2.5F};
            const auto ring_hit = RaycastWalkableZFloorDown(probe, 8.0F);
            if (!ring_hit.has_value())
                continue;
            const float ring_fz = probe.z - ring_hit->distance;
            if (!std::isfinite(ring_fz))
                continue;
            if (std::fabs(ring_fz - floor_z) <= kMissionSpawnSameLevelMaxStepZ)
            {
                ++same_level;
            }
            else if (ring_fz < floor_z - kMissionSpawnSameLevelMaxStepZ &&
                     ring_fz >= floor_z - 4.5F)
            {
                ++lower_floor_hits;
                lower_candidates[lower_candidate_count++] =
                    asset::Float3IR{.x = rx, .y = ry, .z = ring_fz};
            }
        }

        for (const auto& [dx, dy] : kRingDirs)
        {
            const float rx = raw_pos.x + dx * kMissionSpawnOuterContinuityRingRadius;
            const float ry = raw_pos.y + dy * kMissionSpawnOuterContinuityRingRadius;
            const asset::Float3IR probe{.x = rx, .y = ry, .z = floor_z + 2.5F};
            const auto ring_hit = RaycastWalkableZFloorDown(probe, 8.0F);
            if (!ring_hit.has_value())
                continue;
            const float ring_fz = probe.z - ring_hit->distance;
            if (!std::isfinite(ring_fz))
                continue;
            if (std::fabs(ring_fz - floor_z) <= kMissionSpawnSameLevelMaxStepZ)
            {
                ++outer_same_level;
            }
            else if (ring_fz < floor_z - kMissionSpawnSameLevelMaxStepZ &&
                     ring_fz >= floor_z - 3.5F)
            {
                ++outer_lower_hits;
                lower_candidates[lower_candidate_count++] =
                    asset::Float3IR{.x = rx, .y = ry, .z = ring_fz};
            }
        }

        out.hit_walkable_z_floor = true;
        out.floor_z = floor_z;
        out.abs_dz = std::fabs(floor_z - raw_pos.z);
        out.same_level_support = same_level;
        out.clear_headroom = HasClearFloorHeadroom(raw_pos.x, raw_pos.y, floor_z);
        out.is_isolated_prop_top =
            (same_level < 3U && lower_floor_hits >= 3U) ||
            (outer_same_level <= 2U && outer_lower_hits >= 5U);
        out.open_radial_dirs = CountOpenRadialDirections(raw_pos.x, raw_pos.y, floor_z);
        out.overlaps_cover_box = OverlapsPopCoverBox(raw_pos.x, raw_pos.y, floor_z);
        out.is_enclosed_clutter =
            (out.open_radial_dirs < kMissionSpawnMinOpenRadialDirections) ||
            out.overlaps_cover_box;
        out.resolved_spawn = asset::Float3IR{
            .x = raw_pos.x,
            .y = raw_pos.y,
            .z = floor_z + kMissionPlayerColliderRadius,
        };

        if (out.clear_headroom && !out.is_isolated_prop_top && !out.is_enclosed_clutter &&
            same_level >= 4U && out.abs_dz <= kMissionSpawnFloorIdealMaxDeltaZ)
        {
            out.quality_tier = 0U;
            return out;
        }
        if (out.clear_headroom && !out.is_isolated_prop_top && !out.is_enclosed_clutter &&
            same_level >= 2U && out.abs_dz <= kMissionSpawnFloorPreferredMaxDeltaZ)
        {
            out.quality_tier = 1U;
            return out;
        }

        out.quality_tier = 2U;
        if (out.is_isolated_prop_top)
        {
            // Step off an isolated crate/table/barrel top onto the best-supported adjacent lower floor.
            std::uint32_t best_lower_support = 0U;
            float best_lower_horiz = -1.0F;
            for (std::size_t k = 0U; k < lower_candidate_count; ++k)
            {
                const asset::Float3IR& cand = lower_candidates[k];
                if (!HasClearFloorHeadroom(cand.x, cand.y, cand.z))
                    continue;
                const asset::Float3IR from_high{
                    .x = raw_pos.x, .y = raw_pos.y, .z = floor_z + 1.5F};
                const asset::Float3IR to_high{
                    .x = cand.x, .y = cand.y, .z = floor_z + 1.5F};
                if (IsSegmentOccludedByBvh(from_high, to_high))
                    continue;
                const std::uint32_t sup = CountSameLevelFloorSupport(
                    cand.x, cand.y, cand.z, kMissionSpawnContinuityRingRadius);
                const float horiz = std::hypot(cand.x - raw_pos.x, cand.y - raw_pos.y);
                if (sup >= 4U &&
                    (sup > best_lower_support ||
                     (sup == best_lower_support && horiz > best_lower_horiz)))
                {
                    best_lower_support = sup;
                    best_lower_horiz = horiz;
                    out.floor_z = cand.z;
                    out.abs_dz = std::fabs(cand.z - raw_pos.z);
                    out.same_level_support = sup;
                    out.clear_headroom = true;
                    out.open_radial_dirs = CountOpenRadialDirections(cand.x, cand.y, cand.z);
                    out.overlaps_cover_box = OverlapsPopCoverBox(cand.x, cand.y, cand.z);
                    out.is_enclosed_clutter =
                        (out.open_radial_dirs < kMissionSpawnMinOpenRadialDirections) ||
                        out.overlaps_cover_box;
                    out.resolved_spawn = asset::Float3IR{
                        .x = cand.x,
                        .y = cand.y,
                        .z = cand.z + kMissionPlayerColliderRadius,
                    };
                }
            }
        }
        return out;
    }

    [[nodiscard]] static bool IsBetterSpawnFloorEvaluation(
        const SpawnFloorEvaluation& a,
        const SpawnFloorEvaluation& b) noexcept
    {
        if (!a.hit_walkable_z_floor)
            return false;
        if (!b.hit_walkable_z_floor)
            return true;
        if (a.quality_tier != b.quality_tier)
            return a.quality_tier < b.quality_tier;
        if (a.clear_headroom != b.clear_headroom)
            return a.clear_headroom;
        if (a.is_enclosed_clutter != b.is_enclosed_clutter)
            return !a.is_enclosed_clutter;
        if (a.is_enclosed_clutter && b.is_enclosed_clutter)
        {
            if (a.overlaps_cover_box != b.overlaps_cover_box)
                return !a.overlaps_cover_box;
            if (a.open_radial_dirs != b.open_radial_dirs)
                return a.open_radial_dirs > b.open_radial_dirs;
        }
        const bool a_pref = (a.abs_dz <= kMissionSpawnFloorPreferredMaxDeltaZ);
        const bool b_pref = (b.abs_dz <= kMissionSpawnFloorPreferredMaxDeltaZ);
        if (a_pref != b_pref)
            return a_pref;
        if (std::fabs(a.abs_dz - b.abs_dz) > 1.0e-3F)
            return a.abs_dz < b.abs_dz;
        if (a.same_level_support != b.same_level_support)
            return a.same_level_support > b.same_level_support;
        return a.open_radial_dirs > b.open_radial_dirs;
    }

    template <typename PopObjectsT>
    [[nodiscard]] std::optional<SpawnFloorEvaluation> FindBestAnchorFloorSpawn(
        const PopObjectsT& pop) const noexcept
    {
        SpawnFloorEvaluation fallback_ev{};
        bool found_anchor_floor = false;
        for (const auto& node : pop.nav_nodes)
        {
            if (!IsFiniteFloat3(node.position))
                continue;
            const SpawnFloorEvaluation ev = EvaluateSpawnFloorCandidate(node.position);
            if (!ev.hit_walkable_z_floor)
                continue;
            if (ev.quality_tier <= 1U)
                return ev;
            if (!found_anchor_floor || IsBetterSpawnFloorEvaluation(ev, fallback_ev))
            {
                fallback_ev = ev;
                found_anchor_floor = true;
            }
        }
        if (found_anchor_floor)
            return fallback_ev;

        for (const auto& inv : pop.inventory_placements)
        {
            if (!IsFiniteFloat3(inv.position))
                continue;
            const SpawnFloorEvaluation ev = EvaluateSpawnFloorCandidate(inv.position);
            if (!ev.hit_walkable_z_floor)
                continue;
            if (ev.quality_tier <= 1U)
                return ev;
            if (!found_anchor_floor || IsBetterSpawnFloorEvaluation(ev, fallback_ev))
            {
                fallback_ev = ev;
                found_anchor_floor = true;
            }
        }
        if (found_anchor_floor)
            return fallback_ev;
        return std::nullopt;
    }

    [[nodiscard]] static float ExtractSpawnYawFromBasis3x3(
        const std::array<float, 9U>& basis) noexcept
    {
        const float b3 = basis[3U];
        const float b4 = basis[4U];
        const float b6 = basis[6U];
        const float b8 = basis[8U];
        if (std::isfinite(b3) && std::isfinite(b4) && std::isfinite(b8) &&
            std::fabs(b8) > 0.7F && std::hypot(b3, b4) > 0.5F)
        {
            return std::atan2(b3, b4);
        }
        if (std::isfinite(b6) && std::isfinite(b8) && (b6 * b6 + b8 * b8) > 1.0e-6F)
        {
            return std::atan2(b6, b8);
        }
        if (std::isfinite(b3) && std::isfinite(b4) && (b3 * b3 + b4 * b4) > 1.0e-6F)
        {
            return std::atan2(b3, b4);
        }
        return 0.0F;
    }

    struct YawSightlineProbe final
    {
        float effective_clearance = 0.0F;
        bool has_walkable_floor_ahead = false;
    };

    [[nodiscard]] bool HasWalkableZFloorAtOffset(
        const asset::Float3IR& spawn,
        const float feet_z,
        const float fx,
        const float fy,
        const float ahead_dist,
        const float probe_up,
        const float probe_range,
        const float effective_clearance) const noexcept
    {
        if (!std::isfinite(effective_clearance) || effective_clearance < ahead_dist + 0.6F)
            return false;

        const float ax = spawn.x + fx * ahead_dist;
        const float ay = spawn.y + fy * ahead_dist;
        float top_z = feet_z + probe_up;
        const float ceil_base_z = feet_z + 1.2F;
        if (probe_up > 1.35F)
        {
            if (const auto ceil_hit = bvh_.Raycast(
                    {.x = ax, .y = ay, .z = ceil_base_z},
                    {.x = 0.0F, .y = 0.0F, .z = 1.0F},
                    probe_up - 1.2F))
            {
                top_z = std::min(top_z, ceil_base_z + ceil_hit->distance - 0.15F);
            }
        }
        if (!std::isfinite(top_z) || top_z <= feet_z + 0.4F)
            return false;

        const asset::Float3IR origin{
            .x = ax,
            .y = ay,
            .z = top_z,
        };
        const float adjusted_range =
            std::max(2.0F, probe_range - std::max(0.0F, (feet_z + probe_up) - top_z));
        const auto hit = RaycastWalkableZFloorDown(origin, adjusted_range);
        if (!hit.has_value())
            return false;
        const float ahead_fz = origin.z - hit->distance;
        return std::isfinite(ahead_fz) && std::fabs(ahead_fz - feet_z) <= 4.5F;
    }

    [[nodiscard]] YawSightlineProbe EvaluateSpawnYawSightline(
        const asset::Float3IR& spawn,
        const float feet_z,
        const float yaw_radians) const noexcept
    {
        YawSightlineProbe out{};
        if (!std::isfinite(yaw_radians) || bvh_.empty())
            return out;

        const float fx = std::sin(yaw_radians);
        const float fy = std::cos(yaw_radians);
        if (!std::isfinite(fx) || !std::isfinite(fy))
            return out;

        const float rx = fy;
        const float ry = -fx;
        constexpr float kMaxSightlineProbe = 40.0F;
        const std::array<float, 2U> probe_heights{
            feet_z + kMissionSpawnEyeHeightAboveFeet,
            feet_z + kMissionSpawnWaistProbeHeightAboveFeet,
        };
        const std::array<float, 3U> lateral_offsets{
            0.0F,
            -kMissionSpawnSightlineShoulderOffset,
            kMissionSpawnSightlineShoulderOffset,
        };

        float clearance = kMaxSightlineProbe;
        for (const float pz : probe_heights)
        {
            for (const float raw_lat : lateral_offsets)
            {
                float lat = raw_lat;
                if (std::fabs(lat) > 1.0e-4F)
                {
                    const float sign = (lat >= 0.0F) ? 1.0F : -1.0F;
                    if (const auto side_hit = bvh_.Raycast(
                            {.x = spawn.x, .y = spawn.y, .z = pz},
                            {.x = rx * sign, .y = ry * sign, .z = 0.0F},
                            std::fabs(lat) + 0.15F))
                    {
                        lat = sign * std::max(0.0F, side_hit->distance - 0.15F);
                    }
                }
                const asset::Float3IR ray_origin{
                    .x = spawn.x + rx * lat,
                    .y = spawn.y + ry * lat,
                    .z = pz,
                };
                if (const auto fwd_hit = bvh_.Raycast(
                        ray_origin, {.x = fx, .y = fy, .z = 0.0F}, kMaxSightlineProbe);
                    fwd_hit.has_value() && !(fwd_hit->normal.z > kMissionSpawnWalkableNormalZ))
                {
                    clearance = std::min(clearance, fwd_hit->distance);
                }
            }
        }

        out.effective_clearance = std::isfinite(clearance) ? std::max(0.0F, clearance) : 0.0F;
        const bool floor_mid = HasWalkableZFloorAtOffset(
            spawn, feet_z, fx, fy, 2.5F, 3.0F, 6.5F, out.effective_clearance);
        const bool floor_ahead = HasWalkableZFloorAtOffset(
            spawn, feet_z, fx, fy, kMissionSpawnAheadFloorProbeDist, 3.5F, 8.0F,
            out.effective_clearance);
        out.has_walkable_floor_ahead = floor_mid && floor_ahead;
        return out;
    }

    template <typename PopObjectsT>
    [[nodiscard]] float ResolveSafeSpawnYaw(
        const PopObjectsT& pop,
        const asset::Float3IR& spawn,
        const float initial_yaw) const noexcept
    {
        const float clean_initial = std::isfinite(initial_yaw) ? initial_yaw : 0.0F;
        if (bvh_.empty() || !IsFiniteFloat3(spawn))
            return clean_initial;

        const float feet_z = spawn.z - kMissionPlayerColliderRadius;
        const YawSightlineProbe initial_probe =
            EvaluateSpawnYawSightline(spawn, feet_z, clean_initial);
        if (initial_probe.effective_clearance >= kMissionSpawnMinWallClearance &&
            initial_probe.has_walkable_floor_ahead)
        {
            return clean_initial;
        }

        // Determine mission-flow direction (Stage 1 active objective, else nearest NOD: node).
        float flow_x = std::sin(clean_initial);
        float flow_y = std::cos(clean_initial);
        bool has_flow = false;
        if (const auto obj = active_objective_target(); obj.has_value() && IsFiniteFloat3(*obj))
        {
            const float dx = obj->x - spawn.x;
            const float dy = obj->y - spawn.y;
            const float len = std::hypot(dx, dy);
            if (std::isfinite(len) && len > 1.0F)
            {
                flow_x = dx / len;
                flow_y = dy / len;
                has_flow = true;
            }
        }

        std::optional<float> nearest_nod_yaw_1;
        std::optional<float> nearest_nod_yaw_2;
        double best_nod_d1 = std::numeric_limits<double>::infinity();
        double best_nod_d2 = std::numeric_limits<double>::infinity();
        for (const auto& node : pop.nav_nodes)
        {
            if (!IsFiniteFloat3(node.position))
                continue;
            const double dx = static_cast<double>(node.position.x) - spawn.x;
            const double dy = static_cast<double>(node.position.y) - spawn.y;
            const double d = std::hypot(dx, dy);
            if (!std::isfinite(d) || d < 2.5 || d > 90.0)
                continue;
            const float yaw = static_cast<float>(std::atan2(dx, dy));
            if (!std::isfinite(yaw))
                continue;
            if (d < best_nod_d1)
            {
                best_nod_d2 = best_nod_d1;
                nearest_nod_yaw_2 = nearest_nod_yaw_1;
                best_nod_d1 = d;
                nearest_nod_yaw_1 = yaw;
            }
            else if (d < best_nod_d2)
            {
                best_nod_d2 = d;
                nearest_nod_yaw_2 = yaw;
            }
        }

        if (!has_flow && nearest_nod_yaw_1.has_value())
        {
            flow_x = std::sin(*nearest_nod_yaw_1);
            flow_y = std::cos(*nearest_nod_yaw_1);
            has_flow = true;
        }

        constexpr float kPi = 3.14159265358979323846F;
        std::array<float, 12U> candidates{};
        std::size_t candidate_count = 0U;
        if (has_flow)
            candidates[candidate_count++] = std::atan2(flow_x, flow_y);
        if (nearest_nod_yaw_1.has_value())
            candidates[candidate_count++] = *nearest_nod_yaw_1;
        if (nearest_nod_yaw_2.has_value())
            candidates[candidate_count++] = *nearest_nod_yaw_2;
        candidates[candidate_count++] =
            std::atan2(std::sin(clean_initial + kPi), std::cos(clean_initial + kPi));
        for (std::size_t k = 0U; k < 8U && candidate_count < candidates.size(); ++k)
        {
            const float angle = static_cast<float>(k) * (kPi * 0.25F);
            candidates[candidate_count++] = std::atan2(std::sin(angle), std::cos(angle));
        }

        std::array<YawSightlineProbe, 12U> cand_probes{};
        bool any_safe_clearance =
            initial_probe.effective_clearance >= kMissionSpawnMinSafeYawClearance;
        for (std::size_t i = 0U; i < candidate_count; ++i)
        {
            cand_probes[i] = EvaluateSpawnYawSightline(spawn, feet_z, candidates[i]);
            if (cand_probes[i].effective_clearance >= kMissionSpawnMinSafeYawClearance)
                any_safe_clearance = true;
        }

        const bool initial_is_walkable =
            initial_probe.has_walkable_floor_ahead &&
            initial_probe.effective_clearance >= kMissionSpawnMinSafeYawClearance;
        const float initial_flow_dot =
            std::sin(clean_initial) * flow_x + std::cos(clean_initial) * flow_y;
        float best_yaw = clean_initial;
        float best_score =
            std::min(initial_probe.effective_clearance, 32.0F) +
            (has_flow ? (10.0F * initial_flow_dot) : 0.0F);
        bool best_is_open_walkable = false;
        bool best_is_walkable = initial_is_walkable;

        for (std::size_t i = 0U; i < candidate_count; ++i)
        {
            const float cand = candidates[i];
            const YawSightlineProbe& probe = cand_probes[i];
            if (any_safe_clearance &&
                probe.effective_clearance < kMissionSpawnMinSafeYawClearance)
            {
                continue;
            }
            if (initial_probe.effective_clearance >= kMissionSpawnMinSafeYawClearance &&
                (initial_probe.has_walkable_floor_ahead || !probe.has_walkable_floor_ahead) &&
                (probe.effective_clearance + 1.0e-3F < initial_probe.effective_clearance))
            {
                continue;
            }

            const bool is_walkable =
                probe.has_walkable_floor_ahead &&
                probe.effective_clearance >= kMissionSpawnMinSafeYawClearance;
            const bool is_open_walkable =
                is_walkable && probe.effective_clearance >= kMissionSpawnMinWallClearance;

            if (best_is_open_walkable && !is_open_walkable)
                continue;
            if (!best_is_open_walkable && best_is_walkable && !is_walkable)
                continue;

            const float fx = std::sin(cand);
            const float fy = std::cos(cand);
            const float flow_dot = fx * flow_x + fy * flow_y;
            const float capped_clearance = std::min(probe.effective_clearance, 32.0F);
            const float score = capped_clearance + (has_flow ? (10.0F * flow_dot) : 0.0F);

            const bool tier_upgrade =
                (is_open_walkable && !best_is_open_walkable) ||
                (!best_is_open_walkable && is_walkable && !best_is_walkable);
            if (tier_upgrade || score > best_score)
            {
                best_is_open_walkable = is_open_walkable;
                best_is_walkable = is_walkable;
                best_score = score;
                best_yaw = cand;
            }
        }

        return std::atan2(std::sin(best_yaw), std::cos(best_yaw));
    }

    // [simulation thread; reentrant; zero-alloc] Snaps a .POP NPC spawn or
    // patrol waypoint authored at Z-up floor surface height onto `floor_z +
    // kMissionPlayerColliderRadius` so sphere-centered NPC feet rest flush on
    // the .COL floor. Caps the downward probe below any overhead arch/beam
    // (>= 0.5m above `pos[2]`) and filters for walkable-Z triangles so steep
    // props/overhangs are ignored, while leaving Y-up fixtures (normal.z == 0)
    // and empty/missed BVH queries untouched.
    [[nodiscard]] std::optional<float> SnapNpcFloorZ(
        const std::array<float, 3>& pos) const noexcept
    {
        if (bvh_.empty() || !std::isfinite(pos[0]) || !std::isfinite(pos[1]) ||
            !std::isfinite(pos[2]))
        {
            return std::nullopt;
        }
        const float probe_z = pos[2] + kMissionSpawnFloorProbeUp;
        if (const auto up_hit = bvh_.Raycast(
                {.x = pos[0], .y = pos[1], .z = pos[2] + 0.25F},
                {.x = 0.0F, .y = 0.0F, .z = 1.0F},
                2.75F))
        {
            const float below_ceiling_z = (pos[2] + 0.25F) + up_hit->distance - 0.15F;
            if (std::isfinite(below_ceiling_z) && below_ceiling_z > pos[2] + 0.35F)
            {
                if (const auto under_hit = RaycastWalkableZFloorDown(
                        {.x = pos[0], .y = pos[1], .z = below_ceiling_z}, 16.0F);
                    under_hit.has_value())
                {
                    const float floor_z = below_ceiling_z - under_hit->distance;
                    if (std::isfinite(floor_z))
                        return floor_z + kMissionPlayerColliderRadius;
                }
            }
        }
        const asset::Float3IR z_origin{
            .x = pos[0], .y = pos[1], .z = probe_z};
        if (const auto hit = RaycastWalkableZFloorDown(z_origin, 16.0F);
            hit.has_value())
        {
            const float floor_z = z_origin.z - hit->distance;
            if (std::isfinite(floor_z))
                return floor_z + kMissionPlayerColliderRadius;
        }
        return std::nullopt;
    }

    // A missed probe is not evidence of a floor. Require clearance and
    // support distributed around the collider before accepting a higher deck.
    [[nodiscard]] std::optional<float> SupportedPatrolZ(
        float x, float y, float top, float range) const noexcept
    {
        const auto hit = RaycastWalkableZFloorDown({x, y, top}, range);
        if (!hit)
            return std::nullopt;
        const float floor = top - hit->distance;
        if (!HasClearFloorHeadroom(x, y, floor) ||
            CountSameLevelFloorSupport(x, y, floor, kMissionPlayerColliderRadius) < 6U)
            return std::nullopt;
        return floor + kMissionPlayerColliderRadius;
    }

    [[nodiscard]] bool RepairPatrolStart(std::array<float, 3>& start,
        std::array<float, 3>& end, bool end_snapped) const noexcept
    {
        const float dx = end[0] - start[0], dy = end[1] - start[1];
        const float distance = std::hypot(dx, dy);
        if (bvh_.empty() || !(distance > 0.0F && distance <= 24.0F))
            return false;
        const auto higher = [&](const std::array<float, 3>& p) {
            return SupportedPatrolZ(p[0], p[1], p[2] + kMissionSpawnFloorPreferredMaxDeltaZ,
                kMissionSpawnFloorPreferredMaxDeltaZ - kMissionSpawnFloorProbeUp);
        };
        const auto end_z = end_snapped ? std::optional<float>{end[2]} : higher(end);
        if (!end_z)
            return false;
        const auto same_floor = [&](float x, float y) {
            constexpr float tolerance = kMissionSpawnSameLevelMaxStepZ;
            return SupportedPatrolZ(x, y, *end_z - kMissionPlayerColliderRadius + tolerance,
                2.0F * tolerance);
        };
        if (const auto z = higher(start);
            z && std::fabs(*z - *end_z) <= kMissionSpawnSameLevelMaxStepZ &&
            same_floor(start[0] + 0.5F * dx, start[1] + 0.5F * dy))
        {
            start[2] = *z;
            end[2] = *end_z;
            return true;
        }
        // A patrol can begin just beyond the edge of its intended deck.
        // Only move inward along that short segment at the authored height.
        if (end_snapped && std::fabs(start[2] - *end_z) <= kMissionPlayerColliderRadius)
        {
            const float fraction = std::min(0.25F, kMissionNpcArriveRadius / distance);
            const float x = start[0] + fraction * dx;
            const float y = start[1] + fraction * dy;
            if (const auto z = same_floor(x, y))
            {
                start = {x, y, *z};
                return true;
            }
        }
        return false;
    }

    // Old slots can contain a live guard underneath a newly repaired patrol.
    // Preserve supported lower storeys, ordinary falls and defeated guards.
    void RecoverFallenPatrol(std::size_t i, MissionNpcEntry& npc) const noexcept
    {
        const auto& recovery = patrol_recovery_[i];
        if (!recovery || !npc.is_alive() || npc.id != i + 1U ||
            npc.patrol_a != recovery->start || npc.character.velocity.z > 0.0F)
            return;
        const auto& p = npc.character.position;
        const float probe_z = p.z + kMissionPlayerColliderRadius;
        if (probe_z >= npc.patrol_a[2] - kMissionPlayerColliderRadius)
            return;
        const auto bounds = bvh_.bounds();
        // Only previously buried patrols need early repair inside the level.
        // Ordinary guards must be wholly below the world before recovery.
        if (!bounds || (probe_z >= bounds->minimum.z &&
                (!recovery->repaired || RaycastWalkableZFloorDown(
                    {p.x, p.y, probe_z}, probe_z - bounds->minimum.z + 1.0F))))
            return;
        npc.character.position = ToFloat3(npc.patrol_a);
        npc.character.velocity = {};
        npc.character.grounded = true;
        npc.patrol_to_b = true;
        ReleaseNpcCover(npc);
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
        {
            if (IsPlayerStartNpcRecord(npc_spawn))
                continue;
            try_push_anchor(npc_spawn.position, false);
        }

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

    void ExtractLadderVolumesFromTriangles(
        const std::span<const gameplay::CollisionTriangle> triangles)
    {
        struct RungCandidate final
        {
            float cx = 0.0F;
            float cy = 0.0F;
            float cz = 0.0F;
            float min_x = 0.0F;
            float max_x = 0.0F;
            float min_y = 0.0F;
            float max_y = 0.0F;
        };
        struct RungCluster final
        {
            double sum_x = 0.0;
            double sum_y = 0.0;
            float cx = 0.0F;
            float cy = 0.0F;
            std::int32_t gx = 0;
            std::int32_t gy = 0;
            std::size_t next_in_bucket = 0U;
            std::vector<RungCandidate> items;
        };

        std::vector<RungCandidate> candidates;
        for (const gameplay::CollisionTriangle& tri : triangles)
        {
            if (!IsFiniteFloat3(tri.a) || !IsFiniteFloat3(tri.b) || !IsFiniteFloat3(tri.c))
                continue;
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
            if (std::fabs(nz) / n_len < 0.90F)
                continue;
            const float min_z = std::min(tri.a.z, std::min(tri.b.z, tri.c.z));
            const float max_z = std::max(tri.a.z, std::max(tri.b.z, tri.c.z));
            if (max_z - min_z > 0.25F)
                continue;
            const float min_x = std::min(tri.a.x, std::min(tri.b.x, tri.c.x));
            const float max_x = std::max(tri.a.x, std::max(tri.b.x, tri.c.x));
            const float min_y = std::min(tri.a.y, std::min(tri.b.y, tri.c.y));
            const float max_y = std::max(tri.a.y, std::max(tri.b.y, tri.c.y));
            const float dx = max_x - min_x;
            const float dy = max_y - min_y;
            const float minor_ext = std::min(dx, dy);
            const float major_ext = std::max(dx, dy);
            if (minor_ext > 1.2F || major_ext < 0.5F || major_ext > 6.0F)
                continue;
            const float e0 = std::hypot(tri.b.x - tri.a.x, tri.b.y - tri.a.y);
            const float e1 = std::hypot(tri.c.x - tri.b.x, tri.c.y - tri.b.y);
            const float e2 = std::hypot(tri.a.x - tri.c.x, tri.a.y - tri.c.y);
            const float longest = std::max(e0, std::max(e1, e2));
            if (!(longest > 1.0e-4F) || (n_len / longest) > 1.2F)
                continue;
            constexpr float kThird = 1.0F / 3.0F;
            const float cx = tri.a.x * kThird + tri.b.x * kThird + tri.c.x * kThird;
            const float cy = tri.a.y * kThird + tri.b.y * kThird + tri.c.y * kThird;
            const float cz = tri.a.z * kThird + tri.b.z * kThird + tri.c.z * kThird;
            if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz))
                continue;
            candidates.push_back(RungCandidate{
                .cx = cx,
                .cy = cy,
                .cz = cz,
                .min_x = min_x,
                .max_x = max_x,
                .min_y = min_y,
                .max_y = max_y,
            });
        }

        static constexpr std::size_t kMaxRungClusters = 4096U;
        static constexpr std::size_t kGridBucketCount = 8192U;
        static constexpr std::size_t kNoCluster = std::numeric_limits<std::size_t>::max();
        auto bucket_index = [](const std::int32_t gx, const std::int32_t gy) noexcept -> std::size_t {
            const std::uint32_t ux = static_cast<std::uint32_t>(gx) * 0x9E3779B1U;
            const std::uint32_t uy = static_cast<std::uint32_t>(gy) * 0x85EBCA77U;
            return static_cast<std::size_t>((ux ^ uy) & (kGridBucketCount - 1U));
        };
        std::vector<RungCluster> clusters;
        std::vector<std::size_t> bucket_head(kGridBucketCount, kNoCluster);
        for (const RungCandidate& c : candidates)
        {
            if (std::fabs(c.cx) > 1.0e6F || std::fabs(c.cy) > 1.0e6F)
                continue;
            const auto cgx = static_cast<std::int32_t>(std::floor(c.cx));
            const auto cgy = static_cast<std::int32_t>(std::floor(c.cy));
            std::size_t best_idx = clusters.size();
            float best_dist_sq = 1.0F;
            for (std::int32_t oy = -1; oy <= 1; ++oy)
            {
                for (std::int32_t ox = -1; ox <= 1; ++ox)
                {
                    const std::int32_t qx = cgx + ox;
                    const std::int32_t qy = cgy + oy;
                    for (std::size_t i = bucket_head[bucket_index(qx, qy)];
                         i != kNoCluster; i = clusters[i].next_in_bucket)
                    {
                        if (clusters[i].gx != qx || clusters[i].gy != qy)
                            continue;
                        const float adx = c.cx - clusters[i].cx;
                        if (std::fabs(adx) > 1.0F)
                            continue;
                        const float ady = c.cy - clusters[i].cy;
                        if (std::fabs(ady) > 1.0F)
                            continue;
                        const float d_sq = adx * adx + ady * ady;
                        if (d_sq < best_dist_sq || (d_sq == best_dist_sq && i < best_idx))
                        {
                            best_dist_sq = d_sq;
                            best_idx = i;
                        }
                    }
                }
            }
            if (best_idx == clusters.size())
            {
                if (clusters.size() >= kMaxRungClusters)
                    continue;
                const std::size_t new_idx = clusters.size();
                const std::size_t b = bucket_index(cgx, cgy);
                clusters.push_back(RungCluster{
                    .sum_x = static_cast<double>(c.cx),
                    .sum_y = static_cast<double>(c.cy),
                    .cx = c.cx,
                    .cy = c.cy,
                    .gx = cgx,
                    .gy = cgy,
                    .next_in_bucket = bucket_head[b],
                    .items = {c},
                });
                bucket_head[b] = new_idx;
            }
            else
            {
                RungCluster& cl = clusters[best_idx];
                cl.items.push_back(c);
                cl.sum_x += static_cast<double>(c.cx);
                cl.sum_y += static_cast<double>(c.cy);
                const double inv_n = 1.0 / static_cast<double>(cl.items.size());
                cl.cx = static_cast<float>(cl.sum_x * inv_n);
                cl.cy = static_cast<float>(cl.sum_y * inv_n);
                if (std::fabs(cl.cx) <= 1.0e6F && std::fabs(cl.cy) <= 1.0e6F)
                {
                    const auto new_gx = static_cast<std::int32_t>(std::floor(cl.cx));
                    const auto new_gy = static_cast<std::int32_t>(std::floor(cl.cy));
                    if (new_gx != cl.gx || new_gy != cl.gy)
                    {
                        const std::size_t old_b = bucket_index(cl.gx, cl.gy);
                        std::size_t* link = &bucket_head[old_b];
                        while (*link != kNoCluster && *link != best_idx)
                            link = &clusters[*link].next_in_bucket;
                        if (*link == best_idx)
                            *link = cl.next_in_bucket;
                        cl.gx = new_gx;
                        cl.gy = new_gy;
                        const std::size_t new_b = bucket_index(new_gx, new_gy);
                        cl.next_in_bucket = bucket_head[new_b];
                        bucket_head[new_b] = best_idx;
                    }
                }
            }
        }

        std::vector<LadderVolume> detected;
        std::vector<float> z_vals;
        std::vector<float> uniq_z;
        for (const RungCluster& cl : clusters)
        {
            if (cl.items.size() < 4U)
                continue;
            z_vals.clear();
            z_vals.reserve(cl.items.size());
            float min_x = cl.items[0].min_x;
            float max_x = cl.items[0].max_x;
            float min_y = cl.items[0].min_y;
            float max_y = cl.items[0].max_y;
            float min_cx = cl.items[0].cx;
            float max_cx = cl.items[0].cx;
            float min_cy = cl.items[0].cy;
            float max_cy = cl.items[0].cy;
            for (const RungCandidate& item : cl.items)
            {
                z_vals.push_back(item.cz);
                min_x = std::min(min_x, item.min_x);
                max_x = std::max(max_x, item.max_x);
                min_y = std::min(min_y, item.min_y);
                max_y = std::max(max_y, item.max_y);
                min_cx = std::min(min_cx, item.cx);
                max_cx = std::max(max_cx, item.cx);
                min_cy = std::min(min_cy, item.cy);
                max_cy = std::max(max_cy, item.cy);
            }
            if ((max_x - min_x > 1.5F && max_y - min_y > 1.5F) ||
                std::hypot(max_cx - min_cx, max_cy - min_cy) > 1.0F)
            {
                continue;
            }
            std::sort(z_vals.begin(), z_vals.end());
            uniq_z.clear();
            for (const float z : z_vals)
            {
                if (uniq_z.empty() || z - uniq_z.back() > 0.25F)
                    uniq_z.push_back(z);
            }
            if (uniq_z.size() < 4U)
                continue;
            std::size_t best_start = 0U;
            std::size_t best_len = 1U;
            std::size_t cur_start = 0U;
            std::size_t cur_len = 1U;
            for (std::size_t i = 1U; i < uniq_z.size(); ++i)
            {
                const float pitch = uniq_z[i] - uniq_z[i - 1U];
                if (pitch >= 0.35F && pitch <= 1.80F)
                {
                    ++cur_len;
                }
                else
                {
                    if (cur_len > best_len)
                    {
                        best_start = cur_start;
                        best_len = cur_len;
                    }
                    cur_start = i;
                    cur_len = 1U;
                }
            }
            if (cur_len > best_len)
            {
                best_start = cur_start;
                best_len = cur_len;
            }
            const float base_z = uniq_z[best_start];
            const float top_z = uniq_z[best_start + best_len - 1U];
            if (best_len < 4U || (top_z - base_z) < 2.5F)
                continue;
            detected.push_back(LadderVolume{
                .min_x = min_x,
                .max_x = max_x,
                .min_y = min_y,
                .max_y = max_y,
                .base_z = base_z,
                .top_z = top_z,
                .center_x = 0.5F * min_x + 0.5F * max_x,
                .center_y = 0.5F * min_y + 0.5F * max_y,
                .rung_count = static_cast<std::uint32_t>(best_len),
            });
        }
        std::sort(detected.begin(), detected.end(),
            [](const LadderVolume& a, const LadderVolume& b) noexcept {
                if (a.rung_count != b.rung_count)
                    return a.rung_count > b.rung_count;
                return (a.top_z - a.base_z) > (b.top_z - b.base_z);
            });
        if (detected.size() > kMaxMissionLadders)
            detected.resize(kMaxMissionLadders);
        ladders_ = std::move(detected);
    }

    [[nodiscard]] bool IsHorizontalSegmentBlockedByClosedDoor(
        const float x0,
        const float y0,
        const float x1,
        const float y1,
        const float z) const noexcept
    {
        for (const DestructibleDoorBarrier& door : doors_)
        {
            if (door.opened || door.blocked_triangle_indices.empty())
                continue;
            if (z < door.sill_min_z - 0.2F || z > door.head_max_z + 0.2F)
                continue;
            const float r0x = x0 - door.center.x;
            const float r0y = y0 - door.center.y;
            const float r1x = x1 - door.center.x;
            const float r1y = y1 - door.center.y;
            const float u0 = r0x * door.axis_u.x + r0y * door.axis_u.y;
            const float n0 = r0x * door.normal_n.x + r0y * door.normal_n.y;
            const float u1 = r1x * door.axis_u.x + r1y * door.axis_u.y;
            const float n1 = r1x * door.normal_n.x + r1y * door.normal_n.y;
            const float dn = n1 - n0;
            const float pad_n = door.slab_half_thickness + 0.25F;
            float tmin = 0.0F;
            float tmax = 1.0F;
            if (std::fabs(dn) < 1.0e-5F)
            {
                if (std::fabs(n0) > pad_n)
                    continue;
            }
            else
            {
                float ta = (-pad_n - n0) / dn;
                float tb = (pad_n - n0) / dn;
                if (ta > tb)
                    std::swap(ta, tb);
                tmin = std::max(tmin, ta);
                tmax = std::min(tmax, tb);
                if (tmin > tmax)
                    continue;
            }
            const float du = u1 - u0;
            const float pad_u = door.half_span + 0.25F;
            if (std::fabs(du) < 1.0e-5F)
            {
                if (std::fabs(u0) > pad_u)
                    continue;
            }
            else
            {
                float ta = (-pad_u - u0) / du;
                float tb = (pad_u - u0) / du;
                if (ta > tb)
                    std::swap(ta, tb);
                tmin = std::max(tmin, ta);
                tmax = std::min(tmax, tb);
                if (tmin > tmax)
                    continue;
            }
            return true;
        }
        return false;
    }

    [[nodiscard]] bool TryStepOnLadder(
        const gameplay::CharacterState& pre_step,
        const float move_x,
        const float move_y,
        const bool jump_pressed,
        const float dt,
        gameplay::CharacterState& out_character) const noexcept
    {
        if (!std::isfinite(dt) || !(dt > 0.0F) || !IsFiniteFloat3(pre_step.position))
            return false;
        const float move_len = std::hypot(move_x, move_y);
        const float feet_z = pre_step.position.z - kMissionPlayerColliderRadius;
        const float reach = kMissionPlayerColliderRadius + kMissionLadderGrabReachPad;
        const LadderVolume* best = nullptr;
        float best_dist = std::numeric_limits<float>::max();
        for (const LadderVolume& lad : ladders_)
        {
            if (feet_z < lad.base_z - 2.2F || feet_z > lad.top_z + 0.25F)
                continue;
            if (feet_z >= lad.top_z - 0.35F && pre_step.grounded)
                continue;
            const float cx = std::clamp(pre_step.position.x, lad.min_x, lad.max_x);
            const float cy = std::clamp(pre_step.position.y, lad.min_y, lad.max_y);
            const float gx = cx - pre_step.position.x;
            const float gy = cy - pre_step.position.y;
            const float dist = std::hypot(gx, gy);
            if (dist <= reach && dist < best_dist)
            {
                if (IsHorizontalSegmentBlockedByClosedDoor(
                        pre_step.position.x, pre_step.position.y, cx, cy, pre_step.position.z))
                {
                    continue;
                }
                if (dist > 0.40F)
                {
                    const asset::Float3IR dir{.x = gx / dist, .y = gy / dist, .z = 0.0F};
                    if (RaycastActiveBvh(pre_step.position, dir, dist - 0.35F).has_value())
                        continue;
                }
                best_dist = dist;
                best = &lad;
            }
        }
        if (best == nullptr)
            return false;
        const float to_x = best->center_x - pre_step.position.x;
        const float to_y = best->center_y - pre_step.position.y;
        const float to_len = std::hypot(to_x, to_y);
        const float dot_toward =
            (move_len > 0.1F && to_len > 1.0e-4F)
                ? ((move_x * to_x + move_y * to_y) / (move_len * to_len))
                : 0.0F;
        const bool pulling_away = (move_len > 0.1F && dot_toward < -0.50F);
        const bool climbing_up =
            (jump_pressed && !pulling_away) || (move_len > 0.1F && dot_toward > 0.30F);
        const bool climbing_down = !climbing_up && pulling_away && !pre_step.grounded;
        if (!climbing_up && !climbing_down)
            return false;
        if (climbing_down)
        {
            const float next_z = pre_step.position.z - kMissionLadderClimbSpeed * dt;
            if (!std::isfinite(next_z))
                return false;
            const float drop_dist = pre_step.position.z - next_z;
            if (drop_dist > 0.0F)
            {
                asset::Float3IR down_origin{
                    .x = pre_step.position.x,
                    .y = pre_step.position.y,
                    .z = pre_step.position.z - 0.05F,
                };
                float remaining = drop_dist + kMissionPlayerColliderRadius;
                constexpr float kRungFootprintPad = 0.10F;
                const bool inside_ladder_xy =
                    pre_step.position.x >= best->min_x - kRungFootprintPad &&
                    pre_step.position.x <= best->max_x + kRungFootprintPad &&
                    pre_step.position.y >= best->min_y - kRungFootprintPad &&
                    pre_step.position.y <= best->max_y + kRungFootprintPad;
                for (int probe_iter = 0; probe_iter < 8 && remaining > 0.0F; ++probe_iter)
                {
                    const auto hit = RaycastActiveBvh(
                        down_origin,
                        {.x = 0.0F, .y = 0.0F, .z = -1.0F},
                        remaining);
                    if (!hit.has_value())
                        break;
                    const float surf_z = down_origin.z - hit->distance;
                    if (!std::isfinite(surf_z))
                        break;
                    if (inside_ladder_xy && surf_z > best->base_z + 0.35F &&
                        surf_z < best->top_z - 0.25F)
                    {
                        const float advance = hit->distance + 0.05F;
                        down_origin.z -= advance;
                        remaining -= advance;
                        continue;
                    }
                    out_character = pre_step;
                    out_character.position.z = surf_z + kMissionPlayerColliderRadius;
                    out_character.velocity = {};
                    out_character.grounded = hit->normal.z > kMissionSpawnWalkableNormalZ;
                    return true;
                }
            }
            const float next_feet = next_z - kMissionPlayerColliderRadius;
            if (next_feet <= best->base_z)
            {
                const float clamped_z = best->base_z + kMissionPlayerColliderRadius;
                const auto floor = RaycastWalkableZFloorDown(
                    {.x = pre_step.position.x, .y = pre_step.position.y, .z = clamped_z + 0.25F},
                    kMissionPlayerColliderRadius + 0.6F);
                out_character = pre_step;
                out_character.position.z = clamped_z;
                out_character.velocity = {};
                out_character.grounded = floor.has_value();
                return true;
            }
            out_character = pre_step;
            out_character.position.z = next_z;
            out_character.velocity = {.x = 0.0F, .y = 0.0F, .z = -kMissionLadderClimbSpeed};
            out_character.grounded = false;
            return true;
        }
        const float next_z = pre_step.position.z + kMissionLadderClimbSpeed * dt;
        if (!std::isfinite(next_z))
            return false;
        const float rise_dist = next_z - pre_step.position.z;
        if (rise_dist > 0.0F)
        {
            const asset::Float3IR up_origin{
                .x = pre_step.position.x,
                .y = pre_step.position.y,
                .z = pre_step.position.z + 0.05F,
            };
            if (RaycastActiveBvh(
                    up_origin,
                    {.x = 0.0F, .y = 0.0F, .z = 1.0F},
                    rise_dist + kMissionPlayerColliderRadius)
                    .has_value())
            {
                return false;
            }
        }
        const float next_feet = next_z - kMissionPlayerColliderRadius;
        if (next_feet >= best->top_z - 0.45F)
        {
            static constexpr std::array<std::pair<float, float>, 4U> kCardinals{{
                {1.0F, 0.0F},
                {-1.0F, 0.0F},
                {0.0F, 1.0F},
                {0.0F, -1.0F},
            }};
            std::array<std::size_t, 4U> order{0U, 1U, 2U, 3U};
            if (move_len > 0.1F)
            {
                std::sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b) {
                    const float da =
                        kCardinals[a].first * move_x + kCardinals[a].second * move_y;
                    const float db =
                        kCardinals[b].first * move_x + kCardinals[b].second * move_y;
                    return da > db;
                });
            }
            for (const std::size_t idx : order)
            {
                const float dx = kCardinals[idx].first;
                const float dy = kCardinals[idx].second;
                for (const float offset : {2.0F, 3.0F, 4.0F})
                {
                    const float tx = best->center_x + dx * offset;
                    const float ty = best->center_y + dy * offset;
                    const asset::Float3IR probe{.x = tx, .y = ty, .z = best->top_z + 1.8F};
                    const auto floor_hit = RaycastWalkableZFloorDown(probe, 3.8F);
                    if (!floor_hit.has_value())
                        continue;
                    const float floor_z = probe.z - floor_hit->distance;
                    if (!std::isfinite(floor_z) || std::fabs(floor_z - best->top_z) > 1.2F)
                        continue;
                    const float clear_z = floor_z + 1.5F;
                    if (IsHorizontalSegmentBlockedByClosedDoor(
                            pre_step.position.x, pre_step.position.y, tx, ty, clear_z))
                    {
                        continue;
                    }
                    const float sx = tx - pre_step.position.x;
                    const float sy = ty - pre_step.position.y;
                    const float s_len = std::hypot(sx, sy);
                    if (s_len > 0.1F &&
                        RaycastActiveBvh(
                            {.x = pre_step.position.x, .y = pre_step.position.y, .z = clear_z},
                            {.x = sx / s_len, .y = sy / s_len, .z = 0.0F},
                            s_len)
                            .has_value())
                    {
                        continue;
                    }
                    if (!HasClearFloorHeadroom(tx, ty, floor_z))
                        continue;
                    bool radial_clear = true;
                    static constexpr std::array<std::pair<float, float>, 8U> kHeadroomRing{{
                        {1.0F, 0.0F},
                        {0.70710678F, 0.70710678F},
                        {0.0F, 1.0F},
                        {-0.70710678F, 0.70710678F},
                        {-1.0F, 0.0F},
                        {-0.70710678F, -0.70710678F},
                        {0.0F, -1.0F},
                        {0.70710678F, -0.70710678F},
                    }};
                    const float ring_r = 0.75F * kMissionPlayerColliderRadius;
                    for (const auto& [rx, ry] : kHeadroomRing)
                    {
                        if (!HasClearFloorHeadroom(tx + rx * ring_r, ty + ry * ring_r, floor_z))
                        {
                            radial_clear = false;
                            break;
                        }
                    }
                    if (!radial_clear)
                        continue;
                    out_character = pre_step;
                    out_character.position = {
                        .x = tx, .y = ty, .z = floor_z + kMissionPlayerColliderRadius};
                    out_character.velocity = {};
                    out_character.grounded = true;
                    return true;
                }
            }
            const float top_center_z = best->top_z + kMissionPlayerColliderRadius;
            const auto fallback_floor = RaycastWalkableZFloorDown(
                {.x = pre_step.position.x, .y = pre_step.position.y, .z = top_center_z + 0.25F},
                kMissionPlayerColliderRadius + 0.6F);
            out_character = pre_step;
            out_character.position.z = top_center_z;
            out_character.velocity = {};
            out_character.grounded = fallback_floor.has_value();
            return true;
        }
        out_character = pre_step;
        out_character.position.z = next_z;
        out_character.velocity = {.x = 0.0F, .y = 0.0F, .z = kMissionLadderClimbSpeed};
        out_character.grounded = false;
        return true;
    }

    void TryMantleReachableLedge(
        const gameplay::CharacterState& pre_step,
        const float dir_x,
        const float dir_y,
        gameplay::CharacterState& out_character) const noexcept
    {
        if (bvh_.empty() || !IsFiniteFloat3(pre_step.position))
            return;
        const float dir_len = std::hypot(dir_x, dir_y);
        if (!std::isfinite(dir_len) || dir_len <= 1.0e-4F)
            return;
        const float ux = dir_x / dir_len;
        const float uy = dir_y / dir_len;
        const float feet_z = pre_step.position.z - kMissionPlayerColliderRadius;
        const float max_probe = kMissionPlayerColliderRadius + 1.8F;
        std::optional<gameplay::SpatialRaycastHit> wall_hit;
        for (const float dz : {1.5F, 2.8F})
        {
            const auto hit = RaycastActiveBvh(
                {.x = pre_step.position.x, .y = pre_step.position.y, .z = feet_z + dz},
                {.x = ux, .y = uy, .z = 0.0F},
                max_probe);
            if (hit.has_value() && std::fabs(hit->normal.z) < 0.55F &&
                (!wall_hit.has_value() || hit->distance < wall_hit->distance))
            {
                wall_hit = hit;
            }
        }
        if (!wall_hit.has_value())
            return;
        const float tx = pre_step.position.x + ux * (wall_hit->distance + 1.2F);
        const float ty = pre_step.position.y + uy * (wall_hit->distance + 1.2F);
        if (IsHorizontalSegmentBlockedByClosedDoor(
                pre_step.position.x, pre_step.position.y, tx, ty, feet_z + 1.5F))
        {
            return;
        }
        const float probe_top = feet_z + kMissionMantleMaxHeight + 0.6F;
        const asset::Float3IR down_origin{.x = tx, .y = ty, .z = probe_top};
        const auto floor_hit = RaycastWalkableZFloorDown(down_origin, kMissionMantleMaxHeight + 0.1F);
        if (!floor_hit.has_value() || !(floor_hit->normal.z >= 0.70F))
            return;
        const float floor_z = probe_top - floor_hit->distance;
        const float gain = floor_z - feet_z;
        if (!std::isfinite(gain) || gain < 1.0F || gain > kMissionMantleMaxHeight)
            return;
        if (const auto ceil_hit = RaycastActiveBvh(
                {.x = pre_step.position.x, .y = pre_step.position.y, .z = feet_z + 1.8F},
                {.x = 0.0F, .y = 0.0F, .z = 1.0F},
                gain + 1.4F))
        {
            if (ceil_hit->distance >= 0.0F)
                return;
        }
        if (IsHorizontalSegmentBlockedByClosedDoor(
                pre_step.position.x, pre_step.position.y, tx, ty, floor_z + 1.5F))
        {
            return;
        }
        const auto top_wall = RaycastActiveBvh(
            {.x = pre_step.position.x, .y = pre_step.position.y, .z = floor_z + 1.5F},
            {.x = ux, .y = uy, .z = 0.0F},
            wall_hit->distance + 1.2F);
        if (top_wall.has_value() || !HasClearFloorHeadroom(tx, ty, floor_z))
            return;
        out_character.position = {.x = tx, .y = ty, .z = floor_z + kMissionPlayerColliderRadius};
        out_character.velocity = {};
        out_character.grounded = true;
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

    [[nodiscard]] bool HasPlayerGroundContact(gameplay::CharacterState probe) const noexcept
    {
        gameplay::CharacterControllerParams params{};
        params.radius = kMissionPlayerColliderRadius;
        probe.position.z -= 0.01F;
        return gameplay::StepCharacter(probe, {}, params, nearby_triangles_, 0.0F).grounded;
    }

    void QueryActorTriangles(gameplay::CharacterState& actor, float pad, float dt)
    {
        // At the maximum 250 ms tick even a fast restored fall must travel
        // less than one collider radius per substep (32 substeps including gravity).
        constexpr float max_fall_speed = 150.0F;
        if (!bvh_.empty() && actor.velocity.z < -max_fall_speed)
            actor.velocity.z = -max_fall_speed;
        // The same candidate list serves every substep, including landings
        // on a lower floor outside the horizontal search radius.
        const float fall = std::max(0.0F, kMissionActorGravity * dt - actor.velocity.z) * dt;
        QueryNearbyTriangles(actor.position, pad, std::max(0.0F, fall + kMissionPlayerColliderRadius - pad));
    }

    void QueryNearbyTriangles(const asset::Float3IR& center, const float pad,
        const float extra_below = 0.0F)
    {
        nearby_triangles_.clear();
        if (bvh_.empty() || !IsFiniteFloat3(center) || !std::isfinite(pad) || !(pad > 0.0F))
            return;

        const asset::Float3IR minimum{
            .x = center.x - pad,
            .y = center.y - pad,
            .z = center.z - pad - extra_below,
        };
        const asset::Float3IR maximum{
            .x = center.x + pad,
            .y = center.y + pad,
            .z = center.z + pad,
        };
        if (any_door_opened_ && !active_bvh_.empty())
        {
            active_bvh_.QueryAabb(minimum, maximum, nearby_triangle_indices_);
            const auto active_tris = active_bvh_.triangles();
            nearby_triangles_.reserve(nearby_triangle_indices_.size());
            for (const std::uint32_t idx : nearby_triangle_indices_)
            {
                if (idx < active_tris.size())
                    nearby_triangles_.push_back(active_tris[idx]);
            }
            return;
        }
        bvh_.QueryAabb(minimum, maximum, nearby_triangle_indices_);
        const auto all_triangles = bvh_.triangles();
        nearby_triangles_.reserve(nearby_triangle_indices_.size());
        for (const std::uint32_t idx : nearby_triangle_indices_)
        {
            if (idx < exempt_triangle_flags_.size() && exempt_triangle_flags_[idx] != 0U)
                continue;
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
        const float player_z_max =
            point.z + std::max(kMissionPlayerColliderRadius + 0.5F, 3.7F);
        return box.max.z >= player_z_min && box.min.z <= player_z_max;
    }

    [[nodiscard]] static bool IsSegmentBlockedByPopCoverBox(
        const asset::Float3IR& from,
        const asset::Float3IR& to,
        const PopCoverBox& box,
        const bool check_height = false) noexcept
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
        if (check_height && !slab(from.z, to.z - from.z, box.min.z, box.max.z))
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

    // An upright capsule is the union of equal spheres along its axis.
    // At entry into its infinite cylinder, the ray height picks the first
    // sphere touched. Clamp to the end caps for steep shots. This lets the
    // shared hitscan resolver order contacts and clip them to the wall range.
    [[nodiscard]] static asset::Float3IR ManualAimSphereCentre(const MissionNpcEntry& npc,
        const asset::Float3IR& origin, const asset::Float3IR& direction) noexcept
    {
        constexpr double radius = kMissionPlayerColliderRadius;
        const auto& base = npc.character.position;
        const double x = static_cast<double>(base.x) - origin.x;
        const double y = static_cast<double>(base.y) - origin.y;
        const double dx = direction.x;
        const double dy = direction.y;
        const double a = dx * dx + dy * dy;
        const double b = x * dx + y * dy;
        const double c = x * x + y * y - radius * radius;
        double entry = 0.0;
        if (c > 0.0 && a > 0.0 && b > 0.0)
        {
            // A horizontal miss is rejected by the sphere test as well.
            const double discriminant = std::max(0.0, b * b - a * c);
            entry = c / (b + std::sqrt(discriminant));
        }
        const double low = base.z;
        const double high = npc.upper_cap_centre_z();
        return {base.x, base.y,
            static_cast<float>(std::clamp(origin.z + entry * direction.z, low, high))};
    }

    [[nodiscard]] asset::Float3IR PlayerMuzzle(
        const TacticalGameplaySession& session) const noexcept
    {
        const float player_feet_z = session.character.position.z - kMissionPlayerColliderRadius;
        const float muzzle_height =
            (session.crouching || in_cover_)
                ? kMissionPlayerCrouchingMuzzleHeightAboveFeet
                : kMissionPlayerStandingMuzzleHeightAboveFeet;
        return {
            .x = session.character.position.x,
            .y = session.character.position.y,
            .z = player_feet_z + muzzle_height,
        };
    }

    [[nodiscard]] static std::optional<asset::Float3IR> SightDirection(
        const asset::Float3IR& shot_origin, const asset::Float3IR& aim_dir,
        std::optional<asset::Float3IR> sight_point) noexcept
    {
        if (sight_point)
        {
            // A camera collision behind the muzzle must never turn a shot
            // backwards. Keep the input direction for invalid or near-zero rays.
            const std::array<float, 3> delta{sight_point->x - shot_origin.x,
                sight_point->y - shot_origin.y, sight_point->z - shot_origin.z};
            const float ahead = delta[0] * aim_dir.x + delta[1] * aim_dir.y + delta[2] * aim_dir.z;
            const float length = std::hypot(delta[0], delta[1], delta[2]);
            if (std::isfinite(length) && std::isfinite(ahead) && ahead > 0.001F && length > 0.001F)
            {
                return asset::Float3IR{delta[0] / length, delta[1] / length, delta[2] / length};
            }
        }
        return std::nullopt;
    }

    struct PlayerShotTrace
    {
        float wall_range;
        gameplay::HitscanResult npc;
    };

    [[nodiscard]] PlayerShotTrace TracePlayerShot(const asset::Float3IR& shot_origin,
        const asset::Float3IR& aim_dir, float max_range, bool manual_aim) const noexcept
    {
        const float npc_torso_offset =
            kMissionActorTorsoTargetHeightAboveFeet - kMissionPlayerColliderRadius;

        float effective_max_range = max_range;
        if (!bvh_.empty())
        {
            if (const auto wall_hit =
                    RaycastActiveBvh(shot_origin, aim_dir, effective_max_range))
            {
                effective_max_range = wall_hit->distance;
            }
        }

        if (npcs_.empty())
            return {effective_max_range, {}};
        std::array<asset::Float3IR, kMaxMissionNpcs> positions{};
        std::array<bool, kMaxMissionNpcs> alive{};
        const std::size_t count = std::min(npcs_.size(), kMaxMissionNpcs);
        for (std::size_t i = 0U; i < count; ++i)
        {
            if (!npcs_[i].is_alive())
                continue;
            alive[i] = true;
            if (manual_aim)
                positions[i] = ManualAimSphereCentre(npcs_[i], shot_origin, aim_dir);
            else
            {
                positions[i] = npcs_[i].character.position;
                positions[i].z += npc_torso_offset;
            }
        }

        const float hit_radius = manual_aim ? kMissionPlayerColliderRadius : kMissionNpcHitRadius;
        // A hit volume can protrude through a thin wall. Check the
        // selected centre and retry without it if the level hides it.
        gameplay::HitscanResult hit{};
        for (;;)
        {
            hit = gameplay::ResolveHitscan(
                shot_origin,
                aim_dir,
                std::span<const asset::Float3IR>(positions.data(), count),
                std::span<const bool>(alive.data(), count),
                hit_radius,
                effective_max_range,
                {});
            if (!hit.hit || hit.target >= count ||
                !IsSegmentOccludedByBvh(shot_origin, positions[hit.target]))
                break;
            alive[hit.target] = false;
        }
        return {effective_max_range, hit};
    }

    void ResolvePlayerShot(
        const TacticalGameplaySession& session,
        const std::array<float, 3>& aim_forward,
        std::optional<asset::Float3IR> sight_point,
        const MissionSightMode sight_mode,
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

        const auto shot_origin = PlayerMuzzle(session);
        const auto sight = SightDirection(shot_origin, aim_dir, sight_point);
        if (sight)
            aim_dir = *sight;
        const bool manual_aim = sight && sight_mode == MissionSightMode::Manual;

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

        const auto [wall_range, hit] =
            TracePlayerShot(shot_origin, aim_dir, weapon_effective_range, manual_aim);
        float visual_distance = std::clamp(wall_range, 0.0F, 25.4F);
        bool consumed_by_door = false;
        if (!doors_.empty())
        {
            if (const auto door_hit =
                    RaycastLockedDoorPadlock(shot_origin, aim_dir, weapon_effective_range))
            {
                DestructibleDoorBarrier& door = doors_[door_hit->first];
                const float door_dist = door_hit->second;
                const bool npc_closer = hit.hit && hit.target < npcs_.size() &&
                    hit.distance + 1.0e-2F < door_dist;
                if (!npc_closer && IsPortalClearForPlayer(door) &&
                    !IsSegmentOccludedByNonDoorWall(shot_origin, aim_dir, door_dist, door))
                {
                    door.padlock_hp = gameplay::ApplyDamage(door.padlock_hp, weapon_damage);
                    if (!(door.padlock_hp > 0.0F))
                    {
                        door.padlock_hp = 0.0F;
                        door.unlocked = true;
                        door.opened = true;
                        RefreshDoorExemptions();
                        result.door_opened = true;
                        result.opened_door_id = door.id;
                    }
                    visual_distance = std::min(visual_distance, std::max(door_dist, 0.0F));
                    consumed_by_door = true;
                }
            }
        }
        if (!consumed_by_door && hit.hit && hit.target < npcs_.size())
        {
            visual_distance = std::min(visual_distance, std::max(hit.distance, 0.0F));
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
                    const asset::Float3IR impact{
                        shot_origin.x + aim_dir.x * hit.distance,
                        shot_origin.y + aim_dir.y * hit.distance,
                        shot_origin.z + aim_dir.z * hit.distance};
                    // Manual fire can clear low cover. Apply the same upper
                    // cap fraction to the crouched body instead of the
                    // much taller assisted sphere.
                    const bool hits_cover_box = manual_aim
                        ? IsSegmentBlockedByPopCoverBox(shot_origin, impact, npc_box,
                              /*check_height=*/true)
                        : IsSegmentBlockedByPopCoverBox(
                              session.character.position, target.character.position, npc_box);
                    const float npc_torso_offset =
                        kMissionActorTorsoTargetHeightAboveFeet - kMissionPlayerColliderRadius;
                    const float hit_radius = manual_aim ? kMissionPlayerColliderRadius : kMissionNpcHitRadius;
                    const float top_centre = manual_aim
                        ? target.upper_cap_centre_z()
                        : target.character.position.z + npc_torso_offset;
                    const bool is_exposed_head =
                        !hits_cover_box && impact.z > top_centre + hit_radius * 0.65F;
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
                    if (target.in_cover && target.peeking_from_cover)
                    {
                        target.peeking_from_cover = false;
                        target.cover_cycle_seconds = 0.0F;
                        target.burst_shots_remaining = 0U;
                        result.npc_suppressed = true;
                    }
                    AlertNpcToPosition(target, session.character.position, result);
                }
            }
        }

        const float visual_start = std::min(1.4F, visual_distance * 0.5F);
        result.player_shot = PlayerShotSegment{
            .start = {
                shot_origin.x + aim_dir.x * visual_start,
                shot_origin.y + aim_dir.y * visual_start,
                shot_origin.z + aim_dir.z * visual_start,
            },
            .end = {
                shot_origin.x + aim_dir.x * visual_distance,
                shot_origin.y + aim_dir.y * visual_distance,
                shot_origin.z + aim_dir.z * visual_distance,
            },
        };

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
            const asset::Float3IR npc_los_pos{
                .x = npc.character.position.x,
                .y = npc.character.position.y,
                .z = npc.character.position.z +
                     (kMissionActorLosTargetHeightAboveFeet - kMissionPlayerColliderRadius),
            };
            if (!bvh_.empty() && IsSegmentOccludedByBvh(shot_origin, npc_los_pos))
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
        const asset::Float3IR& to,
        asset::Float3IR* const impact = nullptr) const noexcept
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
        const auto hit = RaycastActiveBvh(from, dir, dist - 1.0e-3F);
        if (hit && impact)
            *impact = {from.x + dir.x * hit->distance, from.y + dir.y * hit->distance,
                from.z + dir.z * hit->distance};
        return hit.has_value();
    }

    [[nodiscard]] std::optional<MissionWaypoint> NearestAliveNpcWaypoint() const noexcept
    {
        std::optional<MissionWaypoint> best;
        double best_dist_sq = std::numeric_limits<double>::infinity();
        const asset::Float3IR ref_pos =
            IsFiniteFloat3(last_player_position_) ? last_player_position_ : asset::Float3IR{};
        for (const MissionNpcEntry& npc : npcs_)
        {
            if (npc.defeated || !npc.health.alive || !IsFiniteFloat3(npc.character.position))
                continue;
            const double d2 = npc.distance_squared_to(ref_pos);
            if (std::isfinite(d2) && (!best.has_value() || d2 < best_dist_sq))
            {
                best_dist_sq = d2;
                best = MissionWaypoint{npc.character.position,
                    npc.upper_cap_centre_z() + kMissionPlayerColliderRadius, npc.id};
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

    // NPCs use the same horizontal footprint as the terrain controller.
    // Resolve in roster order, so each guard sees the positions already
    // accepted this step. No extra separation state is needed in a save.
    [[nodiscard]] gameplay::CharacterState SpaceNpcStep(
        std::size_t index, const gameplay::CharacterState& proposed,
        gameplay::CharacterControllerParams params, float dt) const noexcept
    {
        const auto& npc = npcs_[index];
        const auto& before = npc.character;
        if (!(dt > 0.0F) || !before.grounded || npc.cover_box_index >= 0 ||
            (!bvh_.empty() && !proposed.grounded))
            return proposed;

        constexpr float diameter = 2.0F * kMissionPlayerColliderRadius;
        const float travel = params.move_speed * dt;
        const auto& p = before.position;
        float dx = proposed.position.x - p.x;
        float dy = proposed.position.y - p.y;
        // Compare the entire horizontal segment with each footprint so
        // even the longest simulation tick cannot skip over a neighbour.
        const auto intersects = [&](std::size_t j, float mx, float my, bool final_check) {
            const auto& other = npcs_[j];
            if (index == j || !other.is_alive() || !other.character.grounded)
                return false;
            const auto& q = other.character.position;
            const float x = p.x - q.x, y = p.y - q.y;
            if (std::fabs(x) > diameter + std::fabs(mx) ||
                std::fabs(y) > diameter + std::fabs(my) || std::fabs(p.z - q.z) >= diameter)
                return false;
            const float length_sq = mx * mx + my * my;
            const float t = length_sq > 0.0F
                ? std::clamp(-(x * mx + y * my) / length_sq, 0.0F, 1.0F) : 0.0F;
            const float sx = x + t * mx, sy = y + t * my;
            // An existing overlap may take several ticks to clear. Never
            // deepen it or introduce a new one while resolving another pair.
            const float limit_sq = final_check
                ? std::min(diameter * diameter, x * x + y * y) - 0.001F
                : diameter * diameter;
            return sx * sx + sy * sy < limit_sq && !IsSegmentOccludedByBvh(p, q);
        };
        bool adjusted = false;
        for (std::size_t j = 0; j < npcs_.size(); ++j)
        {
            if (!intersects(j, dx, dy, false))
                continue;
            const auto& q = npcs_[j].character.position;
            const float x = p.x - q.x, y = p.y - q.y;

            // Keep tangential motion. A pair already inside the footprint
            // separates at no more than walking speed, even at a shared spawn.
            const float gap = std::hypot(x, y);
            const float nx = gap > 0.0001F ? x / gap : (index < j ? -1.0F : 1.0F);
            const float ny = gap > 0.0001F ? y / gap : 0.0F;
            const float correction = diameter - gap - (nx * dx + ny * dy);
            if (correction <= 0.0001F)
                continue;
            dx += nx * correction;
            dy += ny * correction;
            const float length = std::hypot(dx, dy);
            if (length > travel)
            {
                dx *= travel / length;
                dy *= travel / length;
            }
            adjusted = true;
        }
        if (!adjusted)
            return proposed;

        // Re-run the controller from the original pose, never push through
        // a wall by editing a position after collision resolution.
        params.move_speed = std::min(params.move_speed, std::hypot(dx, dy) / dt);
        const auto candidate = StepCharacterSubstepped(before,
            gameplay::CharacterInput{.move = {dx, dy, 0.0F}}, params, nearby_triangles_, dt);
        const auto& to = candidate.position;
        auto stopped = before;
        stopped.velocity = {};
        if (!bvh_.empty() &&
            (!candidate.grounded || std::fabs(to.z - p.z) > kMissionSpawnSameLevelMaxStepZ ||
                !RaycastWalkableZFloorDown(to, params.radius + kMissionSpawnSameLevelMaxStepZ) ||
                !HasClearFloorHeadroom(to.x, to.y, to.z - params.radius) ||
                IsSegmentOccludedByBvh(p, to)))
            return stopped;
        // A later neighbour or a wall slide may have redirected the move.
        for (std::size_t j = 0; j < npcs_.size(); ++j)
            if (intersects(j, to.x - p.x, to.y - p.y, true))
                return stopped;
        return candidate;
    }

    void StepNpcs(
        TacticalGameplaySession& session,
        const float dt,
        TacticalWorldStepResult& result)
    {
        const gameplay::NpcVisionParams vision_params{};
        const gameplay::NpcAwarenessParams awareness_params{};
        const asset::Float3IR player_los_target{
            .x = session.character.position.x,
            .y = session.character.position.y,
            .z = session.character.position.z +
                 (kMissionActorLosTargetHeightAboveFeet - kMissionPlayerColliderRadius),
        };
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
                if (IsSegmentOccludedByBvh(eye, player_los_target))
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
                else
                {
                    result.npc_re_alerted = true;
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
                            const float box_player_dist =
                                HorizontalDistanceToBox(session.character.position, box);
                            if (std::isfinite(box_player_dist) &&
                                box_player_dist < kMissionNpcCoverCloseQuartersBreakDistance)
                            {
                                ReleaseNpcCover(npc);
                                result.npc_flanked_out_of_cover = true;
                                released_this_step = true;
                            }
                            else
                            {
                                const asset::Float3IR hide_normal =
                                    BoxFaceNormalAtPoint(box, npc.character.position);
                                if (std::isfinite(plen) && plen > 1.0e-4F)
                                {
                                    const float flank_dot =
                                        (px / plen) * hide_normal.x +
                                        (py / plen) * hide_normal.y;
                                    if (flank_dot > kMissionNpcCoverFlankDotThreshold)
                                    {
                                        ReleaseNpcCover(npc);
                                        result.npc_flanked_out_of_cover = true;
                                        released_this_step = true;
                                    }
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
                        InitializeNpcCoverCycleForIndex(npc, npc_idx, false);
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
                            InitializeNpcCoverCycleForIndex(npc, npc_idx, true);
                            result.npc_entered_cover = true;
                        }
                    }
                }
            }

            // Stop for a suppressive shot at weapon range, then close the
            // remaining gap during cooldown. Once close enough to deal
            // damage, hold position through the whole firing cycle.
            const float hold_range = npc.weapon.cooldown_seconds > 0.0F
                ? kMissionNpcDirectHitRange : kMissionNpcWeaponRange;
            asset::Float3IR desired_move{};
            float move_speed = kMissionNpcMoveSpeed;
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
            else if (gameplay::NpcHoldsPositionToAim(npc.ai.state, sees_player) &&
                     (npc.ai.state != gameplay::NpcState::Chasing ||
                         npc.distance_squared_to(session.character.position) <= hold_range * hold_range))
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
                // Keep the two arrival areas apart on short horizontal legs.
                // Allow at least a second for a normal traverse between them.
                const float span = std::hypot(waypoints[1].x - waypoints[0].x,
                    waypoints[1].y - waypoints[0].y);
                const float arrival = std::min(kMissionNpcArriveRadius, span * 0.125F);
                const gameplay::NpcPatrolPlan plan = gameplay::PlanNpcPatrol(
                    npc.character.position, waypoints, target_wp, arrival, npc.facing);
                if (span > 1.0e-4F && npc.ai.state == gameplay::NpcState::Patrol)
                {
                    const auto& target = waypoints[plan.waypoint];
                    const float distance = std::hypot(target.x - npc.character.position.x,
                        target.y - npc.character.position.y);
                    constexpr float min_leg_seconds = 1.0F;
                    // A guard returning from a chase can still close a long gap.
                    if (distance <= span + arrival)
                        move_speed = std::min(move_speed, (span - 2.0F * arrival) / min_leg_seconds);
                }
                npc.patrol_to_b = (plan.waypoint == 1U);
                npc.facing = plan.facing;
                desired_move = plan.move;
            }

            const float npc_query_pad =
                kMissionPlayerColliderRadius + (kMissionNpcMoveSpeed * dt) + 8.0F;
            QueryActorTriangles(npc.character, npc_query_pad, dt);

            gameplay::CharacterControllerParams npc_params{};
            npc_params.radius = kMissionPlayerColliderRadius;
            npc_params.move_speed = move_speed;
            npc_params.gravity = bvh_.empty() ? 0.0F : kMissionActorGravity;
            npc_params.jump_speed = 0.0F;

            const gameplay::CharacterInput npc_input{
                .move = desired_move,
                .jump_requested = false,
            };
            const auto proposed = StepCharacterSubstepped(
                npc.character, npc_input, npc_params, nearby_triangles_, dt);
            npc.character = SpaceNpcStep(npc_idx, proposed, npc_params, dt);
            if (nearby_triangles_.empty())
                npc.character.grounded = bvh_.empty() && npc.character.velocity.z == 0.0F;
            RecoverFallenPatrol(npc_idx, npc);

            if (npc.cover_box_index >= 0 && !npc.in_cover && active_cover_spot.has_value())
            {
                const float d = std::hypot(
                    active_cover_spot->x - npc.character.position.x,
                    active_cover_spot->y - npc.character.position.y);
                if (std::isfinite(d) && d <= kMissionNpcCoverArriveRadius)
                {
                    InitializeNpcCoverCycleForIndex(npc, npc_idx, true);
                    result.npc_entered_cover = true;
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
                // Vision can clear a barrier while the weapon is still behind it.
                const asset::Float3IR muzzle{npc.character.position.x, npc.character.position.y,
                    npc.character.position.z + kMissionNpcMuzzleHeightOffset};
                if (!IsFiniteFloat3(muzzle))
                    continue;
                auto endpoint = player_los_target;
                const bool blocked = IsSegmentOccludedByBvh(muzzle, player_los_target, &endpoint);
                const bool first_shot = !result.firing_npc_index.has_value();
                if (first_shot)
                {
                    result.firing_npc_index = npc_idx;
                    result.firing_npc_muzzle_pos = muzzle;
                    result.firing_npc_endpoint = endpoint;
                }
                if (blocked)
                    continue;
                const bool cover_blocked = IsFireBlockedByActiveCover(
                    npc.character.position,
                    session.character.position,
                    session.crouching);
                const asset::Float3IR eye{
                    .x = npc.character.position.x + vision_params.up.x * vision_params.eye_height,
                    .y = npc.character.position.y + vision_params.up.y * vision_params.eye_height,
                    .z = npc.character.position.z + vision_params.up.z * vision_params.eye_height,
                };
                const bool los_clear = !IsSegmentOccludedByBvh(eye, player_los_target);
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
                        if (first_shot)
                            result.firing_npc_hit_player = true;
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

    void EvaluateActiveTriggers(const gameplay::CharacterState& player) noexcept
    {
        if (!mission_graph_.has_value())
            return;

        const auto& player_pos = player.position;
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
                // Keep the zone armed while jumping or falling through it.
                if (trigger.objective_id == kMissionExtractObjectiveId && !player.grounded)
                    continue;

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

        EvaluateActiveTriggers(session.character);

        if (const auto neutralize_state = mission_graph_->StateOf(kMissionNeutralizeObjectiveId);
            neutralize_state.has_value() &&
            *neutralize_state == gameplay::MissionObjectiveState::Active &&
            live_npc_count() == 0U)
        {
            (void)mission_graph_->NotifyGroupEliminated(kMissionHostileGroupId);
            // Re-evaluate triggers in case a downstream stage became active while the
            // player is already standing inside its zone.
            EvaluateActiveTriggers(session.character);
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
                std::fabs(dz) <= std::max(kMissionPlayerColliderRadius + 0.5F, 4.5F))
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
    std::vector<LadderVolume> ladders_;
    std::vector<PopCoverBox> pop_cover_boxes_;
    std::vector<MissionNpcEntry> npcs_;
    struct PatrolRecovery
    {
        std::array<float, 3> start{};
        bool repaired = false;
    };
    std::array<std::optional<PatrolRecovery>, kMaxMissionNpcs> patrol_recovery_{};
    std::vector<MissionTriggerEntry> triggers_;
    std::vector<MissionPickupState> pickups_;
    std::optional<gameplay::MissionGraphRuntime> mission_graph_{};
    bool in_cover_ = false;
    std::optional<std::uint32_t> active_cover_segment_index_{};
    std::optional<std::uint32_t> active_pop_cover_box_index_{};
    // Level-owned, so loading an airborne checkpoint cannot replace the recovery point.
    std::optional<asset::Float3IR> supported_player_spawn_;
    asset::Float3IR last_player_position_{};
    std::uint32_t player_armor_ = kMaxMissionPlayerArmor;
    float danger_level_ = 0.0F;
    std::uint32_t shots_hit_ = 0U;
    std::uint32_t npcs_neutralized_ = 0U;
    float total_damage_taken_ = 0.0F;
    gameplay::BallisticProjectilePool projectiles_{};
    std::uint32_t throwables_spawned_ = 0U;
    std::uint32_t throwable_bounces_ = 0U;
    std::uint32_t throwable_detonations_ = 0U;
    std::uint32_t throwable_splash_hits_ = 0U;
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
    static bool FilterOpenDoorTriangle(
        const void* const context,
        const std::uint32_t triangle_index,
        const float /*u*/,
        const float /*v*/) noexcept
    {
        const auto* self = static_cast<const TacticalMissionWorld*>(context);
        if (self == nullptr || triangle_index >= self->exempt_triangle_flags_.size())
            return true;
        return self->exempt_triangle_flags_[triangle_index] == 0U;
    }

    struct NonDoorWallFilterContext final
    {
        const TacticalMissionWorld* world = nullptr;
        const DestructibleDoorBarrier* target_door = nullptr;
    };

    static bool FilterNonDoorWallTriangle(
        const void* const context,
        const std::uint32_t triangle_index,
        const float /*u*/,
        const float /*v*/) noexcept
    {
        const auto* ctx = static_cast<const NonDoorWallFilterContext*>(context);
        if (ctx == nullptr || ctx->world == nullptr)
            return true;
        if (triangle_index < ctx->world->exempt_triangle_flags_.size() &&
            ctx->world->exempt_triangle_flags_[triangle_index] != 0U)
        {
            return false;
        }
        if (ctx->target_door != nullptr &&
            std::binary_search(ctx->target_door->blocked_triangle_indices.begin(),
                ctx->target_door->blocked_triangle_indices.end(), triangle_index))
        {
            return false;
        }
        return true;
    }

    [[nodiscard]] bool IsSegmentOccludedByNonDoorWall(
        const asset::Float3IR& origin,
        const asset::Float3IR& dir,
        const float door_dist,
        const DestructibleDoorBarrier& target_door) const noexcept
    {
        if (bvh_.empty() || !(door_dist > 1.0e-3F))
            return false;
        const NonDoorWallFilterContext ctx{.world = this, .target_door = &target_door};
        const auto wall = bvh_.RaycastFiltered(
            origin, dir, door_dist - 1.0e-3F, &FilterNonDoorWallTriangle, &ctx);
        return wall.has_value();
    }

    void RefreshDoorExemptions() noexcept
    {
        any_door_opened_ = false;
        active_bvh_ = {};
        if (exempt_triangle_flags_.empty())
            return;
        std::fill(exempt_triangle_flags_.begin(), exempt_triangle_flags_.end(), std::uint8_t{0U});
        for (const DestructibleDoorBarrier& door : doors_)
        {
            if (!door.opened)
                continue;
            any_door_opened_ = true;
            for (const std::uint32_t tri_idx : door.blocked_triangle_indices)
            {
                if (tri_idx < exempt_triangle_flags_.size())
                    exempt_triangle_flags_[tri_idx] = std::uint8_t{1U};
            }
        }
        if (!any_door_opened_ || bvh_.empty())
            return;
        try
        {
            const auto all_tris = bvh_.triangles();
            std::vector<gameplay::CollisionTriangle> filtered;
            filtered.reserve(all_tris.size());
            for (std::size_t i = 0U; i < all_tris.size(); ++i)
            {
                if (i < exempt_triangle_flags_.size() && exempt_triangle_flags_[i] != 0U)
                    continue;
                filtered.push_back(all_tris[i]);
            }
            if (auto rebuilt = gameplay::BuildSpatialBvh(filtered))
                active_bvh_ = std::move(*rebuilt);
        }
        catch (...)
        {
            // Fail-safe: RaycastActiveBvh and QueryNearbyTriangles fall back to exempt_triangle_flags_.
            active_bvh_ = {};
        }
    }

    template <typename PopType>
    void BuildDestructibleDoorsFromPop(const PopType& pop)
    {
        doors_.clear();
        exempt_triangle_flags_.clear();
        active_bvh_ = {};
        any_door_opened_ = false;
        if constexpr (requires { pop.game_objects; pop.game_objects.front().object_id; })
        {
            if (bvh_.empty() || pop.game_objects.empty())
                return;
            struct LeafRef final
            {
                std::uint32_t object_id = 0U;
                asset::Float3IR pos{};
                bool used = false;
            };
            std::vector<LeafRef> leaves;
            for (const auto& gob : pop.game_objects)
            {
                if (leaves.size() >= 2U * kMaxMissionDoors)
                    break;
                if (!pop_objects::IsInteractiveGlassMallDoorName(gob.name) ||
                    !IsFiniteFloat3(gob.position))
                    continue;
                leaves.push_back(LeafRef{
                    .object_id = gob.object_id,
                    .pos = gob.position,
                });
            }
            if (leaves.size() < 2U)
                return;
            const auto all_triangles = bvh_.triangles();
            for (std::size_t i = 0U; i < leaves.size() && doors_.size() < kMaxMissionDoors; ++i)
            {
                if (leaves[i].used)
                    continue;
                std::optional<std::size_t> best_j;
                float best_dist = 8.01F;
                for (std::size_t j = i + 1U; j < leaves.size(); ++j)
                {
                    if (leaves[j].used)
                        continue;
                    const float dz = std::fabs(leaves[j].pos.z - leaves[i].pos.z);
                    if (dz > 1.0F)
                        continue;
                    const float d = std::hypot(
                        leaves[j].pos.x - leaves[i].pos.x, leaves[j].pos.y - leaves[i].pos.y);
                    if (d >= 2.0F && d <= 8.0F && d < best_dist)
                    {
                        best_dist = d;
                        best_j = j;
                    }
                }
                if (!best_j)
                    continue;
                leaves[i].used = true;
                leaves[*best_j].used = true;
                const asset::Float3IR a = leaves[i].pos;
                const asset::Float3IR b = leaves[*best_j].pos;
                const float dx = b.x - a.x;
                const float dy = b.y - a.y;
                const float inv_len = 1.0F / best_dist;
                DestructibleDoorBarrier door{};
                door.id = std::min(leaves[i].object_id, leaves[*best_j].object_id);
                door.pair_object_id_a = leaves[i].object_id;
                door.pair_object_id_b = leaves[*best_j].object_id;
                door.center = {
                    .x = 0.5F * (a.x + b.x),
                    .y = 0.5F * (a.y + b.y),
                    .z = 0.5F * (a.z + b.z),
                };
                door.axis_u = {.x = dx * inv_len, .y = dy * inv_len, .z = 0.0F};
                door.normal_n = {.x = -door.axis_u.y, .y = door.axis_u.x, .z = 0.0F};
                door.half_span = std::clamp(best_dist - 0.15F, 0.5F * best_dist, 4.90F);
                door.slab_half_thickness = 0.70F;
                door.sill_min_z = door.center.z - 4.55F;
                door.head_max_z = door.center.z + 4.55F;
                door.padlock_min_z = door.center.z - 2.75F;
                door.padlock_max_z = door.center.z - 0.20F;
                door.padlock_half_width = 1.35F;
                door.padlock_hp = kMissionDoorPadlockMaxHp;

                const float query_r = door.half_span + door.slab_half_thickness + 0.5F;
                std::vector<std::uint32_t> candidates;
                bvh_.QueryAabb(
                    {door.center.x - query_r, door.center.y - query_r, door.sill_min_z - 0.5F},
                    {door.center.x + query_r, door.center.y + query_r, door.head_max_z + 0.5F},
                    candidates);
                for (const std::uint32_t idx : candidates)
                {
                    if (idx >= all_triangles.size())
                        continue;
                    const gameplay::CollisionTriangle& tri = all_triangles[idx];
                    const asset::Float3IR centroid{
                        .x = (tri.a.x + tri.b.x + tri.c.x) / 3.0F,
                        .y = (tri.a.y + tri.b.y + tri.c.y) / 3.0F,
                        .z = (tri.a.z + tri.b.z + tri.c.z) / 3.0F,
                    };
                    const float rx = centroid.x - door.center.x;
                    const float ry = centroid.y - door.center.y;
                    const float du = rx * door.axis_u.x + ry * door.axis_u.y;
                    const float dn = rx * door.normal_n.x + ry * door.normal_n.y;
                    const float du_a = (tri.a.x - door.center.x) * door.axis_u.x +
                        (tri.a.y - door.center.y) * door.axis_u.y;
                    const float du_b = (tri.b.x - door.center.x) * door.axis_u.x +
                        (tri.b.y - door.center.y) * door.axis_u.y;
                    const float du_c = (tri.c.x - door.center.x) * door.axis_u.x +
                        (tri.c.y - door.center.y) * door.axis_u.y;
                    const float max_abs_du =
                        std::max({std::fabs(du_a), std::fabs(du_b), std::fabs(du_c)});
                    if (std::fabs(du) > door.half_span || max_abs_du > door.half_span + 0.65F ||
                        std::fabs(dn) > door.slab_half_thickness ||
                        centroid.z < door.sill_min_z || centroid.z > door.head_max_z)
                    {
                        continue;
                    }
                    const float ex1 = tri.b.x - tri.a.x;
                    const float ey1 = tri.b.y - tri.a.y;
                    const float ez1 = tri.b.z - tri.a.z;
                    const float ex2 = tri.c.x - tri.a.x;
                    const float ey2 = tri.c.y - tri.a.y;
                    const float ez2 = tri.c.z - tri.a.z;
                    const float nx = ey1 * ez2 - ez1 * ey2;
                    const float ny = ez1 * ex2 - ex1 * ez2;
                    const float nz = ex1 * ey2 - ey1 * ex2;
                    const float n_len = std::sqrt(nx * nx + ny * ny + nz * nz);
                    if (!(n_len > 1.0e-5F))
                        continue;
                    const bool is_horizontal = std::fabs(nz / n_len) >= 0.85F;
                    if (is_horizontal)
                    {
                        // Preserve walkable floor polygons below/around the threshold; exempt
                        // thin elevated door-hardware caps (sill, push-bars, padlock handles)
                        // inside the doorway slab above the floor.
                        const float tri_z_min = std::min({tri.a.z, tri.b.z, tri.c.z});
                        const float dn_a = (tri.a.x - door.center.x) * door.normal_n.x +
                            (tri.a.y - door.center.y) * door.normal_n.y;
                        const float dn_b = (tri.b.x - door.center.x) * door.normal_n.x +
                            (tri.b.y - door.center.y) * door.normal_n.y;
                        const float dn_c = (tri.c.x - door.center.x) * door.normal_n.x +
                            (tri.c.y - door.center.y) * door.normal_n.y;
                        const float dn_span =
                            std::max({dn_a, dn_b, dn_c}) - std::min({dn_a, dn_b, dn_c});
                        if (tri_z_min <= door.center.z - 4.48F || dn_span > 0.85F)
                        {
                            continue;
                        }
                    }
                    door.blocked_triangle_indices.push_back(idx);
                }
                std::sort(door.blocked_triangle_indices.begin(),
                    door.blocked_triangle_indices.end());
                doors_.push_back(std::move(door));
            }
            if (!doors_.empty())
                exempt_triangle_flags_.assign(all_triangles.size(), std::uint8_t{0U});
        }
    }

    [[nodiscard]] std::optional<std::pair<std::size_t, float>> RaycastLockedDoorPadlock(
        const asset::Float3IR& origin,
        const asset::Float3IR& dir,
        const float max_range) const noexcept
    {
        if (doors_.empty() || !IsFiniteFloat3(origin) || !IsFiniteFloat3(dir) ||
            !(max_range > 0.0F) || !std::isfinite(max_range))
        {
            return std::nullopt;
        }
        std::optional<std::pair<std::size_t, float>> best;
        for (std::size_t i = 0U; i < doors_.size(); ++i)
        {
            const DestructibleDoorBarrier& door = doors_[i];
            if (door.opened || door.is_interact_door)
                continue;
            const float ox = origin.x - door.center.x;
            const float oy = origin.y - door.center.y;
            const float local_o[3]{
                ox * door.axis_u.x + oy * door.axis_u.y,
                ox * door.normal_n.x + oy * door.normal_n.y,
                origin.z,
            };
            const float local_d[3]{
                dir.x * door.axis_u.x + dir.y * door.axis_u.y,
                dir.x * door.normal_n.x + dir.y * door.normal_n.y,
                dir.z,
            };
            const float bmin[3]{
                -door.padlock_half_width, -door.slab_half_thickness, door.padlock_min_z};
            const float bmax[3]{
                door.padlock_half_width, door.slab_half_thickness, door.padlock_max_z};
            float tmin = 0.0F;
            float tmax = max_range;
            bool hit = true;
            for (int axis = 0; axis < 3; ++axis)
            {
                if (std::fabs(local_d[axis]) < 1.0e-6F)
                {
                    if (local_o[axis] < bmin[axis] || local_o[axis] > bmax[axis])
                    {
                        hit = false;
                        break;
                    }
                }
                else
                {
                    const float inv_d = 1.0F / local_d[axis];
                    float t0 = (bmin[axis] - local_o[axis]) * inv_d;
                    float t1 = (bmax[axis] - local_o[axis]) * inv_d;
                    if (t0 > t1)
                        std::swap(t0, t1);
                    tmin = std::max(tmin, t0);
                    tmax = std::min(tmax, t1);
                    if (tmin > tmax)
                    {
                        hit = false;
                        break;
                    }
                }
            }
            if (hit && tmin >= 0.0F && tmin <= max_range &&
                (!best.has_value() || tmin < best->second))
            {
                best = std::make_pair(i, tmin);
            }
        }
        return best;
    }

    void TryInteractNearestDoor(
        const TacticalGameplaySession& session,
        TacticalWorldStepResult& result) noexcept
    {
        if (doors_.empty() || !IsFiniteFloat3(session.character.position))
            return;
        std::optional<std::size_t> best_idx;
        float best_score = std::numeric_limits<float>::max();
        const asset::Float3IR pos = session.character.position;
        for (std::size_t i = 0U; i < doors_.size(); ++i)
        {
            const DestructibleDoorBarrier& door = doors_[i];
            if (!door.is_interact_door || door.opened ||
                !IsPortalClearForPlayer(door) || door.blocked_triangle_indices.empty())
            {
                continue;
            }
            const float rx = pos.x - door.center.x;
            const float ry = pos.y - door.center.y;
            const float du = rx * door.axis_u.x + ry * door.axis_u.y;
            const float dn = rx * door.normal_n.x + ry * door.normal_n.y;
            const float dz = std::fabs(pos.z - door.center.z);
            if (std::fabs(du) > door.half_span + 1.5F || std::fabs(dn) > 5.5F || dz > 6.0F)
                continue;

            const float clamped_du = door.half_span > 0.8F
                ? std::clamp(du, -(door.half_span - 0.8F), door.half_span - 0.8F)
                : 0.0F;
            const float probe_lo = door.sill_min_z + 1.0F;
            const float probe_hi = door.head_max_z - 0.5F;
            const float mid_z = 0.5F * door.sill_min_z + 0.5F * door.head_max_z;
            const float probe_z =
                (std::isfinite(probe_lo) && std::isfinite(probe_hi) && probe_lo <= probe_hi)
                    ? std::clamp(pos.z + 1.0F, probe_lo, probe_hi)
                    : mid_z;
            if (!std::isfinite(probe_z))
                continue;
            const asset::Float3IR origin{pos.x, pos.y, probe_z};
            const asset::Float3IR target{
                door.center.x + door.axis_u.x * clamped_du,
                door.center.y + door.axis_u.y * clamped_du,
                probe_z,
            };
            const float dx = target.x - origin.x;
            const float dy = target.y - origin.y;
            const float dist = std::hypot(dx, dy);
            if (dist > 0.1F)
            {
                const asset::Float3IR dir{dx / dist, dy / dist, 0.0F};
                if (IsSegmentOccludedByNonDoorWall(origin, dir, dist, door))
                    continue;
            }
            const float score = std::fabs(dn) + 0.25F * std::fabs(du);
            if (score < best_score)
            {
                best_score = score;
                best_idx = i;
            }
        }
        if (!best_idx.has_value())
            return;
        DestructibleDoorBarrier& door = doors_[*best_idx];
        door.padlock_hp = 0.0F;
        door.unlocked = true;
        door.opened = true;
        RefreshDoorExemptions();
        result.door_opened = true;
        result.opened_door_id = door.id;
    }

    std::vector<DestructibleDoorBarrier> doors_{};
    std::vector<std::uint8_t> exempt_triangle_flags_{};
    gameplay::SpatialBvh active_bvh_{};
    bool any_door_opened_ = false;
    std::vector<gameplay::CollisionTriangle> nearby_triangles_;
};
} // namespace omega::app
