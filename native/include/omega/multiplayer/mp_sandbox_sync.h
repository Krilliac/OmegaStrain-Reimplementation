#pragma once

// Project-owned clean-room sandbox actor pose replication codec and bounded
// interpolation history (M7).
//
// PROVENANCE: Authored wholly within OpenOmega as a platform-neutral binary
// codec (magic `OOPOSE01`, v1) and dead-reckoning interpolation helper for
// local/LAN co-op sandbox play. Contains zero OS headers, zero retail DNAS /
// PS Rewired data, and claims no compatibility with any retail online service.

#include "omega/multiplayer/mp_protocol.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace omega::multiplayer
{
inline constexpr std::array<std::byte, 8U> kMpPoseProtocolMagic{{
    std::byte{'O'},
    std::byte{'O'},
    std::byte{'P'},
    std::byte{'O'},
    std::byte{'S'},
    std::byte{'E'},
    std::byte{'0'},
    std::byte{'1'},
}};

inline constexpr std::uint16_t kMpPoseProtocolVersion = 1U;
inline constexpr std::size_t kMpPoseHeaderBytes = 20U;
inline constexpr std::size_t kMpPoseRecordBytes = 40U;
inline constexpr std::size_t kMpPoseMaxPacketBytes = kMpMaxPacketBytes;
inline constexpr std::size_t kMpPoseHistoryCapacity = 8U;

inline constexpr float kMpPoseMaxCoordinateAbs = 1.0e6F;
inline constexpr float kMpPoseMaxYawAbs = 6.283186F;
inline constexpr float kMpPoseMaxAnimPhase = 1.0e6F;
inline constexpr float kMpPoseMaxHp = 10'000.0F;

inline constexpr std::uint8_t kSandboxPoseFlagMoving = 0x01U;
inline constexpr std::uint8_t kSandboxPoseFlagCrouching = 0x02U;
inline constexpr std::uint8_t kSandboxPoseFlagFiring = 0x04U;
inline constexpr std::uint8_t kSandboxPoseFlagNeutralized = 0x08U;
inline constexpr std::uint8_t kSandboxPoseFlagWeaponSlotMask = 0x30U;
inline constexpr std::uint8_t kSandboxPoseWeaponSlotShift = 4U;
inline constexpr std::uint8_t kSandboxPoseWeaponSlotPrimary = 0U;
inline constexpr std::uint8_t kSandboxPoseWeaponSlotSidearm = 1U;
inline constexpr std::uint8_t kSandboxPoseWeaponSlotGadget = 2U;
inline constexpr std::uint8_t kSandboxPoseFlagAiming = 0x40U;
inline constexpr std::uint8_t kSandboxPoseFlagReloading = 0x80U;
inline constexpr std::uint8_t kSandboxPoseFlagValidMask = 0xFFU;

[[nodiscard]] constexpr std::uint8_t PackSandboxPoseWeaponSlotFlag(
    const std::uint8_t weapon_slot) noexcept
{
    switch (weapon_slot)
    {
    case kSandboxPoseWeaponSlotSidearm:
        return static_cast<std::uint8_t>(
            kSandboxPoseWeaponSlotSidearm << kSandboxPoseWeaponSlotShift);
    case kSandboxPoseWeaponSlotGadget:
        return static_cast<std::uint8_t>(
            kSandboxPoseWeaponSlotGadget << kSandboxPoseWeaponSlotShift);
    default:
        return 0U;
    }
}

[[nodiscard]] constexpr std::uint8_t UnpackSandboxPoseWeaponSlot(
    const std::uint8_t flags) noexcept
{
    const std::uint8_t slot = static_cast<std::uint8_t>(
        (flags & kSandboxPoseFlagWeaponSlotMask) >> kSandboxPoseWeaponSlotShift);
    return (slot < 3U) ? slot : kSandboxPoseWeaponSlotPrimary;
}

enum class MpPosePacketKind : std::uint8_t
{
    SinglePose = 1U,
    PoseBatch = 2U,
};

enum class MpSandboxSyncError : std::uint8_t
{
    PacketTooSmall = 1U,
    PacketTooLarge,
    BadMagic,
    UnsupportedVersion,
    InvalidPacketKind,
    InvalidEntryCount,
    InvalidSessionId,
    LengthMismatch,
    ChecksumMismatch,
    InvalidSlotIndex,
    InvalidFlags,
    NonZeroReserved,
    NonFiniteValue,
    OutOfRangeValue,
    DuplicateSlot,
    InvalidAlpha,
    AllocationFailed,
};

[[nodiscard]] constexpr std::string_view MpSandboxSyncErrorName(
    const MpSandboxSyncError error) noexcept
{
    switch (error)
    {
    case MpSandboxSyncError::PacketTooSmall:
        return "PacketTooSmall";
    case MpSandboxSyncError::PacketTooLarge:
        return "PacketTooLarge";
    case MpSandboxSyncError::BadMagic:
        return "BadMagic";
    case MpSandboxSyncError::UnsupportedVersion:
        return "UnsupportedVersion";
    case MpSandboxSyncError::InvalidPacketKind:
        return "InvalidPacketKind";
    case MpSandboxSyncError::InvalidEntryCount:
        return "InvalidEntryCount";
    case MpSandboxSyncError::InvalidSessionId:
        return "InvalidSessionId";
    case MpSandboxSyncError::LengthMismatch:
        return "LengthMismatch";
    case MpSandboxSyncError::ChecksumMismatch:
        return "ChecksumMismatch";
    case MpSandboxSyncError::InvalidSlotIndex:
        return "InvalidSlotIndex";
    case MpSandboxSyncError::InvalidFlags:
        return "InvalidFlags";
    case MpSandboxSyncError::NonZeroReserved:
        return "NonZeroReserved";
    case MpSandboxSyncError::NonFiniteValue:
        return "NonFiniteValue";
    case MpSandboxSyncError::OutOfRangeValue:
        return "OutOfRangeValue";
    case MpSandboxSyncError::DuplicateSlot:
        return "DuplicateSlot";
    case MpSandboxSyncError::InvalidAlpha:
        return "InvalidAlpha";
    case MpSandboxSyncError::AllocationFailed:
        return "AllocationFailed";
    }
    return "Unknown";
}

// Compact owned actor pose state for one squad slot in co-op sandbox play.
struct SandboxActorPoseFrame final
{
    std::uint8_t peer_slot = 0U;
    std::uint32_t tick = 0U;
    std::array<float, 3U> pos{0.0F, 0.0F, 0.0F};
    float yaw_radians = 0.0F;
    float anim_phase = 0.0F;
    float hp = 100.0F;
    std::uint8_t flags = 0U;
    std::uint32_t objective_mask = 0U;

    bool operator==(const SandboxActorPoseFrame&) const noexcept = default;
};

struct DecodedSandboxPosePacket final
{
    std::uint32_t session_id = 0U;
    SandboxActorPoseFrame frame{};

    bool operator==(const DecodedSandboxPosePacket&) const noexcept = default;
};

struct DecodedSandboxPoseBatch final
{
    std::uint32_t session_id = 0U;
    MpPosePacketKind kind = MpPosePacketKind::SinglePose;
    std::uint8_t count = 0U;
    std::array<SandboxActorPoseFrame, kMpMaxSquadSlots> frames{};

    bool operator==(const DecodedSandboxPoseBatch&) const noexcept = default;
};

// [any thread; reentrant] Validates slot, flags, finiteness, and numeric bounds.
[[nodiscard]] std::expected<void, MpSandboxSyncError> ValidateSandboxActorPoseFrame(
    const SandboxActorPoseFrame& frame) noexcept;

// [any thread; reentrant] Wraps a finite yaw angle into [-pi, pi]. Non-finite
// inputs return 0.0F.
[[nodiscard]] float WrapSandboxYawRadians(float radians) noexcept;

// [any thread; reentrant] Deterministic linear + shortest-arc yaw interpolation
// across +-pi. Rejects non-finite or invalid frames and alpha outside [0, 1].
[[nodiscard]] std::expected<SandboxActorPoseFrame, MpSandboxSyncError>
InterpolateSandboxActorPose(
    const SandboxActorPoseFrame& a,
    const SandboxActorPoseFrame& b,
    float alpha) noexcept;

// [any thread; reentrant] Encodes one validated SandboxActorPoseFrame into a
// 60-byte little-endian `OOPOSE01` v1 packet with IEEE 802.3 CRC-32 checksum.
[[nodiscard]] std::expected<std::vector<std::byte>, MpSandboxSyncError>
EncodeSandboxActorPosePacket(
    std::uint32_t session_id,
    const SandboxActorPoseFrame& frame) noexcept;

// [any thread; reentrant] Encodes 1..kMpMaxSquadSlots unique-slot frames into a
// deterministic slot-sorted little-endian `OOPOSE01` v1 batch packet (<= 180 B).
[[nodiscard]] std::expected<std::vector<std::byte>, MpSandboxSyncError>
EncodeSandboxActorPoseBatchPacket(
    std::uint32_t session_id,
    std::span<const SandboxActorPoseFrame> frames) noexcept;

// [any thread; reentrant] Verifies framing, bounds, CRC-32, and payload
// invariants for a SinglePose `OOPOSE01` packet.
[[nodiscard]] std::expected<DecodedSandboxPosePacket, MpSandboxSyncError>
DecodeSandboxActorPosePacket(std::span<const std::byte> wire_bytes) noexcept;

// [any thread; reentrant] Verifies framing, bounds, CRC-32, and payload
// invariants for either a SinglePose or PoseBatch `OOPOSE01` packet.
[[nodiscard]] std::expected<DecodedSandboxPoseBatch, MpSandboxSyncError>
DecodeSandboxActorPoseBatchPacket(std::span<const std::byte> wire_bytes) noexcept;

// Fixed-capacity, zero-allocation monotonic pose ring for one remote peer slot.
class SandboxPeerPoseHistory final
{
public:
    SandboxPeerPoseHistory() noexcept = default;

    void Clear() noexcept;

    [[nodiscard]] bool Empty() const noexcept { return count_ == 0U; }
    [[nodiscard]] std::size_t Size() const noexcept { return count_; }
    [[nodiscard]] std::uint64_t TotalAccepted() const noexcept { return total_accepted_; }
    [[nodiscard]] std::uint64_t LastReceivedMs() const noexcept { return last_received_ms_; }

    // Accepts strictly newer ticks (or first pose) after full validation.
    // Returns false for invalid frames or stale/duplicate ticks (tick <= latest).
    [[nodiscard]] bool Push(
        const SandboxActorPoseFrame& frame,
        std::uint64_t received_at_ms) noexcept;

    [[nodiscard]] std::optional<SandboxActorPoseFrame> Latest() const noexcept;

    // Samples a smoothly interpolated pose between the two most recent snapshots
    // (or returns Latest() when only one sample exists).
    [[nodiscard]] std::optional<SandboxActorPoseFrame> SampleInterpolated(
        std::uint64_t render_time_ms,
        std::uint64_t interpolation_delay_ms = 50U) const noexcept;

private:
    struct Entry final
    {
        SandboxActorPoseFrame frame{};
        std::uint64_t received_at_ms = 0U;
    };

    std::array<Entry, kMpPoseHistoryCapacity> ring_{};
    std::size_t head_ = 0U;
    std::size_t count_ = 0U;
    std::uint64_t total_accepted_ = 0U;
    std::uint64_t last_received_ms_ = 0U;
};
} // namespace omega::multiplayer
