#pragma once

// Project-owned clean-room LAN/loopback server-browser discovery codec (M7).
//
// PROVENANCE: Designed and authored wholly within OpenOmega as a standalone
// binary discovery framing (magic `OODISC01`, v1) separate from `OOMP0001`
// lobby traffic (`MpMessageType 1..9`). Contains zero OS socket headers, zero
// SDL headers, zero retail DNAS / PS Rewired logic, and claims no retail online
// compatibility.
//
// Explicit little-endian wire layout with IEEE 802.3 CRC-32 integrity trailer:
//   Header (10 bytes):
//     [0..7]  magic      = "OODISC01"
//     [8]     version    = 1
//     [9]     kind       = 1 (Probe) | 2 (Beacon)
//   Probe body (4 bytes, total 18 bytes with 4-byte CRC-32):
//     [10..13] nonce     (uint32 LE)
//     [14..17] crc32     (uint32 LE over [0..13])
//   Beacon body (14 + name_len bytes, total 28..59 bytes with 4-byte CRC-32):
//     [10..13] nonce           (uint32 LE)
//     [14..17] session_id      (uint32 LE)
//     [18..19] game_port       (uint16 LE)
//     [20]     connected_count (uint8)
//     [21]     max_slots       (uint8, 1..kMpMaxSquadSlots)
//     [22]     in_match        (uint8, 0 or 1)
//     [23]     name_len        (uint8, 0..kMpTextCapacity)
//     [24..24+name_len-1]      lobby_name ASCII bytes (0x20..0x7E)
//     [24+name_len..27+name_len] crc32 (uint32 LE over [0..23+name_len])

#include "omega/multiplayer/mp_menu.h"
#include "omega/multiplayer/mp_protocol.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <span>
#include <string_view>
#include <vector>

namespace omega::multiplayer
{
inline constexpr std::array<std::byte, 8U> kMpDiscoveryMagic{{
    std::byte{'O'},
    std::byte{'O'},
    std::byte{'D'},
    std::byte{'I'},
    std::byte{'S'},
    std::byte{'C'},
    std::byte{'0'},
    std::byte{'1'},
}};

inline constexpr std::uint8_t kMpDiscoveryVersion = 1U;
inline constexpr std::size_t kMpDiscoveryHeaderBytes = 10U;
inline constexpr std::size_t kMpDiscoveryCrcBytes = 4U;
inline constexpr std::size_t kMpDiscoveryProbeWireBytes =
    kMpDiscoveryHeaderBytes + 4U + kMpDiscoveryCrcBytes; // 18 bytes
inline constexpr std::size_t kMpDiscoveryBeaconFixedPayloadBytes = 14U;
inline constexpr std::size_t kMpDiscoveryBeaconMinWireBytes =
    kMpDiscoveryHeaderBytes + kMpDiscoveryBeaconFixedPayloadBytes + kMpDiscoveryCrcBytes; // 28 bytes
inline constexpr std::size_t kMpDiscoveryBeaconMaxWireBytes =
    kMpDiscoveryBeaconMinWireBytes + kMpTextCapacity; // 59 bytes

enum class MpDiscoveryPacketKind : std::uint8_t
{
    Probe = 1U,
    Beacon = 2U,
};

enum class MpDiscoveryError : std::uint8_t
{
    PacketTooSmall = 1U,
    PacketTooLarge,
    BadMagic,
    UnsupportedVersion,
    InvalidPacketKind,
    LengthMismatch,
    ChecksumMismatch,
    InvalidBooleanByte,
    InvalidSlotCounts,
    InvalidLobbyName,
    AllocationFailed,
};

[[nodiscard]] constexpr std::string_view MpDiscoveryErrorName(
    const MpDiscoveryError error) noexcept
{
    switch (error)
    {
    case MpDiscoveryError::PacketTooSmall:
        return "PacketTooSmall";
    case MpDiscoveryError::PacketTooLarge:
        return "PacketTooLarge";
    case MpDiscoveryError::BadMagic:
        return "BadMagic";
    case MpDiscoveryError::UnsupportedVersion:
        return "UnsupportedVersion";
    case MpDiscoveryError::InvalidPacketKind:
        return "InvalidPacketKind";
    case MpDiscoveryError::LengthMismatch:
        return "LengthMismatch";
    case MpDiscoveryError::ChecksumMismatch:
        return "ChecksumMismatch";
    case MpDiscoveryError::InvalidBooleanByte:
        return "InvalidBooleanByte";
    case MpDiscoveryError::InvalidSlotCounts:
        return "InvalidSlotCounts";
    case MpDiscoveryError::InvalidLobbyName:
        return "InvalidLobbyName";
    case MpDiscoveryError::AllocationFailed:
        return "AllocationFailed";
    }
    return "Unknown";
}

struct MpDiscoveryProbe final
{
    std::uint32_t nonce = 0U;

