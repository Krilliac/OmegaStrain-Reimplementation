#include "sandbox_checkpoint.h"

#include <bit>
#include <cmath>
#include <limits>
#include <new>
#include <numbers>
#include <type_traits>
#include <utility>

namespace omega::app
{
namespace
{
static_assert(sizeof(float) == 4U && std::numeric_limits<float>::is_iec559);
static_assert(sizeof(double) == 8U && std::numeric_limits<double>::is_iec559);
constexpr std::uint32_t kPayloadVersion = 1U;
constexpr std::uint32_t kNoCover = std::numeric_limits<std::uint32_t>::max();

// Game-thread operation-local archives. Writer owns its byte vector (moved to
// the caller); Reader borrows immutable bytes only for the synchronous decode.
// Neither retains game state. All integers are explicit little endian, floats
// are IEEE bits, and booleans are canonical bytes. No struct layout is persisted.
struct Writer
{
    std::vector<std::byte> bytes;

    template <typename T> void Integer(T& value)
    {
        static_assert(std::is_unsigned_v<T>);
        for (std::size_t i = 0U; i < sizeof(T); ++i)
            bytes.push_back(static_cast<std::byte>((value >> (i * 8U)) & T{255U}));
    }
    void Value(std::uint8_t& value) { Integer(value); }
    void Value(std::uint16_t& value) { Integer(value); }
    void Value(std::uint32_t& value) { Integer(value); }
    void Value(std::uint64_t& value) { Integer(value); }
    void Value(float& value)
    {
        auto bits = std::bit_cast<std::uint32_t>(value);
        Integer(bits);
    }
    void Value(double& value)
    {
        auto bits = std::bit_cast<std::uint64_t>(value);
        Integer(bits);
    }
    void Value(bool& value)
    {
        auto byte = static_cast<std::uint8_t>(value ? 1U : 0U);
        Integer(byte);
    }
};

struct Reader
{
    std::span<const std::byte> bytes;
    std::size_t cursor = 0U;
    bool valid = true;

