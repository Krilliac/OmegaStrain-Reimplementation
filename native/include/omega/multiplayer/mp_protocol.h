#pragma once

// Project-owned local/community replacement multiplayer wire protocol (M7).
//
// PROVENANCE: Designed and authored wholly within OpenOmega as a clean-room,
// transport-agnostic binary framing and message codec. It contains no retail
// DNAS / PS Rewired credentials, captures, or wire formats, and claims no
// compatibility or parity with any retail online service.
//
// Platform-neutral C++23 standard library only: no OS socket headers, no raw
// pointers or borrowed spans in decoded values, explicit little-endian wire
// encoding, bounded packet size (1,200 bytes), and IEEE 802.3 CRC-32 integrity
// verification before payload decode.

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace omega::multiplayer
{
inline constexpr std::array<std::byte, 8U> kMpProtocolMagic{{
    std::byte{'O'},
    std::byte{'O'},
    std::byte{'M'},
    std::byte{'P'},
    std::byte{'0'},
    std::byte{'0'},
    std::byte{'0'},
    std::byte{'1'},
}};

inline constexpr std::uint16_t kMpProtocolVersion = 1U;
inline constexpr std::size_t kMpPacketHeaderBytes = 24U;
inline constexpr std::size_t kMpMaxPacketBytes = 1200U;
inline constexpr std::size_t kMpMaxPayloadBytes =
    kMpMaxPacketBytes - kMpPacketHeaderBytes;
inline constexpr std::size_t kMpMaxNameLength = 24U;
inline constexpr std::uint8_t kMpMaxSquadSlots = 4U;
inline constexpr std::uint16_t kMpMinTickRateHz = 1U;
inline constexpr std::uint16_t kMpMaxTickRateHz = 240U;

enum class MpProtocolError : std::uint8_t
{
    PacketTooSmall = 1U,
    PacketTooLarge,
    BadMagic,
    UnsupportedVersion,
    NonZeroFlags,
    LengthMismatch,
    ChecksumMismatch,
    UnknownMessageType,
    TruncatedPayload,
    TrailingBytes,
    InvalidEnumValue,
    InvalidBooleanByte,
    InvalidSlotIndex,
    InvalidSessionId,
    InvalidName,
    InvalidTickRate,
    InvalidSnapshotLayout,
    AllocationFailed,
};

[[nodiscard]] constexpr std::string_view MpProtocolErrorName(
    const MpProtocolError error) noexcept
{
    switch (error)
    {
    case MpProtocolError::PacketTooSmall:
        return "PacketTooSmall";
    case MpProtocolError::PacketTooLarge:
        return "PacketTooLarge";
    case MpProtocolError::BadMagic:
        return "BadMagic";
    case MpProtocolError::UnsupportedVersion:
        return "UnsupportedVersion";
    case MpProtocolError::NonZeroFlags:
        return "NonZeroFlags";
    case MpProtocolError::LengthMismatch:
        return "LengthMismatch";
    case MpProtocolError::ChecksumMismatch:
        return "ChecksumMismatch";
    case MpProtocolError::UnknownMessageType:
        return "UnknownMessageType";
    case MpProtocolError::TruncatedPayload:
        return "TruncatedPayload";
    case MpProtocolError::TrailingBytes:
        return "TrailingBytes";
    case MpProtocolError::InvalidEnumValue:
        return "InvalidEnumValue";
    case MpProtocolError::InvalidBooleanByte:
        return "InvalidBooleanByte";
    case MpProtocolError::InvalidSlotIndex:
        return "InvalidSlotIndex";
    case MpProtocolError::InvalidSessionId:
        return "InvalidSessionId";
    case MpProtocolError::InvalidName:
        return "InvalidName";
    case MpProtocolError::InvalidTickRate:
        return "InvalidTickRate";
    case MpProtocolError::InvalidSnapshotLayout:
        return "InvalidSnapshotLayout";
    case MpProtocolError::AllocationFailed:
        return "AllocationFailed";
    }
    return "Unknown";
}

// Fixed-capacity printable ASCII identifier (1..24 chars when populated; at
// least one non-space visible character). Owns its characters by value.
struct MpSanitizedName final
{
    [[nodiscard]] static std::expected<MpSanitizedName, MpProtocolError> From(
        std::string_view text) noexcept;

    [[nodiscard]] constexpr std::string_view view() const noexcept
    {
        return std::string_view(chars_.data(), length_);
    }

    [[nodiscard]] constexpr std::size_t size() const noexcept
    {
        return length_;
    }

    [[nodiscard]] constexpr bool empty() const noexcept
    {
        return length_ == 0U;
    }

    [[nodiscard]] bool IsValidNonEmpty() const noexcept;

    friend constexpr bool operator==(
        const MpSanitizedName&, const MpSanitizedName&) noexcept = default;

private:
    std::array<char, kMpMaxNameLength> chars_{};
    std::uint8_t length_ = 0U;
};

static_assert(kMpMaxNameLength <= 255U);

enum class MpMessageType : std::uint8_t
{
    Hello = 1U,
    Welcome = 2U,
    Reject = 3U,
    LobbySnapshot = 4U,
    SetReady = 5U,
    StartMatch = 6U,
    InputTick = 7U,
    Heartbeat = 8U,
    Disconnect = 9U,
};

enum class MpRejectReason : std::uint8_t
{
    LobbyFull = 1U,
    DuplicateName = 2U,
    MatchAlreadyStarted = 3U,
    InvalidName = 4U,
    VersionMismatch = 5U,
    ProtocolError = 6U,
};

enum class MpLobbyPhase : std::uint8_t
{
    Lobby = 1U,
    InMatch = 2U,
};

enum class MpDisconnectReason : std::uint8_t
{
    Requested = 1U,
    HostShutdown = 2U,
    HeartbeatTimeout = 3U,
    ProtocolViolation = 4U,
};

struct MpHelloMessage final
{
    MpSanitizedName player_name{};
    std::uint32_t client_nonce = 0U;

    bool operator==(const MpHelloMessage&) const noexcept = default;
};

struct MpWelcomeMessage final
{
    std::uint8_t assigned_slot = 0U;
    std::uint32_t session_id = 0U;
    std::uint32_t echoed_nonce = 0U;
    MpSanitizedName lobby_name{};

    bool operator==(const MpWelcomeMessage&) const noexcept = default;
};

struct MpRejectMessage final
{
    MpRejectReason reason = MpRejectReason::ProtocolError;

    bool operator==(const MpRejectMessage&) const noexcept = default;
};

struct MpLobbySlotInfo final
{
    std::uint8_t slot_index = 0U;
    bool occupied = false;
    bool ready = false;
    bool is_host = false;
    MpSanitizedName player_name{};

    bool operator==(const MpLobbySlotInfo&) const noexcept = default;
};

struct MpLobbySnapshotMessage final
{
    std::uint32_t session_id = 0U;
    MpLobbyPhase phase = MpLobbyPhase::Lobby;
    MpSanitizedName lobby_name{};
    std::uint8_t slot_count = kMpMaxSquadSlots;
    std::array<MpLobbySlotInfo, kMpMaxSquadSlots> slots{};

    bool operator==(const MpLobbySnapshotMessage&) const noexcept = default;
};

struct MpSetReadyMessage final
{
    std::uint32_t session_id = 0U;
    std::uint8_t slot_index = 0U;
    bool ready = false;

    bool operator==(const MpSetReadyMessage&) const noexcept = default;
};

struct MpStartMatchMessage final
{
    std::uint32_t session_id = 0U;
    std::uint32_t match_seed = 0U;
    std::uint16_t tick_rate_hz = 60U;

    bool operator==(const MpStartMatchMessage&) const noexcept = default;
};

struct MpInputTickMessage final
{
    std::uint32_t session_id = 0U;
    std::uint8_t slot_index = 0U;
    std::uint32_t sim_tick = 0U;
    std::uint16_t action_bits = 0U;
    std::int16_t move_x_q12 = 0;
    std::int16_t move_y_q12 = 0;
    std::int16_t aim_yaw_q12 = 0;
    std::int16_t aim_pitch_q12 = 0;

    bool operator==(const MpInputTickMessage&) const noexcept = default;
};

struct MpHeartbeatMessage final
{
    std::uint32_t session_id = 0U;
    std::uint8_t slot_index = 0U;
    std::uint32_t ping_token = 0U;

    bool operator==(const MpHeartbeatMessage&) const noexcept = default;
};

struct MpDisconnectMessage final
{
    std::uint32_t session_id = 0U;
    std::uint8_t slot_index = 0U;
    MpDisconnectReason reason = MpDisconnectReason::Requested;

    bool operator==(const MpDisconnectMessage&) const noexcept = default;
};

using MpMessagePayload = std::variant<
    MpHelloMessage,
    MpWelcomeMessage,
    MpRejectMessage,
    MpLobbySnapshotMessage,
    MpSetReadyMessage,
    MpStartMatchMessage,
    MpInputTickMessage,
    MpHeartbeatMessage,
    MpDisconnectMessage>;

struct MpPacket final
{
    std::uint32_t sequence = 0U;
    MpMessagePayload payload;

    bool operator==(const MpPacket&) const noexcept = default;
};

[[nodiscard]] MpMessageType MessageTypeOf(const MpMessagePayload& payload) noexcept;

// Standard IEEE 802.3 CRC-32 (reflected polynomial 0xEDB88320).
[[nodiscard]] std::uint32_t ComputeMpCrc32(
    std::span<const std::byte> data) noexcept;

// Encodes one validated packet into an owned little-endian byte buffer framed
// with magic, version, message type, zero flags, sequence, length, and CRC-32.
[[nodiscard]] std::expected<std::vector<std::byte>, MpProtocolError>
EncodeMpPacket(const MpPacket& packet) noexcept;

// Verifies framing, version, bounds, and CRC-32 before decoding the payload.
// Rejects truncation, trailing bytes, non-printable ASCII, and invalid enums.
[[nodiscard]] std::expected<MpPacket, MpProtocolError> DecodeMpPacket(
    std::span<const std::byte> wire_bytes) noexcept;

// ASCII case-insensitive equality for duplicate-name checks without locale.
[[nodiscard]] bool MpNamesEqualCaseInsensitive(
    std::string_view lhs, std::string_view rhs) noexcept;
} // namespace omega::multiplayer