    bool operator==(const MpDiscoveryProbe&) const noexcept = default;
};

struct MpDiscoveryBeacon final
{
    std::uint32_t nonce = 0U;
    std::uint32_t session_id = 0U;
    std::uint16_t game_port = 0U;
    std::uint8_t connected_count = 0U;
    std::uint8_t max_slots = kMpMaxSquadSlots;
    bool in_match = false;
    MpTextField lobby_name{};

    bool operator==(const MpDiscoveryBeacon&) const noexcept = default;
};

namespace detail
{
[[nodiscard]] constexpr bool IsPrintableDiscoveryAscii(const char ch) noexcept
{
    const auto byte = static_cast<unsigned char>(ch);
    return byte >= 0x20U && byte <= 0x7EU;
}

inline void AppendDiscoveryU16Le(
    std::vector<std::byte>& out,
    const std::uint16_t value)
{
    out.push_back(static_cast<std::byte>(value & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
}

inline void AppendDiscoveryU32Le(
    std::vector<std::byte>& out,
    const std::uint32_t value)
{
    out.push_back(static_cast<std::byte>(value & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 24U) & 0xFFU));
}

[[nodiscard]] constexpr std::uint16_t ReadDiscoveryU16Le(
    const std::span<const std::byte> bytes,
    const std::size_t offset) noexcept
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
        static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U));
}

[[nodiscard]] constexpr std::uint32_t ReadDiscoveryU32Le(
    const std::span<const std::byte> bytes,
    const std::size_t offset) noexcept
{
    return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 2U])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 3U])) << 24U);
}

[[nodiscard]] inline std::expected<void, MpDiscoveryError> ValidateDiscoveryEnvelope(
    const std::span<const std::byte> wire_bytes,
    const MpDiscoveryPacketKind expected_kind) noexcept
{
    if (wire_bytes.size() < kMpDiscoveryHeaderBytes + kMpDiscoveryCrcBytes)
        return std::unexpected(MpDiscoveryError::PacketTooSmall);
    if (wire_bytes.size() > kMpDiscoveryBeaconMaxWireBytes)
        return std::unexpected(MpDiscoveryError::PacketTooLarge);

    for (std::size_t i = 0U; i < kMpDiscoveryMagic.size(); ++i)
    {
        if (wire_bytes[i] != kMpDiscoveryMagic[i])
            return std::unexpected(MpDiscoveryError::BadMagic);
    }

    const std::uint8_t version = std::to_integer<std::uint8_t>(wire_bytes[8U]);
    if (version != kMpDiscoveryVersion)
        return std::unexpected(MpDiscoveryError::UnsupportedVersion);

    const std::uint8_t kind = std::to_integer<std::uint8_t>(wire_bytes[9U]);
    if (kind != static_cast<std::uint8_t>(expected_kind))
        return std::unexpected(MpDiscoveryError::InvalidPacketKind);

    const std::size_t crc_offset = wire_bytes.size() - kMpDiscoveryCrcBytes;
    const std::uint32_t expected_crc = ComputeMpCrc32(wire_bytes.first(crc_offset));
    const std::uint32_t actual_crc = ReadDiscoveryU32Le(wire_bytes, crc_offset);
    if (actual_crc != expected_crc)
        return std::unexpected(MpDiscoveryError::ChecksumMismatch);

    return {};
}
} // namespace detail

