#pragma once

#include "omega/gameplay/character_controller.h"
#include "omega/gameplay/combat.h"
#include "omega/gameplay/inventory_loadout.h"
#include "omega/gameplay/mission_graph.h"
#include "omega/gameplay/npc_ai.h"
#include "omega/gameplay/stealth_cover.h"
#include "omega/persistence/save_database.h"
#include "omega/profiles/character_catalog.h"
#include "omega/profiles/profile_catalog.h"
#include "omega/runtime/checkpoint_format.h"
#include "omega/runtime/free_fly_camera.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace omega::app
{
// Developer-only project-authored 3D sandbox camera mode. Asserts no retail
// camera behavior or framing.
enum class Sandbox3DCameraMode : std::uint8_t
{
    ThirdPersonFollow = 0U,
    FreeFly = 1U,
};

// Owned simulation values only. No host, GPU or mixer handles may travel
// through the checkpoint. Disk encoding stores the changing fields only.
struct SandboxCheckpointNpc
{
    gameplay::CharacterState character{};
    asset::Float3IR facing{.x = 0.0F, .y = -1.0F, .z = 0.0F};
    gameplay::NpcVisionParams vision{};
    gameplay::NpcAwarenessParams awareness_params{};
    gameplay::NpcAwarenessState awareness{};
    gameplay::WeaponParams weapon_params{};
    gameplay::WeaponState weapon{};
    gameplay::HealthState health{};
    std::array<asset::Float3IR, 8U> patrol_waypoints{};
    std::uint32_t patrol_waypoint_count = 0U;
    std::uint32_t current_waypoint = 0U;
    float move_speed = 10.0F;
    bool sees_player = false;
    float anim_time = 0.0F;
    float walk_blend = 0.0F;
};

struct SandboxCheckpointTrigger
{
    std::uint32_t zone_id = 0U;
    asset::Float3IR position{};
    float radius = 0.0F;
    bool fired = false;
    float visual_floor_z = 0.0F;
};

using SandboxSceneId = runtime::checkpoint::Digest;

struct SandboxCheckpoint
{
    static constexpr std::size_t kMaximumSandboxNpcs = 24U;
    static constexpr std::size_t kMaximumSandboxTriggers = 8U;

    gameplay::MissionCheckpointSnapshot mission_checkpoint{};
    Sandbox3DCameraMode camera_mode = Sandbox3DCameraMode::ThirdPersonFollow;
    runtime::FreeFlyPose free_fly_pose{};
    float player_yaw = 0.0F;
    float follow_pitch_offset = 0.0F;
    bool player_crouching = false;
    bool player_sprinting = false;
    bool player_aiming = false;
    float camera_stance_height_offset = 0.0F;
    float camera_sprint_distance_offset = 0.0F;
    float camera_air_height_offset = 0.0F;
    float camera_aim_blend = 0.0F;
    float player_anim_time = 0.0F;
    float player_walk_blend = 0.0F;
    float player_crouch_blend = 0.0F;
    float player_aim_blend = 0.0F;
    gameplay::CharacterState player_state{};
    gameplay::HealthState player_health{};
    gameplay::WeaponState player_weapon{};
    gameplay::InventoryLoadout loadout{};
    bool player_in_cover = false;
    std::optional<std::uint32_t> active_cover_segment_index{};
    gameplay::CoverHeight active_cover_height = gameplay::CoverHeight::LowCover;
    std::array<SandboxCheckpointTrigger, kMaximumSandboxTriggers> triggers{};
    std::uint32_t trigger_count = 0U;
    std::array<SandboxCheckpointNpc, kMaximumSandboxNpcs> npcs{};
    std::uint32_t npc_count = 0U;
    // Set locally only after validating a disk record. Never serialized.
    std::optional<SandboxSceneId> restored_scene{};
};

// The automatic viewer can have two starts with the same patrols,
// collision and mission graph. Both identities come from local geometry.
struct SandboxStartLayout
{
    SandboxSceneId scene;
    SandboxCheckpointTrigger marker;
};

struct SandboxCheckpointOwner
{
    // An empty pair is the explicit offline guest slot. Partial pairs are invalid.
    std::optional<profiles::ProfileId> profile;
    std::optional<profiles::CharacterId> character;
    bool operator==(const SandboxCheckpointOwner&) const = default;
};

// Borrowed data valid for one synchronous operation on the game thread.
struct SandboxCheckpointContext
{
    std::string_view level;
    SandboxCheckpointOwner owner;
    SandboxSceneId scene;
    const SandboxCheckpoint& live;
    const gameplay::MissionGraphRuntime& graph;
    std::span<const gameplay::CoverSegment> cover;
    std::optional<SandboxStartLayout> alternate_start{};
};

struct SandboxSceneDescription
{
    std::string_view level;
    const SandboxCheckpoint& initial;
    const gameplay::CharacterControllerParams& player_params;
    const gameplay::WeaponParams& player_weapon_params;
    std::span<const gameplay::CollisionTriangle> collision;
    std::span<const gameplay::CoverSegment> cover;
    bool uses_scene_manifest;
    bool uses_manifest_objectives;
    bool visual;
};

enum class SandboxCheckpointError
{
    InvalidState,
    InvalidRecord,
    Incompatible,
    Storage,
};

inline constexpr std::size_t kMaxCheckpointPayloadBytes = runtime::checkpoint::kMaxPayloadBytes;

// [game thread at scene construction] No pointer, path or static scene data
// leaves the operation. An unavailable digest disables disk checkpoints.
[[nodiscard]] std::optional<SandboxSceneId> ComputeSandboxSceneId(
    const SandboxSceneDescription& scene) noexcept;

// [game thread] Version-one dynamic payload. Reader builds a candidate on a
// copy of the live values and verifies the graph on a copy before returning.
[[nodiscard]] std::expected<std::vector<std::byte>, SandboxCheckpointError>
EncodeSandboxCheckpoint(const SandboxCheckpointContext& context) noexcept;
[[nodiscard]] std::expected<SandboxCheckpoint, SandboxCheckpointError>
DecodeSandboxCheckpoint(const SandboxCheckpointContext& context,
    std::span<const std::byte> payload) noexcept;

// [owning persistence thread] The outer record binds the payload to the
// owner, scene and level. An empty read means no checkpoint exists.
[[nodiscard]] std::expected<void, SandboxCheckpointError> WriteSandboxCheckpoint(
    persistence::SaveDatabase& database, const SandboxCheckpointContext& context) noexcept;
[[nodiscard]] std::expected<std::optional<SandboxCheckpoint>, SandboxCheckpointError>
ReadSandboxCheckpoint(persistence::SaveDatabase& database,
    const SandboxCheckpointContext& context) noexcept;
} // namespace omega::app
