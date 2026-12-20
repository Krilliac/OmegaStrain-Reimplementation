#include "omega/multiplayer/mp_discovery.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using omega::multiplayer::ComputeMpCrc32;
using omega::multiplayer::DecodeMpDiscoveryBeacon;
using omega::multiplayer::DecodeMpDiscoveryProbe;
using omega::multiplayer::EncodeMpDiscoveryBeacon;
using omega::multiplayer::EncodeMpDiscoveryProbe;
using omega::multiplayer::IsMpDiscoveryDatagram;
using omega::multiplayer::kMpDiscoveryBeaconMaxWireBytes;
using omega::multiplayer::kMpDiscoveryBeaconMinWireBytes;
using omega::multiplayer::kMpDiscoveryCrcBytes;
using omega::multiplayer::kMpDiscoveryMagic;
using omega::multiplayer::kMpDiscoveryProbeWireBytes;
using omega::multiplayer::kMpMaxSquadSlots;
using omega::multiplayer::kMpProtocolMagic;
using omega::multiplayer::kMpTextCapacity;
using omega::multiplayer::MakeMpDiscoveryLobbyName;
using omega::multiplayer::MpDiscoveryBeacon;
using omega::multiplayer::MpDiscoveryError;
using omega::multiplayer::MpDiscoveryProbe;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

void WriteU32Le(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::byte>((value >> 24U) & 0xFFU);
}

void RecomputeTrailerCrc(std::vector<std::byte>& wire)
{
    const std::size_t crc_offset = wire.size() - kMpDiscoveryCrcBytes;
    const std::uint32_t crc =
        ComputeMpCrc32(std::span<const std::byte>(wire.data(), crc_offset));
    WriteU32Le(wire, crc_offset, crc);
}

void TestProbeRoundTripAndRejections()
{
    const MpDiscoveryProbe probe{.nonce = 0xCAFEBABEU};
    const auto encoded = EncodeMpDiscoveryProbe(probe);
    Check(encoded.has_value() && encoded->size() == kMpDiscoveryProbeWireBytes,
        "EncodeMpDiscoveryProbe produces exact 18-byte wire frame");
    if (!encoded)
        return;

    Check(IsMpDiscoveryDatagram(*encoded),
        "IsMpDiscoveryDatagram accepts encoded OODISC01 probe");
    Check(!IsMpDiscoveryDatagram(kMpProtocolMagic),
        "IsMpDiscoveryDatagram rejects OOMP0001 magic prefix");
    Check(!IsMpDiscoveryDatagram(std::span<const std::byte>(encoded->data(), 7U)),
        "IsMpDiscoveryDatagram rejects truncated < 8 byte buffer");

    const auto decoded = DecodeMpDiscoveryProbe(*encoded);
    Check(decoded.has_value() && *decoded == probe,
        "DecodeMpDiscoveryProbe round-trips nonce cleanly");

    // Cross-kind decode fails cleanly.
    const auto wrong_kind = DecodeMpDiscoveryBeacon(*encoded);
    Check(!wrong_kind && wrong_kind.error() == MpDiscoveryError::InvalidPacketKind,
        "DecodeMpDiscoveryBeacon rejects Probe packet");

    // Bad magic.
    std::vector<std::byte> bad_magic = *encoded;
    bad_magic[0] = std::byte{'X'};
    RecomputeTrailerCrc(bad_magic);
    const auto bad_magic_res = DecodeMpDiscoveryProbe(bad_magic);
    Check(!bad_magic_res && bad_magic_res.error() == MpDiscoveryError::BadMagic,
        "DecodeMpDiscoveryProbe rejects bad magic");

    // Unsupported version.
    std::vector<std::byte> bad_version = *encoded;
    bad_version[8] = static_cast<std::byte>(2U);
    RecomputeTrailerCrc(bad_version);
    const auto bad_ver_res = DecodeMpDiscoveryProbe(bad_version);
    Check(!bad_ver_res && bad_ver_res.error() == MpDiscoveryError::UnsupportedVersion,
        "DecodeMpDiscoveryProbe rejects unsupported version");

    // Corrupted CRC-32.
    std::vector<std::byte> bad_crc = *encoded;
    bad_crc[10] = static_cast<std::byte>(std::to_integer<std::uint8_t>(bad_crc[10]) ^ 0xFFU);
    const auto bad_crc_res = DecodeMpDiscoveryProbe(bad_crc);
    Check(!bad_crc_res && bad_crc_res.error() == MpDiscoveryError::ChecksumMismatch,
        "DecodeMpDiscoveryProbe rejects corrupted CRC-32");

    // Truncated packet.
    const auto truncated = DecodeMpDiscoveryProbe(
        std::span<const std::byte>(encoded->data(), encoded->size() - 1U));
    Check(!truncated, "DecodeMpDiscoveryProbe rejects truncated packet");

    // Trailing byte (even with recomputed CRC) fails LengthMismatch.
    std::vector<std::byte> trailing = *encoded;
    trailing.insert(trailing.end() - static_cast<std::ptrdiff_t>(kMpDiscoveryCrcBytes),
        std::byte{0x00});
    RecomputeTrailerCrc(trailing);
    const auto trailing_res = DecodeMpDiscoveryProbe(trailing);
    Check(!trailing_res && trailing_res.error() == MpDiscoveryError::LengthMismatch,
        "DecodeMpDiscoveryProbe rejects trailing bytes");

    // Oversized packet fails PacketTooLarge.
    std::vector<std::byte> oversized(kMpDiscoveryBeaconMaxWireBytes + 1U, std::byte{0});
    for (std::size_t i = 0U; i < kMpDiscoveryMagic.size(); ++i)
        oversized[i] = kMpDiscoveryMagic[i];
    const auto oversized_res = DecodeMpDiscoveryProbe(oversized);
    Check(!oversized_res && oversized_res.error() == MpDiscoveryError::PacketTooLarge,
        "DecodeMpDiscoveryProbe rejects oversized packet");
}