// Builds a bounded printable-ASCII MpTextField (0..kMpTextCapacity chars) from
// caller text for discovery beacon lobby names.
[[nodiscard]] constexpr MpTextField MakeMpDiscoveryLobbyName(
    const std::string_view text) noexcept
{
    MpTextField field{};
    for (const char ch : text)
    {
        if (field.size() >= kMpTextCapacity)
            break;
        if (!detail::IsPrintableDiscoveryAscii(ch))
            continue;
        if (ch == ' ')
            MpTextInsert(field, ch, MpTextFieldKind::Name);
        else
            MpTextInsert(field, ch, MpTextFieldKind::ConnectionTarget);
    }
    return field;
}

[[nodiscard]] constexpr bool IsMpDiscoveryDatagram(
    const std::span<const std::byte> wire_bytes) noexcept
{
    if (wire_bytes.size() < kMpDiscoveryMagic.size())
        return false;
    for (std::size_t i = 0U; i < kMpDiscoveryMagic.size(); ++i)
    {
        if (wire_bytes[i] != kMpDiscoveryMagic[i])
            return false;
    }
    return true;
}

[[nodiscard]] inline std::expected<std::vector<std::byte>, MpDiscoveryError>
EncodeMpDiscoveryProbe(const MpDiscoveryProbe& probe) noexcept
{
    try
    {
        std::vector<std::byte> wire;
        wire.reserve(kMpDiscoveryProbeWireBytes);
        wire.insert(wire.end(), kMpDiscoveryMagic.begin(), kMpDiscoveryMagic.end());
        wire.push_back(static_cast<std::byte>(kMpDiscoveryVersion));
        wire.push_back(static_cast<std::byte>(MpDiscoveryPacketKind::Probe));
        detail::AppendDiscoveryU32Le(wire, probe.nonce);
        const std::uint32_t crc = ComputeMpCrc32(wire);
        detail::AppendDiscoveryU32Le(wire, crc);
        return wire;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MpDiscoveryError::AllocationFailed);
    }
}

[[nodiscard]] inline std::expected<MpDiscoveryProbe, MpDiscoveryError>
DecodeMpDiscoveryProbe(const std::span<const std::byte> wire_bytes) noexcept
{
    const auto envelope =
        detail::ValidateDiscoveryEnvelope(wire_bytes, MpDiscoveryPacketKind::Probe);
    if (!envelope)
        return std::unexpected(envelope.error());
    if (wire_bytes.size() != kMpDiscoveryProbeWireBytes)
        return std::unexpected(MpDiscoveryError::LengthMismatch);

    return MpDiscoveryProbe{
        .nonce = detail::ReadDiscoveryU32Le(wire_bytes, kMpDiscoveryHeaderBytes),
    };
}