    template <typename T> void Integer(T& value) noexcept
    {
        static_assert(std::is_unsigned_v<T>);
        if (!valid || sizeof(T) > bytes.size() - cursor)
        {
            valid = false;
            return;
        }
        std::uint64_t bits = 0U;
        for (std::size_t i = 0U; i < sizeof(T); ++i)
            bits |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(bytes[cursor++]))
                    << (i * 8U);
        value = static_cast<T>(bits);
    }
    void Value(std::uint8_t& value) noexcept { Integer(value); }
    void Value(std::uint16_t& value) noexcept { Integer(value); }
    void Value(std::uint32_t& value) noexcept { Integer(value); }
    void Value(std::uint64_t& value) noexcept { Integer(value); }
    void Value(float& value) noexcept
    {
        std::uint32_t bits = 0U;
        Integer(bits);
        value = std::bit_cast<float>(bits);
    }
    void Value(double& value) noexcept
    {
        std::uint64_t bits = 0U;
        Integer(bits);
        value = std::bit_cast<double>(bits);
    }
    void Value(bool& value) noexcept
    {
        std::uint8_t byte = 0U;
        Integer(byte);
        valid = valid && byte <= 1U;
        value = byte == 1U;
    }
};

// Helpers mutate only the caller-owned candidate or archive, never the borrowed
// context. They allocate only through Writer's vector, have no shared state,
// and run on the game thread. Counts are checked before every indexed loop.
template <typename Archive, typename Enum>
void EnumValue(Archive& archive, Enum& value)
{
    auto byte = static_cast<std::uint8_t>(value);
    archive.Value(byte);
    value = static_cast<Enum>(byte);
}

template <typename Archive>
void Point(Archive& archive, asset::Float3IR& point)
{
    archive.Value(point.x);
    archive.Value(point.y);
    archive.Value(point.z);
}

template <typename Archive>
void Character(Archive& archive, gameplay::CharacterState& state)
{
    Point(archive, state.position);
    Point(archive, state.velocity);
    archive.Value(state.grounded);
}

template <typename Archive>
void Health(Archive& archive, gameplay::HealthState& health)
{
    archive.Value(health.hitpoints);
    archive.Value(health.alive);
}

template <typename Archive>
void Weapon(Archive& archive, gameplay::WeaponState& weapon)
{
    archive.Value(weapon.aim_seconds);
    archive.Value(weapon.cooldown_seconds);
}

// Version 1 field order is deliberately identical for both archive directions:
// mission metadata/masks/outcome/timers (all fixed timer slots), camera/player,
// inventory count/(id,quantities)/equipped/active, cover, triggers (id,fired),
// NPC count/(character,facing,awareness,weapon,health,waypoint,sees,animation).
// Static item specs, trigger geometry, NPC tuning/routes are kept from live.
template <typename Archive>
bool Transfer(Archive& archive, SandboxCheckpoint& state, bool& incompatible)
{
    auto& mission = state.mission_checkpoint;
    archive.Value(mission.schema_version);
    archive.Value(mission.node_count);
    archive.Value(mission.topology_fingerprint);
    archive.Value(mission.active_mask);
    archive.Value(mission.completed_mask);
    archive.Value(mission.failed_mask);
    archive.Value(mission.checkpoint_mask);
    archive.Value(mission.active_phase);
    EnumValue(archive, mission.outcome);
    EnumValue(archive, mission.failure_reason);
    archive.Value(mission.mission_elapsed_seconds);
    for (auto& elapsed : mission.node_elapsed_seconds)
        archive.Value(elapsed);

    EnumValue(archive, state.camera_mode);
    Point(archive, state.free_fly_pose.position);
    archive.Value(state.free_fly_pose.yaw);
    archive.Value(state.free_fly_pose.pitch);
    archive.Value(state.player_yaw);
    archive.Value(state.follow_pitch_offset);
    archive.Value(state.player_crouching);
    archive.Value(state.player_sprinting);
    archive.Value(state.player_aiming);
    archive.Value(state.camera_stance_height_offset);
    archive.Value(state.camera_sprint_distance_offset);
    archive.Value(state.camera_air_height_offset);
    archive.Value(state.camera_aim_blend);
    archive.Value(state.player_anim_time);
    archive.Value(state.player_walk_blend);
    archive.Value(state.player_crouch_blend);
    archive.Value(state.player_aim_blend);
    Character(archive, state.player_state);
    Health(archive, state.player_health);
    Weapon(archive, state.player_weapon);

    const auto live_item_count = state.loadout.count;
    archive.Value(state.loadout.count);
    if (state.loadout.count > state.loadout.items.size())
        return false;
    incompatible = incompatible || state.loadout.count != live_item_count;
    for (std::size_t i = 0U; i < state.loadout.count; ++i)
    {
        auto& item = state.loadout.items[i];
        auto id = item.spec.item_id;
        archive.Value(id);
        incompatible = incompatible || id != item.spec.item_id;
        archive.Value(item.magazine_ammo);
        archive.Value(item.reserve_ammo);
        archive.Value(item.uses_remaining);
    }
    for (auto& equipped : state.loadout.equipped_by_slot)
    {
        auto id = equipped.value_or(std::uint16_t{0U});
        archive.Value(id);
        equipped = id == 0U ? std::nullopt : std::optional<std::uint16_t>{id};
    }
    EnumValue(archive, state.loadout.active_slot);
    archive.Value(state.player_in_cover);
    auto cover_index = state.active_cover_segment_index.value_or(kNoCover);
    archive.Value(cover_index);
    state.active_cover_segment_index = cover_index == kNoCover
        ? std::nullopt : std::optional<std::uint32_t>{cover_index};
    EnumValue(archive, state.active_cover_height);

    const auto live_trigger_count = state.trigger_count;
    archive.Value(state.trigger_count);
    if (state.trigger_count > state.triggers.size())
        return false;
    incompatible = incompatible || state.trigger_count != live_trigger_count;
    for (std::size_t i = 0U; i < state.trigger_count; ++i)
    {
        auto id = state.triggers[i].zone_id;
        archive.Value(id);
        incompatible = incompatible || id != state.triggers[i].zone_id;
        archive.Value(state.triggers[i].fired);
    }
    const auto live_npc_count = state.npc_count;
    archive.Value(state.npc_count);
    if (state.npc_count > state.npcs.size())
        return false;
    incompatible = incompatible || state.npc_count != live_npc_count;
    for (std::size_t i = 0U; i < state.npc_count; ++i)
    {
        auto& npc = state.npcs[i];
        Character(archive, npc.character);
        Point(archive, npc.facing);
        EnumValue(archive, npc.awareness.state);
        Point(archive, npc.awareness.last_seen_player_pos);
        archive.Value(npc.awareness.has_last_seen);
        archive.Value(npc.awareness.timer);
        Weapon(archive, npc.weapon);
        Health(archive, npc.health);
        archive.Value(npc.current_waypoint);
        archive.Value(npc.sees_player);
        archive.Value(npc.anim_time);
        archive.Value(npc.walk_blend);
    }
    return true;
}

// Read-only, zero-allocation validation. Broad world/time ceilings reject
// arithmetic-hostile values while allowing long sessions and authored maps;
// camera offsets/blends use the bounds already used by the app's restore.
bool Between(const double value, const double low, const double high) noexcept
{
    return std::isfinite(value) && value >= low && value <= high;
}

bool ValidPoint(const asset::Float3IR& point, const double bound = 1.0e9) noexcept
{
    return Between(point.x, -bound, bound) && Between(point.y, -bound, bound) &&
           Between(point.z, -bound, bound);
}

bool ValidCharacter(const gameplay::CharacterState& state) noexcept
{
    return ValidPoint(state.position) && ValidPoint(state.velocity, 1.0e6);
}

bool ValidHealth(const gameplay::HealthState& health) noexcept
{
    return Between(health.hitpoints, 0.0, 1.0e6) &&
           health.alive == (health.hitpoints > 0.0F);
}

bool ValidWeapon(const gameplay::WeaponState& weapon) noexcept
{
    return Between(weapon.aim_seconds, 0.0, 1.0e9) &&
           Between(weapon.cooldown_seconds, 0.0, 1.0e9);
}

bool ValidDynamicState(const SandboxCheckpoint& state) noexcept
{
    if (state.npc_count > state.npcs.size() || state.trigger_count > state.triggers.size() ||
        state.mission_checkpoint.node_count > gameplay::kMaxMissionObjectives ||
        !gameplay::IsValidMissionOutcome(state.mission_checkpoint.outcome) ||
        !gameplay::IsValidMissionFailureReason(state.mission_checkpoint.failure_reason) ||
        !Between(state.mission_checkpoint.mission_elapsed_seconds, 0.0, 1.0e12) ||
        (state.camera_mode != Sandbox3DCameraMode::ThirdPersonFollow &&
         state.camera_mode != Sandbox3DCameraMode::FreeFly) ||
        !ValidPoint(state.free_fly_pose.position) ||
        !Between(state.free_fly_pose.yaw, -std::numbers::pi_v<float>, std::numbers::pi_v<float>) ||
        !Between(state.free_fly_pose.pitch, -1.55F, 1.55F) ||
        !Between(state.player_yaw, -2.0F * std::numbers::pi_v<float>, 2.0F * std::numbers::pi_v<float>) ||
        !Between(state.follow_pitch_offset, -std::numbers::pi_v<float>, std::numbers::pi_v<float>) ||
        !Between(state.camera_stance_height_offset, -1.0, 0.5) ||
        !Between(state.camera_sprint_distance_offset, 0.0, 3.0) ||
        !Between(state.camera_air_height_offset, -1.0, 1.0) ||
        !Between(state.camera_aim_blend, 0.0, 1.0) ||
        !Between(state.player_anim_time, 0.0, 1000.0) ||
        !Between(state.player_walk_blend, 0.0, 1.0) ||
        !Between(state.player_crouch_blend, 0.0, 1.0) ||
        !Between(state.player_aim_blend, 0.0, 1.0) ||
        !ValidCharacter(state.player_state) || !ValidHealth(state.player_health) ||
        !ValidWeapon(state.player_weapon) || !gameplay::IsLoadoutValid(state.loadout) ||
        !gameplay::IsValidCoverHeight(state.active_cover_height) ||
        state.player_in_cover != state.active_cover_segment_index.has_value())
        return false;
    for (const auto elapsed : state.mission_checkpoint.node_elapsed_seconds)
        if (!Between(elapsed, 0.0, 1.0e12))
            return false;
    for (std::size_t i = 0U; i < state.trigger_count; ++i)
    {
        if (state.triggers[i].zone_id == 0U)
            return false;
        for (std::size_t j = 0U; j < i; ++j)
            if (state.triggers[i].zone_id == state.triggers[j].zone_id)
                return false;
    }
    for (std::size_t i = 0U; i < state.npc_count; ++i)
    {
        const auto& npc = state.npcs[i];
        if (!ValidCharacter(npc.character) || !ValidPoint(npc.facing, 1.001) ||
            (npc.facing.x == 0.0F && npc.facing.y == 0.0F && npc.facing.z == 0.0F) ||
            static_cast<std::uint8_t>(npc.awareness.state) >
                static_cast<std::uint8_t>(gameplay::NpcState::Searching) ||
            !ValidPoint(npc.awareness.last_seen_player_pos) ||
            !Between(npc.awareness.timer, 0.0, 1.0e9) ||
            !ValidWeapon(npc.weapon) || !ValidHealth(npc.health) ||
            !Between(npc.anim_time, 0.0, 1000.0) || !Between(npc.walk_blend, 0.0, 1.0))
            return false;
    }
    return true;
}

bool ValidReferences(const SandboxCheckpointContext& context,
                     const SandboxCheckpoint& state) noexcept
{
    if (state.active_cover_segment_index.has_value())
    {
        const auto index = *state.active_cover_segment_index;
        if (index >= context.cover.size() ||
            state.active_cover_height != context.cover[index].height)
            return false;
    }
    for (std::size_t i = 0U; i < state.npc_count; ++i)
    {
        const auto& npc = state.npcs[i];
        if (npc.patrol_waypoint_count > npc.patrol_waypoints.size() ||
            (npc.patrol_waypoint_count == 0U ? npc.current_waypoint != 0U
                                           : npc.current_waypoint >= npc.patrol_waypoint_count))
            return false;
    }
    return true;
}
} // namespace

