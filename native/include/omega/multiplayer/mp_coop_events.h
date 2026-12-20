#pragma once

// Project-owned clean-room co-op gameplay event replication codec and bounded
// deduplication journal (M7).
//
// PROVENANCE: Authored wholly within OpenOmega as a platform-neutral binary
// codec (magic `OOCOOP01`, v1) for co-op weapon shots, throwable tosses, NPC
// damage/neutralization, shared objective completions, and checkpoint sync.
// Contains zero OS/SDL headers, zero retail DNAS / PS Rewired logic, and claims
// no compatibility with any retail online service.
//
// Ownership & thread affinity:
// - All codec functions (`ValidateCoopGameplayEvent`,
//   `EncodeCoopEventBatchPacket`, `DecodeCoopEventBatchPacket`) are pure,
//   stateless, and reentrant from any thread.
// - `CoopGameplayEvent` and `DecodedCoopEventBatch` are fixed-size owned value
//   types with no borrowed spans or pointers.
// - `CoopEventJournal` is a zero-heap fixed-capacity value type intended for
//   single-owner / externally synchronized use on the session runner thread.

#include "omega/multiplayer/mp_protocol.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vector>

namespace omega::multiplayer
{
inline constexpr std::array<std::byte, 8U> kMpCoopProtocolMagic{{
    std::byte{'O'},
    std::byte{'O'},
    std::byte{'C'},
    std::byte{'O'},
    std::byte{'O'},
    std::byte{'P'},
    std::byte{'0'},
    std::byte{'1'},
}};

inline constexpr std::uint16_t kMpCoopProtocolVersion = 1U;
inline constexpr std::size_t kMpCoopHeaderBytes = 20U;
inline constexpr std::size_t kMpCoopRecordBytes = 56U;
inline constexpr std::size_t kMpCoopMaxEventsPerPacket = 16U;
inline constexpr std::size_t kMpCoopMaxEncodedPacketBytes =
    kMpCoopHeaderBytes + kMpCoopMaxEventsPerPacket * kMpCoopRecordBytes;
inline constexpr std::size_t kMpCoopMaxPacketBytes = kMpMaxPacketBytes;
inline constexpr std::size_t kMpCoopJournalCapacity = 64U;

static_assert(kMpCoopHeaderBytes == 20U);
static_assert(kMpCoopRecordBytes == 56U);
static_assert(kMpCoopMaxEncodedPacketBytes == 916U);
static_assert(kMpCoopMaxEncodedPacketBytes <= kMpCoopMaxPacketBytes);
static_assert(kMpCoopMaxEventsPerPacket >= 1U && kMpCoopMaxEventsPerPacket <= 255U);

inline constexpr float kMpCoopMaxCoordinateAbs = 1.0e6F;
inline constexpr float kMpCoopMaxDamageOrHp = 10'000.0F;
inline constexpr float kMpCoopMaxFuseSeconds = 60.0F;

inline constexpr std::uint8_t kCoopEventFlagNeutralized = 0x01U;

enum class CoopEventKind : std::uint8_t
{
    WeaponShot = 1U,
    ThrowableToss = 2U,
    NpcDamaged = 3U,
    ObjectiveCompleted = 4U,
    CheckpointSynced = 5U,
};

[[nodiscard]] constexpr std::string_view CoopEventKindName(
    const CoopEventKind kind) noexcept
{
    switch (kind)
    {
    case CoopEventKind::WeaponShot:
        return "WeaponShot";
    case CoopEventKind::ThrowableToss:
        return "ThrowableToss";
    case CoopEventKind::NpcDamaged:
        return "NpcDamaged";
    case CoopEventKind::ObjectiveCompleted:
        return "ObjectiveCompleted";
    case CoopEventKind::CheckpointSynced:
        return "CheckpointSynced";
    }
    return "Unknown";
}

[[nodiscard]] constexpr std::uint8_t CoopEventValidFlagsMask(
    const CoopEventKind kind) noexcept
{
    switch (kind)
    {
    case CoopEventKind::NpcDamaged:
        return kCoopEventFlagNeutralized;
    case CoopEventKind::WeaponShot:
    case CoopEventKind::ThrowableToss:
    case CoopEventKind::ObjectiveCompleted:
    case CoopEventKind::CheckpointSynced:
        return 0U;
    }
    return 0U;
}

enum class MpCoopEventError : std::uint8_t
{
    PacketTooSmall = 1U,
    PacketTooLarge,
    BadMagic,
    UnsupportedVersion,
    InvalidEventCount,
    InvalidSessionId,
    NonZeroReserved,
    LengthMismatch,
    ChecksumMismatch,
    InvalidSlotIndex,
    InvalidSequence,
    InvalidEventKind,
    InvalidFlags,
    NonFiniteValue,
    OutOfRangeValue,
    AllocationFailed,
};

[[nodiscard]] constexpr std::string_view MpCoopEventErrorName(
    const MpCoopEventError error) noexcept
{
    switch (error)
    {
    case MpCoopEventError::PacketTooSmall:
        return "PacketTooSmall";
    case MpCoopEventError::PacketTooLarge:
        return "PacketTooLarge";
    case MpCoopEventError::BadMagic:
        return "BadMagic";
    case MpCoopEventError::UnsupportedVersion:
        return "UnsupportedVersion";
    case MpCoopEventError::InvalidEventCount:
        return "InvalidEventCount";
    case MpCoopEventError::InvalidSessionId:
        return "InvalidSessionId";
    case MpCoopEventError::NonZeroReserved:
        return "NonZeroReserved";
    case MpCoopEventError::LengthMismatch:
        return "LengthMismatch";
    case MpCoopEventError::ChecksumMismatch:
        return "ChecksumMismatch";
    case MpCoopEventError::InvalidSlotIndex:
        return "InvalidSlotIndex";
    case MpCoopEventError::InvalidSequence:
        return "InvalidSequence";
    case MpCoopEventError::InvalidEventKind:
        return "InvalidEventKind";
    case MpCoopEventError::InvalidFlags:
        return "InvalidFlags";
    case MpCoopEventError::NonFiniteValue:
        return "NonFiniteValue";
    case MpCoopEventError::OutOfRangeValue:
        return "OutOfRangeValue";
    case MpCoopEventError::AllocationFailed:
        return "AllocationFailed";
    }
    return "Unknown";
}

// Fixed-size owned co-op gameplay event payload replicated in `OOCOOP01` v1
// batches. Field semantics by `kind`:
// - WeaponShot: vec_a = origin, vec_b = direction, weapon_item_id
// - ThrowableToss: vec_a = origin, vec_b = velocity, scalar_a = fuse_seconds
// - NpcDamaged: target_index, scalar_a = damage_amount, scalar_b = remaining_hp,
//               flags bit0 = kCoopEventFlagNeutralized
// - ObjectiveCompleted: target_index = objective_node_id, mask = shared_objective_mask
// - CheckpointSynced: mask = checkpoint_mask
struct CoopGameplayEvent final
{
    std::uint8_t peer_slot = 0U;
    std::uint32_t event_seq = 0U;
    std::uint32_t tick = 0U;
    CoopEventKind kind = CoopEventKind::WeaponShot;
    std::uint8_t flags = 0U;
    std::uint16_t weapon_item_id = 0U;
    std::uint32_t target_index = 0U;
    std::uint32_t mask = 0U;
    std::array<float, 3U> vec_a{0.0F, 0.0F, 0.0F};
    std::array<float, 3U> vec_b{0.0F, 0.0F, 0.0F};
    float scalar_a = 0.0F;
    float scalar_b = 0.0F;