void TestBeaconRoundTripAndRejections()
{
    const MpDiscoveryBeacon beacon{
        .nonce = 0x12345678U,
        .session_id = 4242U,
        .game_port = 27960U,
        .connected_count = 2U,
        .max_slots = kMpMaxSquadSlots,
        .in_match = true,
        .lobby_name = MakeMpDiscoveryLobbyName("OPENOMEGA HOST #1"),
    };

    const auto encoded = EncodeMpDiscoveryBeacon(beacon);
    Check(encoded.has_value() &&
              encoded->size() == kMpDiscoveryBeaconMinWireBytes + beacon.lobby_name.size(),
        "EncodeMpDiscoveryBeacon produces exact expected byte length");
    if (!encoded)
        return;

    const auto decoded = DecodeMpDiscoveryBeacon(*encoded);
    Check(decoded.has_value() && *decoded == beacon &&
              decoded->lobby_name.view() == "OPENOMEGA HOST #1",
        "DecodeMpDiscoveryBeacon round-trips all fields including punctuation ASCII lobby_name");

    // Cross-kind decode fails cleanly.
    const auto wrong_kind = DecodeMpDiscoveryProbe(*encoded);
    Check(!wrong_kind && wrong_kind.error() == MpDiscoveryError::InvalidPacketKind,
        "DecodeMpDiscoveryProbe rejects Beacon packet");

    // Empty lobby_name and maximum 31-char lobby_name both round-trip.
    MpDiscoveryBeacon empty_name = beacon;
    empty_name.lobby_name = {};
    empty_name.in_match = false;
    const auto enc_empty = EncodeMpDiscoveryBeacon(empty_name);
    Check(enc_empty.has_value() && enc_empty->size() == kMpDiscoveryBeaconMinWireBytes,
        "EncodeMpDiscoveryBeacon handles empty lobby_name at minimum 28 bytes");
    if (enc_empty)
    {
        const auto dec_empty = DecodeMpDiscoveryBeacon(*enc_empty);
        Check(dec_empty.has_value() && *dec_empty == empty_name,
            "DecodeMpDiscoveryBeacon round-trips empty lobby_name");
    }

    MpDiscoveryBeacon max_name = beacon;
    max_name.lobby_name = MakeMpDiscoveryLobbyName(std::string(50U, 'Z'));
    Check(max_name.lobby_name.size() == kMpTextCapacity,
        "MakeMpDiscoveryLobbyName clamps to kMpTextCapacity (31 chars)");
    const auto enc_max = EncodeMpDiscoveryBeacon(max_name);
    Check(enc_max.has_value() && enc_max->size() == kMpDiscoveryBeaconMaxWireBytes,
        "EncodeMpDiscoveryBeacon handles max 31-char lobby_name at 59 bytes");
    if (enc_max)
    {
        const auto dec_max = DecodeMpDiscoveryBeacon(*enc_max);
        Check(dec_max.has_value() && *dec_max == max_name,
            "DecodeMpDiscoveryBeacon round-trips max-length lobby_name");
    }

    // Invalid slot counts on encode.
    MpDiscoveryBeacon bad_slots = beacon;
    bad_slots.connected_count = 5U;
    Check(!EncodeMpDiscoveryBeacon(bad_slots) &&
              EncodeMpDiscoveryBeacon(bad_slots).error() == MpDiscoveryError::InvalidSlotCounts,
        "EncodeMpDiscoveryBeacon rejects connected_count > max_slots");

    bad_slots.connected_count = 0U;
    bad_slots.max_slots = 0U;
    Check(!EncodeMpDiscoveryBeacon(bad_slots) &&
              EncodeMpDiscoveryBeacon(bad_slots).error() == MpDiscoveryError::InvalidSlotCounts,
        "EncodeMpDiscoveryBeacon rejects max_slots == 0");

    // Invalid boolean byte in wire payload (with valid CRC).
    std::vector<std::byte> bad_bool = *encoded;
    bad_bool[22U] = static_cast<std::byte>(2U);
    RecomputeTrailerCrc(bad_bool);
    const auto bad_bool_res = DecodeMpDiscoveryBeacon(bad_bool);
    Check(!bad_bool_res && bad_bool_res.error() == MpDiscoveryError::InvalidBooleanByte,
        "DecodeMpDiscoveryBeacon rejects non-boolean in_match byte");

    // Non-ASCII byte inside lobby_name (with valid CRC).
    std::vector<std::byte> bad_ascii = *encoded;
    bad_ascii[24U] = static_cast<std::byte>(0x01U);
    RecomputeTrailerCrc(bad_ascii);
    const auto bad_ascii_res = DecodeMpDiscoveryBeacon(bad_ascii);
    Check(!bad_ascii_res && bad_ascii_res.error() == MpDiscoveryError::InvalidLobbyName,
        "DecodeMpDiscoveryBeacon rejects non-printable ASCII in lobby_name");

    // Non-ASCII high byte (> 0x7E) inside lobby_name (with valid CRC).
    std::vector<std::byte> bad_high_ascii = *encoded;
    bad_high_ascii[24U] = static_cast<std::byte>(0x80U);
    RecomputeTrailerCrc(bad_high_ascii);
    const auto bad_high_res = DecodeMpDiscoveryBeacon(bad_high_ascii);
    Check(!bad_high_res && bad_high_res.error() == MpDiscoveryError::InvalidLobbyName,
        "DecodeMpDiscoveryBeacon rejects >0x7E byte in lobby_name");

    // Declared name_len mismatch vs wire length (with valid CRC).
    std::vector<std::byte> bad_len = *encoded;
    bad_len[23U] = static_cast<std::byte>(1U);
    RecomputeTrailerCrc(bad_len);
    const auto bad_len_res = DecodeMpDiscoveryBeacon(bad_len);
    Check(!bad_len_res && bad_len_res.error() == MpDiscoveryError::LengthMismatch,
        "DecodeMpDiscoveryBeacon rejects name_len mismatch");

    // Invalid packet kind byte (99, with valid CRC).
    std::vector<std::byte> unknown_kind = *encoded;
    unknown_kind[9U] = static_cast<std::byte>(99U);
    RecomputeTrailerCrc(unknown_kind);
    const auto unknown_kind_res = DecodeMpDiscoveryBeacon(unknown_kind);
    Check(!unknown_kind_res && unknown_kind_res.error() == MpDiscoveryError::InvalidPacketKind,
        "DecodeMpDiscoveryBeacon rejects unknown packet kind");
}
} // namespace

int main()
{
    TestProbeRoundTripAndRejections();
    TestBeaconRoundTripAndRejections();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " mp discovery test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_mp_discovery_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