// Synchronous game-thread operation; context is borrowed and const. The only
// heap work is the owned output vector (reserved once, moved on return). The
// candidate/graph are bounded value copies; no SIMD or gameplay hot-path work.
std::expected<std::vector<std::byte>, SandboxCheckpointError>
EncodeSandboxCheckpoint(const SandboxCheckpointContext& context) noexcept
{
    try
    {
        if (!ValidDynamicState(context.live) || !ValidReferences(context, context.live))
            return std::unexpected(SandboxCheckpointError::InvalidState);
        auto graph = context.graph;
        if (!graph.RestoreCheckpoint(context.live.mission_checkpoint))
            return std::unexpected(SandboxCheckpointError::InvalidState);
        auto candidate = context.live;
        Writer writer;
        writer.bytes.reserve(4096U);
        auto version = kPayloadVersion;
        writer.Value(version);
        bool incompatible = false;
        if (!Transfer(writer, candidate, incompatible) || incompatible ||
            writer.bytes.size() > kMaxCheckpointPayloadBytes)
            return std::unexpected(SandboxCheckpointError::InvalidState);
        return std::move(writer.bytes);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(SandboxCheckpointError::Storage);
    }
    catch (...)
    {
        return std::unexpected(SandboxCheckpointError::InvalidState);
    }
}