[[nodiscard]] inline std::expected<std::vector<std::byte>, MpDiscoveryError>
EncodeMpDiscoveryBeacon(const MpDiscoveryBeacon& beacon) noexcept
{
    if (beacon.max_slots == 0U || beacon.max_slots > kMpMaxSquadSlots ||
        beacon.connected_count > beacon.max_slots)
    {
        return std::unexpected(MpDiscoveryError::InvalidSlotCounts);
    }

    const std::string_view name = beacon.lobby_name.view();
    if (name.size() > kMpTextCapacity)
        return std::unexpected(MpDiscoveryError::InvalidLobbyName);
    for (const char ch : name)
    {
        if (!detail::IsPrintableDiscoveryAscii(ch))
            return std::unexpected(MpDiscoveryError::InvalidLobbyName);
    }

    try
    {
        std::vector<std::byte> wire;
        wire.reserve(kMpDiscoveryBeaconMinWireBytes + name.size());
        wire.insert(wire.end(), kMpDiscoveryMagic.begin(), kMpDiscoveryMagic.end());
        wire.push_back(static_cast<std::byte>(kMpDiscoveryVersion));
        wire.push_back(static_cast<std::byte>(MpDiscoveryPacketKind::Beacon));
        detail::AppendDiscoveryU32Le(wire, beacon.nonce);
        detail::AppendDiscoveryU32Le(wire, beacon.session_id);
        detail::AppendDiscoveryU16Le(wire, beacon.game_port);
        wire.push_back(static_cast<std::byte>(beacon.connected_count));
        wire.push_back(static_cast<std::byte>(beacon.max_slots));
        wire.push_back(static_cast<std::byte>(beacon.in_match ? 1U : 0U));
        wire.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(name.size())));
        for (const char ch : name)
            wire.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
        const std::uint32_t crc = ComputeMpCrc32(wire);
        detail::AppendDiscoveryU32Le(wire, crc);
        return wire;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MpDiscoveryError::AllocationFailed);
    }
}

[[nodiscard]] inline std::expected<MpDiscoveryBeacon, MpDiscoveryError>
DecodeMpDiscoveryBeacon(const std::span<const std::byte> wire_bytes) noexcept
{
    const auto envelope =
        detail::ValidateDiscoveryEnvelope(wire_bytes, MpDiscoveryPacketKind::Beacon);
    if (!envelope)
        return std::unexpected(envelope.error());
    if (wire_bytes.size() < kMpDiscoveryBeaconMinWireBytes)
        return std::unexpected(MpDiscoveryError::PacketTooSmall);

    const std::uint8_t connected_count = std::to_integer<std::uint8_t>(wire_bytes[20U]);
    const std::uint8_t max_slots = std::to_integer<std::uint8_t>(wire_bytes[21U]);
    const std::uint8_t in_match_raw = std::to_integer<std::uint8_t>(wire_bytes[22U]);
    const std::uint8_t name_len = std::to_integer<std::uint8_t>(wire_bytes[23U]);

    if (name_len > kMpTextCapacity)
        return std::unexpected(MpDiscoveryError::InvalidLobbyName);
    const std::size_t expected_total =
        kMpDiscoveryBeaconMinWireBytes + static_cast<std::size_t>(name_len);
    if (wire_bytes.size() != expected_total)
        return std::unexpected(MpDiscoveryError::LengthMismatch);

    if (max_slots == 0U || max_slots > kMpMaxSquadSlots || connected_count > max_slots)
        return std::unexpected(MpDiscoveryError::InvalidSlotCounts);
    if (in_match_raw > 1U)
        return std::unexpected(MpDiscoveryError::InvalidBooleanByte);

    MpTextField lobby_name{};
    for (std::size_t i = 0U; i < static_cast<std::size_t>(name_len); ++i)
    {
        const char ch =
            static_cast<char>(std::to_integer<unsigned char>(wire_bytes[24U + i]));
        if (!detail::IsPrintableDiscoveryAscii(ch))
            return std::unexpected(MpDiscoveryError::InvalidLobbyName);
        if (ch == ' ')
            MpTextInsert(lobby_name, ch, MpTextFieldKind::Name);
        else
            MpTextInsert(lobby_name, ch, MpTextFieldKind::ConnectionTarget);
    }

    return MpDiscoveryBeacon{
        .nonce = detail::ReadDiscoveryU32Le(wire_bytes, 10U),
        .session_id = detail::ReadDiscoveryU32Le(wire_bytes, 14U),
        .game_port = detail::ReadDiscoveryU16Le(wire_bytes, 18U),
        .connected_count = connected_count,
        .max_slots = max_slots,
        .in_match = (in_match_raw == 1U),
        .lobby_name = lobby_name,
    };
}
} // namespace omega::multiplayer