    bool operator==(const CoopGameplayEvent&) const noexcept = default;
};

struct DecodedCoopEventBatch final
{
    std::uint32_t session_id = 0U;
    std::uint8_t count = 0U;
    std::array<CoopGameplayEvent, kMpCoopMaxEventsPerPacket> events{};

    [[nodiscard]] constexpr std::span<const CoopGameplayEvent> EventsSpan() const noexcept
    {
        const std::size_t clamped =
            count <= kMpCoopMaxEventsPerPacket ? count : kMpCoopMaxEventsPerPacket;
        return std::span<const CoopGameplayEvent>(events.data(), clamped);
    }

    bool operator==(const DecodedCoopEventBatch&) const noexcept = default;
};

// [any thread; reentrant] Strict fail-closed validation of slot, non-zero
// sequence, enum kind, per-kind flag mask, finiteness, and numeric bounds.
[[nodiscard]] std::expected<void, MpCoopEventError> ValidateCoopGameplayEvent(
    const CoopGameplayEvent& event) noexcept;

// [any thread; reentrant] Encodes 1..kMpCoopMaxEventsPerPacket validated events
// into a deterministic little-endian `OOCOOP01` v1 batch packet (<= 916 bytes)
// framed with IEEE 802.3 CRC-32 checksum.
[[nodiscard]] std::expected<std::vector<std::byte>, MpCoopEventError>
EncodeCoopEventBatchPacket(
    std::uint32_t session_id,
    std::span<const CoopGameplayEvent> events) noexcept;

// [any thread; reentrant] Verifies framing, exact length, reserved bytes,
// session_id, IEEE 802.3 CRC-32, and all record invariants before returning a
// decoded `OOCOOP01` v1 event batch.
[[nodiscard]] std::expected<DecodedCoopEventBatch, MpCoopEventError>
DecodeCoopEventBatchPacket(std::span<const std::byte> wire_bytes) noexcept;

// Fixed-capacity, zero-heap deduplication journal tracking per-slot high-water
// sequence numbers, eviction floors, and a 64-entry ring of recently accepted
// `(peer_slot, event_seq)` pairs so out-of-order or replayed packets cannot
// execute twice.
class CoopEventJournal final
{
public:
    CoopEventJournal() noexcept = default;

    // Validates `event` and returns true at most once per unique
    // `(peer_slot, event_seq)`. Rejects invalid events, duplicates, and
    // sequences below the tracked ring window without mutating state.
    [[nodiscard]] bool TryAccept(const CoopGameplayEvent& event) noexcept;

    void ClearSlot(std::uint8_t slot) noexcept;
    void Clear() noexcept;

    [[nodiscard]] std::uint32_t HighWaterSeq(std::uint8_t slot) const noexcept;
    [[nodiscard]] std::uint64_t TotalAccepted() const noexcept { return total_accepted_; }
    [[nodiscard]] std::uint64_t TotalRejected() const noexcept { return total_rejected_; }

private:
    struct RingEntry final
    {
        bool occupied = false;
        std::uint8_t peer_slot = 0U;
        std::uint32_t event_seq = 0U;
    };

    std::array<std::uint32_t, kMpMaxSquadSlots> high_water_seq_{};
    std::array<std::uint32_t, kMpMaxSquadSlots> stale_floor_seq_{};
    std::array<RingEntry, kMpCoopJournalCapacity> recent_ring_{};
    std::size_t ring_head_ = 0U;
    std::uint64_t total_accepted_ = 0U;
    std::uint64_t total_rejected_ = 0U;
};
} // namespace omega::multiplayer