// Synchronous game-thread operation; payload/context are immutable borrows.
// Returns an owning fixed-capacity value; no allocations or retained pointers.
// Every byte read is bounded, bit_cast avoids aliasing/alignment UB, unsigned
// shifts are within width, and all externally supplied counts precede loops.
std::expected<SandboxCheckpoint, SandboxCheckpointError>
DecodeSandboxCheckpoint(const SandboxCheckpointContext& context,
                        const std::span<const std::byte> payload) noexcept
{
    try
    {
        if (payload.size() > kMaxCheckpointPayloadBytes || payload.size() < sizeof(std::uint32_t))
            return std::unexpected(SandboxCheckpointError::InvalidRecord);
        Reader reader{payload};
        std::uint32_t version = 0U;
        reader.Value(version);
        if (version != kPayloadVersion)
            return std::unexpected(SandboxCheckpointError::Incompatible);
        auto candidate = context.live;
        // Scene identity belongs to the verified envelope, never to the
        // dynamic payload or the template used to decode it.
        candidate.restored_scene.reset();
        bool incompatible = false;
        if (!Transfer(reader, candidate, incompatible) || !reader.valid || reader.cursor != payload.size())
            return std::unexpected(SandboxCheckpointError::InvalidRecord);
        // Inventory validity needs matching specs: reject changed scene IDs/counts
        // before validating the decoded quantities against the live templates.
        if (incompatible)
            return std::unexpected(SandboxCheckpointError::Incompatible);
        if (!ValidDynamicState(candidate))
            return std::unexpected(SandboxCheckpointError::InvalidRecord);
        const auto expected = context.graph.CaptureCheckpoint();
        if (candidate.mission_checkpoint.schema_version != expected.schema_version ||
            candidate.mission_checkpoint.node_count != expected.node_count ||
            candidate.mission_checkpoint.topology_fingerprint != expected.topology_fingerprint ||
            !ValidReferences(context, candidate))
            return std::unexpected(SandboxCheckpointError::Incompatible);
        auto graph = context.graph;
        if (!graph.RestoreCheckpoint(candidate.mission_checkpoint))
            return std::unexpected(SandboxCheckpointError::InvalidRecord);
        return candidate;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(SandboxCheckpointError::Storage);
    }
    catch (...)
    {
        return std::unexpected(SandboxCheckpointError::InvalidRecord);
    }
}
} // namespace omega::app
