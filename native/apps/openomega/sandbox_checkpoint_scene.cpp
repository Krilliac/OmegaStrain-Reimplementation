#include "sandbox_checkpoint.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <vector>

namespace omega::app
{
namespace
{
static_assert(sizeof(float) == sizeof(std::uint32_t));
static_assert(std::numeric_limits<float>::is_iec559);

// Composition ceilings match CanonicalLevelSceneLimits' triangle-index budget
// and four segments per cooked manifest cover. Exceeding them disables checkpoints.
constexpr std::size_t kMaximumTriangles = 2U * 1024U * 1024U;
constexpr std::size_t kBlockBytes = 64U * 1024U;
constexpr std::uint64_t kMaximumCanonicalBytes = 80ULL * 1024ULL * 1024ULL;
constexpr std::size_t kRootHeaderBytes = 32U;
constexpr std::size_t kMaximumBlocks =
    static_cast<std::size_t>(kMaximumCanonicalBytes / kBlockBytes);

// Call-local owned buffers; borrows input only during writes. Game-thread
// construction only, no global state or retained scene pointers. Copy/move are
// disabled because this writer has one stream identity. A 64 KiB sequential
// block keeps geometry reads linear. The block and up to 41 KiB of digests
// live off the startup stack. Typed writes check capacity once per scalar.
// No structure punning, alignment-dependent loads, or unchecked input indexing.
class SceneHashWriter final
{
public:
    SceneHashWriter() : block_(kBlockBytes)
    {
        digests_.reserve(kRootHeaderBytes + kMaximumBlocks * 32U);
        digests_.resize(kRootHeaderBytes);
        constexpr std::array<std::byte, 8U> domain{
            std::byte{'O'}, std::byte{'O'}, std::byte{'P'}, std::byte{'C'},
            std::byte{'S'}, std::byte{'C'}, std::byte{'N'}, std::byte{'1'}};
        std::copy(domain.begin(), domain.end(), digests_.begin());
        Store(8U, 1U, 4U); // Scene compatibility schema, independent of payload.
        Store(12U, kBlockBytes, 4U);
    }
    SceneHashWriter(const SceneHashWriter&) = delete;
    SceneHashWriter& operator=(const SceneHashWriter&) = delete;
    SceneHashWriter(SceneHashWriter&&) = delete;
    SceneHashWriter& operator=(SceneHashWriter&&) = delete;

    void U8(const std::uint8_t value) noexcept
    {
        if (Room(1U)) block_[used_++] = static_cast<std::byte>(value);
    }
    void U16(const std::uint16_t value) noexcept
    {
        if (block_.size() - used_ < 2U)
        {
            U8(static_cast<std::uint8_t>(value & 0xFFU));
            U8(static_cast<std::uint8_t>(value >> 8U));
            return;
        }
        if (!Room(2U)) return;
        block_[used_++] = static_cast<std::byte>(value & 0xFFU);
        block_[used_++] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    }
    void U32(const std::uint32_t value) noexcept
    {
        if (block_.size() - used_ < 4U)
        {
            for (std::size_t index = 0U; index < 4U; ++index)
                U8(static_cast<std::uint8_t>((value >> (index * 8U)) & 0xFFU));
            return;
        }
        if (!Room(4U)) return;
        block_[used_++] = static_cast<std::byte>(value & 0xFFU);
        block_[used_++] = static_cast<std::byte>((value >> 8U) & 0xFFU);
        block_[used_++] = static_cast<std::byte>((value >> 16U) & 0xFFU);
        block_[used_++] = static_cast<std::byte>((value >> 24U) & 0xFFU);
    }
    void U64(const std::uint64_t value) noexcept
    {
        U32(static_cast<std::uint32_t>(value));
        U32(static_cast<std::uint32_t>(value >> 32U));
    }
    void Boolean(const bool value) noexcept { U8(value ? 1U : 0U); }
    void Float(const float value) noexcept
    {
        if (!std::isfinite(value)) { valid_ = false; return; }
        U32(std::bit_cast<std::uint32_t>(value == 0.0F ? 0.0F : value));
    }
    void Position(const asset::Float3IR& value) noexcept
    {
        Float(value.x); Float(value.y); Float(value.z);
    }
    void Weapon(const gameplay::WeaponParams& value) noexcept
    {
        Float(value.damage); Float(value.aim_up_seconds);
        Float(value.cooldown_seconds);
    }
    [[nodiscard]] bool Valid() const noexcept { return valid_; }

    [[nodiscard]] std::optional<SandboxSceneId> Finish() noexcept
    {
        if (!valid_) return std::nullopt;
        Flush();
        if (!valid_) return std::nullopt;
        Store(16U, total_, 8U);
        Store(24U, blocks_, 8U);
        return runtime::checkpoint::Fingerprint(digests_);
    }

private:
    // All calls are local, synchronous and mutating only the owned stream.
    // Reservation in the constructor makes Flush allocation-free/noexcept.
    void Flush() noexcept
    {
        if (used_ == 0U || !valid_) return;
        if (blocks_ >= kMaximumBlocks) { valid_ = false; return; }
        const auto digest = runtime::checkpoint::Fingerprint(
            std::span<const std::byte>{block_.data(), used_});
        digests_.insert(digests_.end(), digest.begin(), digest.end());
        ++blocks_;
        used_ = 0U;
    }
    [[nodiscard]] bool Room(const std::size_t count) noexcept
    {
        if (!valid_) return false;
        if (total_ > kMaximumCanonicalBytes - count)
        {
            valid_ = false;
            return false;
        }
        // U16/U32 split boundary-straddling scalars through U8, so every
        // non-final block has exactly kBlockBytes regardless of field layout.
        if (used_ == block_.size()) Flush();
        if (!valid_) return false;
        total_ += count;
        return true;
    }
    void Store(const std::size_t offset, const std::uint64_t value,
        const std::size_t width) noexcept
    {
        for (std::size_t index = 0U; index < width; ++index)
            digests_[offset + index] = static_cast<std::byte>(
                (value >> (index * 8U)) & 0xFFU);
    }

    std::vector<std::byte> block_;
    std::vector<std::byte> digests_;
    std::size_t used_ = 0U;
    std::uint64_t total_ = 0U;
    std::uint64_t blocks_ = 0U;
    bool valid_ = true;
};

// Read-only borrowed canonical level; bounded ASCII inspection, no allocation.
[[nodiscard]] bool ValidLevel(const std::string_view level) noexcept
{
    return !level.empty() && level.size() <= 8U &&
        std::all_of(level.begin(), level.end(), [](const char value) {
            return (value >= 'A' && value <= 'Z') ||
                   (value >= '0' && value <= '9');
        });
}
} // namespace

// [game thread at scene construction] All inputs are borrowed const values.
// Returns only an owned digest; no mutation, retained pointer, or raw data I/O.
// Allocation failure disables disk checkpoints. O(triangles + cover + actors),
// bounded by the ceilings above; no per-triangle allocation or sorting/SIMD.
std::optional<SandboxSceneId> ComputeSandboxSceneId(
    const SandboxSceneDescription& scene) noexcept
{
    const auto& initial = scene.initial;
    const auto& mission = initial.mission_checkpoint;
    if (!ValidLevel(scene.level) || scene.collision.size() > kMaximumTriangles ||
        scene.cover.size() > runtime::checkpoint::kMaxCoverSegments ||
        initial.trigger_count > initial.triggers.size() ||
        initial.npc_count > initial.npcs.size() ||
        initial.loadout.count > initial.loadout.items.size() ||
        mission.node_count > gameplay::kMaxMissionObjectives)
        return std::nullopt;

    try
    {
        SceneHashWriter writer;
        writer.U32(static_cast<std::uint32_t>(scene.level.size()));
        for (const char value : scene.level)
            writer.U8(static_cast<std::uint8_t>(value));
        writer.U32(mission.schema_version);
        writer.U32(mission.node_count);
        writer.U64(mission.topology_fingerprint);
        writer.Boolean(scene.uses_scene_manifest);
        writer.Boolean(scene.uses_manifest_objectives);
        // visual is presentation only, including visual_floor_z and cameras.

        const auto& params = scene.player_params;
        writer.Float(params.radius); writer.Position(params.up);
        writer.Float(params.gravity); writer.Float(params.move_speed);
        writer.Float(params.walkable_normal_dot);
        writer.U32(params.resolve_iterations); writer.Float(params.jump_speed);
        writer.Weapon(scene.player_weapon_params);
        writer.Position(initial.player_state.position);

        writer.U32(static_cast<std::uint32_t>(scene.collision.size()));
        for (const auto& triangle : scene.collision)
        {
            writer.Position(triangle.a); writer.Position(triangle.b);
            writer.Position(triangle.c);
            if (!writer.Valid()) return std::nullopt;
        }
        writer.U32(static_cast<std::uint32_t>(scene.cover.size()));
        for (const auto& cover : scene.cover)
        {
            if (!gameplay::IsValidCoverHeight(cover.height)) return std::nullopt;
            writer.U32(cover.id); writer.Position(cover.start);
            writer.Position(cover.end); writer.Position(cover.outward_normal);
            writer.U8(static_cast<std::uint8_t>(cover.height));
        }
        writer.U32(initial.trigger_count);
        for (std::size_t index = 0U; index < initial.trigger_count; ++index)
        {
            const auto& trigger = initial.triggers[index];
            writer.U32(trigger.zone_id); writer.Position(trigger.position);
            writer.Float(trigger.radius);
        }
        writer.U32(initial.npc_count);
        for (std::size_t index = 0U; index < initial.npc_count; ++index)
        {
            const auto& npc = initial.npcs[index];
            if (npc.patrol_waypoint_count > npc.patrol_waypoints.size())
                return std::nullopt;
            writer.Position(npc.character.position);
            writer.Float(npc.move_speed);
            writer.Float(npc.vision.range); writer.Float(npc.vision.cos_half_angle);
            writer.Float(npc.vision.eye_height); writer.Position(npc.vision.up);
            writer.Float(npc.awareness_params.alerted_seconds);
            writer.Float(npc.awareness_params.lose_sight_seconds);
            writer.Float(npc.awareness_params.search_seconds);
            writer.Weapon(npc.weapon_params);
            writer.U32(npc.patrol_waypoint_count);
            for (std::size_t point = 0U; point < npc.patrol_waypoint_count; ++point)
                writer.Position(npc.patrol_waypoints[point]);
        }
        // Item templates are immutable. Ammo, equipped/active selections and
        // uses remaining belong to the dynamic payload and never this digest.
        writer.U8(initial.loadout.count);
        for (std::size_t index = 0U; index < initial.loadout.count; ++index)
        {
            const auto& spec = initial.loadout.items[index].spec;
            if (!gameplay::IsItemSpecValid(spec)) return std::nullopt;
            writer.U16(spec.item_id); writer.U8(static_cast<std::uint8_t>(spec.slot));
            writer.U16(spec.magazine_capacity); writer.U16(spec.max_reserve_ammo);
            writer.U16(spec.max_uses); writer.Float(spec.base_damage);
        }
        return writer.Finish();
    }
    catch (...)
    {
        return std::nullopt;
    }
}
} // namespace omega::app
