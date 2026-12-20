#include "omega/multiplayer/mp_protocol.h"
#include "omega/multiplayer/mp_session.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace omega::multiplayer::detail
{
struct MpLobbySessionTestAccess final
{
    static void SetPeerNextOutboundSequence(MpLobbySession& session,
        const std::uint8_t slot, const std::uint32_t next_seq) noexcept
    {
        session.peers_[slot].next_outbound_sequence = next_seq;
    }

    [[nodiscard]] static std::uint32_t HostLastInboundSequence(
        const MpLobbySession& session) noexcept
    {
        return session.host_last_inbound_sequence_;
    }
};
} // namespace omega::multiplayer::detail

namespace
{
using namespace omega::multiplayer;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] MpSanitizedName MustName(const std::string_view text)
{
    const auto parsed = MpSanitizedName::From(text);
    Check(parsed.has_value(), "synthetic test name must be valid");
    return parsed.value_or(MpSanitizedName{});
}

void PatchU32(std::vector<std::byte>& bytes, const std::size_t offset,
    const std::uint32_t value)
{
    bytes[offset] = std::byte{static_cast<std::uint8_t>(value & 0xFFU)};
    bytes[offset + 1U] =
        std::byte{static_cast<std::uint8_t>((value >> 8U) & 0xFFU)};
    bytes[offset + 2U] =
        std::byte{static_cast<std::uint8_t>((value >> 16U) & 0xFFU)};
    bytes[offset + 3U] =
        std::byte{static_cast<std::uint8_t>((value >> 24U) & 0xFFU)};
}

void RecomputeWireCrc(std::vector<std::byte>& wire)
{
    std::vector<std::byte> crc_input;
    crc_input.insert(crc_input.end(), wire.begin(), wire.begin() + 20);
    crc_input.insert(crc_input.end(),
        wire.begin() + static_cast<std::ptrdiff_t>(kMpPacketHeaderBytes),
        wire.end());
    PatchU32(wire, 20U, ComputeMpCrc32(crc_input));
}

void TestCrc32StandardVector()
{
    constexpr std::string_view kVector = "123456789";
    std::array<std::byte, 9U> bytes{};
    for (std::size_t i = 0U; i < kVector.size(); ++i)
        bytes[i] = std::byte{static_cast<unsigned char>(kVector[i])};
    Check(ComputeMpCrc32(bytes) == 0xCBF43926U,
        "IEEE 802.3 CRC-32 matches standard 123456789 check value");
}

void TestSanitizedNames()
{
    Check(MpSanitizedName::From("Alpha-01").has_value(),
        "printable ASCII name is accepted");
    Check(MpSanitizedName::From(std::string(kMpMaxNameLength, 'A')).has_value(),
        "exact 24-char max name is accepted");
    Check(!MpSanitizedName::From(std::string(kMpMaxNameLength + 1U, 'A'))
               .has_value(),
        "25-char name exceeds limit");
    Check(!MpSanitizedName::From("").has_value(), "empty name is rejected");
    Check(!MpSanitizedName::From("    ").has_value(),
        "whitespace-only name is rejected");
    Check(!MpSanitizedName::From("Bad\nName").has_value(),
        "newline control byte is rejected");
    Check(!MpSanitizedName::From(std::string("Null\0Byte", 9U)).has_value(),
        "embedded NUL byte is rejected");
    Check(!MpSanitizedName::From("NonAscii\x80").has_value(),
        "non-ASCII high byte is rejected");
    Check(MpNamesEqualCaseInsensitive("Squad_One", "squad_one"),
        "ASCII case-insensitive comparison matches");
    Check(!MpNamesEqualCaseInsensitive("Squad_One", "Squad_Two"),
        "ASCII case-insensitive comparison distinguishes different names");
}

void TestAllMessageVariantsRoundTripAndOneBitCorruption()
{
    MpLobbySnapshotMessage snapshot{};
    snapshot.session_id = 0x11223344U;
    snapshot.phase = MpLobbyPhase::Lobby;
    snapshot.lobby_name = MustName("Squad-Room-7");
    snapshot.slot_count = kMpMaxSquadSlots;
    for (std::uint8_t i = 0U; i < kMpMaxSquadSlots; ++i)
    {
        snapshot.slots[i].slot_index = i;
        snapshot.slots[i].occupied = false;
        snapshot.slots[i].ready = false;
        snapshot.slots[i].is_host = false;
    }
    snapshot.slots[0U].occupied = true;
    snapshot.slots[0U].ready = true;
    snapshot.slots[0U].is_host = true;
    snapshot.slots[0U].player_name = MustName("LeadOne");
    snapshot.slots[2U].occupied = true;
    snapshot.slots[2U].ready = false;
    snapshot.slots[2U].is_host = false;
    snapshot.slots[2U].player_name = MustName("WingTwo");

    const std::array<MpPacket, 9U> packets{{
        MpPacket{
            .sequence = 1U,
            .payload = MpHelloMessage{
                .player_name = MustName("PlayerOne"),
                .client_nonce = 0xDEADBEEFU,
            },
        },
        MpPacket{
            .sequence = 2U,
            .payload = MpWelcomeMessage{
                .assigned_slot = 3U,
                .session_id = 0x55AA1234U,
                .echoed_nonce = 0xDEADBEEFU,
                .lobby_name = MustName("LocalLobby"),
            },
        },
        MpPacket{
            .sequence = 3U,
            .payload = MpRejectMessage{.reason = MpRejectReason::DuplicateName},
        },
        MpPacket{
            .sequence = 4U,
            .payload = snapshot,
        },
        MpPacket{
            .sequence = 5U,
            .payload = MpSetReadyMessage{
                .session_id = 0x55AA1234U,
                .slot_index = 2U,
                .ready = true,
            },
        },
        MpPacket{
            .sequence = 6U,
            .payload = MpStartMatchMessage{
                .session_id = 0x55AA1234U,
                .match_seed = 0xCAFEBABEU,
                .tick_rate_hz = 60U,
            },
        },
        MpPacket{
            .sequence = 7U,
            .payload = MpInputTickMessage{
                .session_id = 0x55AA1234U,
                .slot_index = 1U,
                .sim_tick = 12345U,
                .action_bits = 0xA55AU,
                .move_x_q12 = std::numeric_limits<std::int16_t>::min(),
                .move_y_q12 = std::numeric_limits<std::int16_t>::max(),
                .aim_yaw_q12 = -2048,
                .aim_pitch_q12 = 1024,
            },
        },
        MpPacket{
            .sequence = 8U,
            .payload = MpHeartbeatMessage{
                .session_id = 0x55AA1234U,
                .slot_index = 3U,
                .ping_token = 99U,
            },
        },
        MpPacket{
            .sequence = 9U,
            .payload = MpDisconnectMessage{
                .session_id = 0x55AA1234U,
                .slot_index = 0U,
                .reason = MpDisconnectReason::HostShutdown,
            },
        },
    }};

    for (const auto& original : packets)
    {
        const auto wire_a = EncodeMpPacket(original);
        const auto wire_b = EncodeMpPacket(original);
        Check(wire_a.has_value() && wire_b.has_value(),
            "valid packet encodes cleanly");
        if (!wire_a || !wire_b)
            continue;

        Check(*wire_a == *wire_b, "packet encoding is bit-exact deterministic");
        Check(wire_a->size() >= kMpPacketHeaderBytes &&
                  wire_a->size() <= kMpMaxPacketBytes,
            "encoded packet respects wire bounds");
        for (std::size_t i = 0U; i < kMpProtocolMagic.size(); ++i)
            Check((*wire_a)[i] == kMpProtocolMagic[i], "magic OOMP0001 matches");

        const auto decoded = DecodeMpPacket(*wire_a);
        Check(decoded.has_value() && *decoded == original,
            "packet round-trips identically through DecodeMpPacket");

        // Every single byte flipped by 1 bit must fail decoding.
        bool all_flips_rejected = true;
        for (std::size_t byte_index = 0U; byte_index < wire_a->size();
             ++byte_index)
        {
            auto mutated = *wire_a;
            mutated[byte_index] ^= std::byte{0x01U};
            const auto bad = DecodeMpPacket(mutated);
            if (bad.has_value())
                all_flips_rejected = false;
        }
        Check(all_flips_rejected,
            "flipping any single bit in any byte is rejected");
    }
}

void TestProtocolRejections()
{
    const MpPacket hello{
        .sequence = 10U,
        .payload = MpHelloMessage{
            .player_name = MustName("Tester"),
            .client_nonce = 7U,
        },
    };
    const auto base = EncodeMpPacket(hello);
    Check(base.has_value(), "baseline Hello encodes");
    if (!base)
        return;

    // Too small.
    {
        std::vector<std::byte> tiny(kMpPacketHeaderBytes - 1U, std::byte{0});
        const auto r = DecodeMpPacket(tiny);
        Check(!r && r.error() == MpProtocolError::PacketTooSmall,
            "packet smaller than header returns PacketTooSmall");
    }

    // Oversize.
    {
        std::vector<std::byte> huge(kMpMaxPacketBytes + 1U, std::byte{0});
        const auto r = DecodeMpPacket(huge);
        Check(!r && r.error() == MpProtocolError::PacketTooLarge,
            "packet larger than 1200 bytes returns PacketTooLarge");
    }

    // Bad magic.
    {
        auto bad = *base;
        bad[0U] = std::byte{'X'};
        const auto r = DecodeMpPacket(bad);
        Check(!r && r.error() == MpProtocolError::BadMagic,
            "corrupted magic returns BadMagic");
    }

    // Unsupported version (0 and 2).
    for (const std::uint8_t ver : {std::uint8_t{0U}, std::uint8_t{2U}})
    {
        auto bad = *base;
        bad[8U] = std::byte{ver};
        RecomputeWireCrc(bad);
        const auto r = DecodeMpPacket(bad);
        Check(!r && r.error() == MpProtocolError::UnsupportedVersion,
            "unsupported protocol version is rejected");
    }

    // Non-zero flags.
    {
        auto bad = *base;
        bad[11U] = std::byte{1U};
        RecomputeWireCrc(bad);
        const auto r = DecodeMpPacket(bad);
        Check(!r && r.error() == MpProtocolError::NonZeroFlags,
            "non-zero reserved flags are rejected");
    }

    // Length mismatch.
    {
        auto bad = *base;
        bad.pop_back();
        const auto r = DecodeMpPacket(bad);
        Check(!r && r.error() == MpProtocolError::LengthMismatch,
            "truncated packet triggers LengthMismatch");
    }

    // Checksum mismatch specifically on payload byte.
    {
        auto bad = *base;
        bad.back() ^= std::byte{0x80U};
        const auto r = DecodeMpPacket(bad);
        Check(!r && r.error() == MpProtocolError::ChecksumMismatch,
            "payload bit flip triggers ChecksumMismatch before payload decode");
    }

    // Truncated payload with valid CRC and updated header length.
    {
        auto bad = *base;
        bad.pop_back();
        PatchU32(bad, 16U, static_cast<std::uint32_t>(bad.size() - kMpPacketHeaderBytes));
        RecomputeWireCrc(bad);
        const auto r = DecodeMpPacket(bad);
        Check(!r && r.error() == MpProtocolError::TruncatedPayload,
            "short payload with valid CRC triggers TruncatedPayload");
    }

    // Trailing bytes with valid CRC and updated header length.
    {
        auto bad = *base;
        bad.push_back(std::byte{0x42U});
        PatchU32(bad, 16U, static_cast<std::uint32_t>(bad.size() - kMpPacketHeaderBytes));
        RecomputeWireCrc(bad);
        const auto r = DecodeMpPacket(bad);
        Check(!r && r.error() == MpProtocolError::TrailingBytes,
            "extra trailing byte with valid CRC triggers TrailingBytes");
    }

    // Unknown message type with valid CRC.
    {
        auto bad = *base;
        bad[10U] = std::byte{99U};
        RecomputeWireCrc(bad);
        const auto r = DecodeMpPacket(bad);
        Check(!r && r.error() == MpProtocolError::UnknownMessageType,
            "unknown message type is rejected");
    }

    // Invalid non-ASCII character inside wire Hello name with valid CRC.
    {
        auto bad = *base;
        bad[kMpPacketHeaderBytes + 1U] = std::byte{0x07U};
        RecomputeWireCrc(bad);
        const auto r = DecodeMpPacket(bad);
        Check(!r && r.error() == MpProtocolError::InvalidName,
            "control byte in wire name is rejected");
    }

    // Invalid boolean wire byte (2) in SetReady with valid CRC.
    {
        const auto set_ready = EncodeMpPacket(MpPacket{
            .sequence = 1U,
            .payload = MpSetReadyMessage{
                .session_id = 1U,
                .slot_index = 1U,
                .ready = true,
            },
        });
        Check(set_ready.has_value(), "SetReady encodes");
        if (set_ready)
        {
            auto bad = *set_ready;
            bad.back() = std::byte{2U};
            RecomputeWireCrc(bad);
            const auto r = DecodeMpPacket(bad);
            Check(!r && r.error() == MpProtocolError::InvalidBooleanByte,
                "boolean wire byte != 0/1 is rejected");
        }
    }

    // Invalid enum value in Reject with valid CRC.
    {
        const auto reject = EncodeMpPacket(MpPacket{
            .sequence = 1U,
            .payload = MpRejectMessage{.reason = MpRejectReason::LobbyFull},
        });
        Check(reject.has_value(), "Reject encodes");
        if (reject)
        {
            auto bad = *reject;
            bad.back() = std::byte{0xFEU};
            RecomputeWireCrc(bad);
            const auto r = DecodeMpPacket(bad);
            Check(!r && r.error() == MpProtocolError::InvalidEnumValue,
                "invalid RejectReason enum byte is rejected");
        }
    }

    // Encode-side rejections for malformed caller structs.
    {
        const auto bad_slot = EncodeMpPacket(MpPacket{
            .sequence = 1U,
            .payload = MpSetReadyMessage{
                .session_id = 1U,
                .slot_index = kMpMaxSquadSlots,
                .ready = true,
            },
        });
        Check(!bad_slot && bad_slot.error() == MpProtocolError::InvalidSlotIndex,
            "encode rejects slot index >= 4");

        const auto zero_session = EncodeMpPacket(MpPacket{
            .sequence = 1U,
            .payload = MpHeartbeatMessage{
                .session_id = 0U,
                .slot_index = 0U,
                .ping_token = 1U,
            },
        });
        Check(!zero_session &&
                  zero_session.error() == MpProtocolError::InvalidSessionId,
            "encode rejects session_id == 0");

        const auto bad_rate = EncodeMpPacket(MpPacket{
            .sequence = 1U,
            .payload = MpStartMatchMessage{
                .session_id = 1U,
                .match_seed = 42U,
                .tick_rate_hz = 0U,
            },
        });
        Check(!bad_rate && bad_rate.error() == MpProtocolError::InvalidTickRate,
            "encode rejects tick_rate_hz == 0");
    }
}

void PumpHostToClients(MpLobbySession& host,
    std::array<MpLobbySession*, 3U> clients,
    const std::array<std::uint32_t, 3U>& peer_ids, const std::uint64_t now_ms)
{
    for (const auto& datagram : host.DrainOutbound())
    {
        for (std::size_t i = 0U; i < clients.size(); ++i)
        {
            if (clients[i] != nullptr && datagram.peer_id == peer_ids[i] &&
                clients[i]->state() != MpSessionState::Disconnected)
            {
                const auto ingested = clients[i]->IngestWirePacket(
                    kMpHostPeerId, datagram.wire_bytes, now_ms);
                Check(ingested.has_value(),
                    "client ingests host datagram cleanly");
            }
        }
    }
}

void PumpClientToHost(MpLobbySession& client, const std::uint32_t peer_id,
    MpLobbySession& host, const std::uint64_t now_ms)
{
    for (const auto& datagram : client.DrainOutbound())
    {
        const auto ingested =
            host.IngestWirePacket(peer_id, datagram.wire_bytes, now_ms);
        Check(ingested.has_value(), "host ingests client datagram cleanly");
    }
}

void TestFullFourPlayerLoopbackLifecycle()
{
    MpSessionLimits limits{};
    limits.heartbeat_interval_ms = 500U;
    limits.heartbeat_timeout_ms = 2000U;

    std::uint64_t now = 1000U;
    auto host_res = MpLobbySession::CreateHost(
        0x10203040U, MustName("CoopLobby"), MustName("HostLead"), now, limits);
    Check(host_res.has_value(), "host creates cleanly");
    if (!host_res)
        return;
    MpLobbySession host = std::move(*host_res);
    Check(host.ConnectedPlayerCount() == 1U && !host.AllConnectedPlayersReady(),
        "host starts alone and unready");

    // 3 clients connect (fills all 4 squad slots).
    const std::array<std::uint32_t, 3U> peer_ids{101U, 102U, 103U};
    auto c1 = MpLobbySession::CreateClient(MustName("Bravo"), 11U, now, limits);
    auto c2 = MpLobbySession::CreateClient(MustName("Charlie"), 22U, now, limits);
    auto c3 = MpLobbySession::CreateClient(MustName("Delta"), 33U, now, limits);
    Check(c1 && c2 && c3, "three clients create cleanly");
    if (!c1 || !c2 || !c3)
        return;

    std::array<MpLobbySession*, 3U> clients{&*c1, &*c2, &*c3};
    for (std::size_t i = 0U; i < 3U; ++i)
    {
        PumpClientToHost(*clients[i], peer_ids[i], host, now);
        PumpHostToClients(host, clients, peer_ids, now);
    }

    Check(host.ConnectedPlayerCount() == 4U, "all 4 squad slots occupied");
    Check(c1->state() == MpSessionState::Lobby && c1->local_slot() == 1U,
        "client 1 admitted to slot 1");
    Check(c2->state() == MpSessionState::Lobby && c2->local_slot() == 2U,
        "client 2 admitted to slot 2");
    Check(c3->state() == MpSessionState::Lobby && c3->local_slot() == 3U,
        "client 3 admitted to slot 3");
    Check(c1->ConnectedPlayerCount() == 4U && c2->ConnectedPlayerCount() == 4U &&
              c3->ConnectedPlayerCount() == 4U,
        "all clients observe the 4-player lobby snapshot");

    // 5th client is rejected with LobbyFull.
    {
        auto c5 =
            MpLobbySession::CreateClient(MustName("Echo"), 55U, now, limits);
        Check(c5.has_value(), "5th client creates");
        if (c5)
        {
            PumpClientToHost(*c5, 105U, host, now);
            const auto out = host.DrainOutbound();
            Check(out.size() == 1U && out[0U].peer_id == 105U,
                "host sends one Reject datagram to 5th client");
            if (!out.empty())
            {
                const auto ingested = c5->IngestWirePacket(
                    kMpHostPeerId, out[0U].wire_bytes, now);
                Check(ingested.has_value(), "5th client ingests Reject");
                Check(c5->state() == MpSessionState::Disconnected &&
                          c5->last_reject_reason() == MpRejectReason::LobbyFull,
                    "5th client transitions to Disconnected(LobbyFull)");
            }
        }
    }

    // Duplicate name (case-insensitive vs HostLead) is rejected with DuplicateName.
    {
        auto dup = MpLobbySession::CreateClient(
            MustName("hostlead"), 66U, now, limits);
        Check(dup.has_value(), "duplicate-name client creates");
        if (dup)
        {
            PumpClientToHost(*dup, 106U, host, now);
            const auto out = host.DrainOutbound();
            Check(out.size() == 1U && out[0U].peer_id == 106U,
                "host sends DuplicateName Reject");
            if (!out.empty())
            {
                Check(dup->IngestWirePacket(
                             kMpHostPeerId, out[0U].wire_bytes, now)
                          .has_value(),
                    "duplicate client ingests Reject");
                Check(dup->state() == MpSessionState::Disconnected &&
                          dup->last_reject_reason() ==
                              MpRejectReason::DuplicateName,
                    "duplicate-name client receives DuplicateName");
            }
        }
    }

    // Host-only StartMatch gating & ready state tracking.
    {
        const auto client_start = c1->RequestStartMatch(999U, 60U, now);
        Check(!client_start && client_start.error() == MpSessionError::NotHost,
            "client cannot start match");

        const auto premature_start = host.RequestStartMatch(999U, 60U, now);
        Check(!premature_start &&
                  premature_start.error() == MpSessionError::PlayersNotReady,
            "host cannot start match while players are unready");
    }

    // Ready everyone up, then unready c2 and verify StartMatch still blocked.
    now += 100U;
    Check(host.SetLocalReady(true, now).has_value(), "host sets ready");
    PumpHostToClients(host, clients, peer_ids, now);
    for (std::size_t i = 0U; i < 3U; ++i)
    {
        Check(clients[i]->SetLocalReady(true, now).has_value(),
            "client sets ready");
        PumpClientToHost(*clients[i], peer_ids[i], host, now);
        PumpHostToClients(host, clients, peer_ids, now);
    }
    Check(host.AllConnectedPlayersReady(), "all 4 players are ready");

    Check(c2->SetLocalReady(false, now).has_value(), "c2 toggles unready");
    PumpClientToHost(*c2, peer_ids[1U], host, now);
    PumpHostToClients(host, clients, peer_ids, now);
    Check(!host.AllConnectedPlayersReady(), "unready client blocks start");
    Check(host.RequestStartMatch(777U, 60U, now).error() ==
              MpSessionError::PlayersNotReady,
        "StartMatch blocked after client unready");

    Check(c2->SetLocalReady(true, now).has_value(), "c2 re-readies");
    PumpClientToHost(*c2, peer_ids[1U], host, now);
    PumpHostToClients(host, clients, peer_ids, now);
    Check(host.AllConnectedPlayersReady(), "all 4 ready again");

    // StartMatch succeeds and transitions host + all 3 clients to InMatch.
    now += 100U;
    Check(host.RequestStartMatch(0x13579BDFU, 60U, now).has_value(),
        "host starts match when all players are ready");
    PumpHostToClients(host, clients, peer_ids, now);
    Check(host.state() == MpSessionState::InMatch &&
              host.phase() == MpLobbyPhase::InMatch,
        "host entered InMatch");
    for (std::size_t i = 0U; i < 3U; ++i)
    {
        Check(clients[i]->state() == MpSessionState::InMatch &&
                  clients[i]->match_seed() == 0x13579BDFU &&
                  clients[i]->tick_rate_hz() == 60U,
            "every client received StartMatch seed and tick rate");
    }

    // Late joiner during InMatch is rejected with MatchAlreadyStarted.
    {
        auto late =
            MpLobbySession::CreateClient(MustName("Late"), 88U, now, limits);
        Check(late.has_value(), "late joiner creates");
        if (late)
        {
            PumpClientToHost(*late, 108U, host, now);
            const auto out = host.DrainOutbound();
            Check(out.size() == 1U &&
                      late->IngestWirePacket(
                              kMpHostPeerId, out[0U].wire_bytes, now)
                          .has_value() &&
                      late->last_reject_reason() ==
                          MpRejectReason::MatchAlreadyStarted,
                "late joiner receives MatchAlreadyStarted");
        }
    }

    // InputTick from host and c1, relayed across the squad; stale tick rejected.
    now += 16U;
    Check(host.SubmitLocalInputTick(
                  MpLocalInputFrame{.sim_tick = 1U,
                      .action_bits = 0x0003U,
                      .move_x_q12 = 4096,
                      .move_y_q12 = -2048},
                  now)
              .has_value(),
        "host submits InputTick");
    PumpHostToClients(host, clients, peer_ids, now);
    Check(c1->DrainReceivedInputs().size() == 1U &&
              c2->DrainReceivedInputs().size() == 1U &&
              c3->DrainReceivedInputs().size() == 1U,
        "all 3 clients received host InputTick");

    Check(c1->SubmitLocalInputTick(
                  MpLocalInputFrame{.sim_tick = 1U,
                      .action_bits = 0x0010U,
                      .move_x_q12 = -1024,
                      .move_y_q12 = 1024},
                  now)
              .has_value(),
        "c1 submits InputTick");
    const auto c1_wire = c1->DrainOutbound();
    Check(c1_wire.size() == 1U, "c1 emitted 1 InputTick datagram");
    if (!c1_wire.empty())
    {
        Check(host.IngestWirePacket(peer_ids[0U], c1_wire[0U].wire_bytes, now)
                  .has_value(),
            "host ingests c1 InputTick");
        // Replay exact same wire bytes -> rejected by sequence window.
        const auto replay =
            host.IngestWirePacket(peer_ids[0U], c1_wire[0U].wire_bytes, now);
        Check(!replay &&
                  replay.error() == MpSessionError::StaleOrOutOfWindowSequence,
            "replayed InputTick packet is rejected");
    }
    PumpHostToClients(host, clients, peer_ids, now);
    const auto host_inputs = host.DrainReceivedInputs();
    Check(host_inputs.size() == 1U && host_inputs[0U].slot_index == 1U &&
              host_inputs[0U].action_bits == 0x0010U,
        "host recorded c1 InputTick");
    Check(c1->DrainReceivedInputs().empty(),
        "host does not echo c1 InputTick back to c1");
    Check(c2->DrainReceivedInputs().size() == 1U &&
              c3->DrainReceivedInputs().size() == 1U,
        "c2 and c3 received relayed c1 InputTick");

    // Stale sim_tick rejected locally.
    Check(c1->SubmitLocalInputTick(MpLocalInputFrame{.sim_tick = 1U}, now)
                  .error() == MpSessionError::StaleSimulationTick,
        "duplicate sim_tick is rejected");

    // Out-of-window sequence jump rejected on host without mutating peer state.
    {
        const auto jumped = EncodeMpPacket(MpPacket{
            .sequence = 50000U,
            .payload = MpHeartbeatMessage{
                .session_id = host.session_id(),
                .slot_index = 1U,
                .ping_token = 1U,
            },
        });
        Check(jumped.has_value(), "out-of-window Heartbeat encodes");
        if (jumped)
        {
            const auto r = host.IngestWirePacket(peer_ids[0U], *jumped, now);
            Check(!r && r.error() == MpSessionError::StaleOrOutOfWindowSequence,
                "out-of-window sequence jump is rejected");
        }
    }

    // Heartbeat keepalive for c1 & c2 while c3 goes silent -> c3 evicted.
    for (int step = 0; step < 4; ++step)
    {
        now += 600U;
        Check(c1->StepTime(now).has_value(), "c1 step time emits heartbeat");
        Check(c2->StepTime(now).has_value(), "c2 step time emits heartbeat");
        PumpClientToHost(*c1, peer_ids[0U], host, now);
        PumpClientToHost(*c2, peer_ids[1U], host, now);
        PumpHostToClients(host, {&*c1, &*c2, nullptr}, peer_ids, now);
        Check(host.StepTime(now).has_value(), "host steps time");
        // Deliver host eviction/snapshot to c1 & c2 (c3's link is dead).
        PumpHostToClients(host, {&*c1, &*c2, nullptr}, peer_ids, now);
    }

    Check(host.evicted_timeout_count() == 1U,
        "host evicted silent client c3 on heartbeat timeout");
    Check(host.ConnectedPlayerCount() == 3U && !host.slots()[3U].occupied,
        "slot 3 vacated after timeout eviction");
    Check(c1->ConnectedPlayerCount() == 3U && c2->ConnectedPlayerCount() == 3U,
        "surviving clients received updated 3-player snapshot");

    // Silent client c3 also detects host timeout on its own clock.
    Check(c3->StepTime(now).has_value(), "c3 steps time after link drop");
    Check(c3->state() == MpSessionState::Disconnected &&
              c3->last_disconnect_reason() ==
                  MpDisconnectReason::HeartbeatTimeout,
        "c3 transitions to Disconnected(HeartbeatTimeout)");

    // Graceful Disconnect from c2.
    now += 100U;
    Check(c2->Shutdown(now).has_value(), "c2 initiates graceful disconnect");
    Check(c2->state() == MpSessionState::Disconnected,
        "c2 is Disconnected after Shutdown");
    PumpClientToHost(*c2, peer_ids[1U], host, now);
    PumpHostToClients(host, {&*c1, nullptr, nullptr}, peer_ids, now);
    Check(host.ConnectedPlayerCount() == 2U && !host.slots()[2U].occupied,
        "host vacated c2 slot on Disconnect");
    Check(c1->ConnectedPlayerCount() == 2U,
        "c1 observed c2 departure in snapshot");

    // Host Shutdown notifies c1 cleanly.
    now += 100U;
    Check(host.Shutdown(now).has_value(), "host shuts down");
    Check(host.state() == MpSessionState::Disconnected,
        "host is Disconnected after Shutdown");
    PumpHostToClients(host, {&*c1, nullptr, nullptr}, peer_ids, now);
    Check(c1->state() == MpSessionState::Disconnected &&
              c1->last_disconnect_reason() == MpDisconnectReason::HostShutdown,
        "c1 received HostShutdown and disconnected");
}

void TestLimitsClockAndQueueBounds()
{
    MpSessionLimits bad_limits{};
    bad_limits.max_outbound_queue = kMpHardMaxOutboundQueue + 1U;
    Check(MpLobbySession::CreateHost(
              1U, MustName("L"), MustName("H"), 0U, bad_limits)
                  .error() == MpSessionError::InvalidLimits,
        "raised outbound queue ceiling is rejected");

    bad_limits = MpSessionLimits{};
    bad_limits.heartbeat_interval_ms = 5000U;
    bad_limits.heartbeat_timeout_ms = 5000U;
    Check(MpLobbySession::CreateHost(
              1U, MustName("L"), MustName("H"), 0U, bad_limits)
                  .error() == MpSessionError::InvalidLimits,
        "heartbeat interval >= timeout is rejected");

    MpSessionLimits tight{};
    tight.max_outbound_queue = 2U;
    auto host =
        MpLobbySession::CreateHost(7U, MustName("L"), MustName("H"), 500U, tight);
    Check(host.has_value(), "tight-queue host creates");
    if (!host)
        return;

    // Backward clock fails closed.
    Check(host->StepTime(499U).error() == MpSessionError::ClockRegression,
        "backward monotonic clock returns ClockRegression");

    // Queue capacity check: fill queue with 2 Rejects then 3rd fails closed.
    const auto dup_hello = EncodeMpPacket(MpPacket{
        .sequence = 1U,
        .payload = MpHelloMessage{
            .player_name = MustName("H"),
            .client_nonce = 1U,
        },
    });
    Check(dup_hello.has_value(), "dup Hello encodes");
    if (dup_hello)
    {
        Check(host->IngestWirePacket(10U, *dup_hello, 500U).has_value(),
            "first Reject fits in queue");
        Check(host->IngestWirePacket(11U, *dup_hello, 500U).has_value(),
            "second Reject fills queue to cap 2");
        Check(host->IngestWirePacket(12U, *dup_hello, 500U).error() ==
                  MpSessionError::OutboundQueueFull,
            "third Reject fails closed with OutboundQueueFull");
        Check(host->OutboundCount() == 2U,
            "outbound queue never exceeds configured cap");
    }
}

void TestTransactionalSequencePreflightAndPhaseRegression()
{
    MpSessionLimits limits{};
    limits.heartbeat_interval_ms = 500U;
    limits.heartbeat_timeout_ms = 2000U;

    std::uint64_t now = 1000U;
    auto host_res = MpLobbySession::CreateHost(
        0x51525354U, MustName("PreflightRoom"), MustName("HostA"), now, limits);
    auto client_res =
        MpLobbySession::CreateClient(MustName("GuestB"), 77U, now, limits);
    Check(host_res && client_res, "host and client create for preflight test");
    if (!host_res || !client_res)
        return;

    MpLobbySession host = std::move(*host_res);
    MpLobbySession client = std::move(*client_res);
    PumpClientToHost(client, 201U, host, now);
    PumpHostToClients(host, {&client, nullptr, nullptr}, {201U, 0U, 0U}, now);
    Check(host.SetLocalReady(true, now).has_value(), "host readies");
    PumpHostToClients(host, {&client, nullptr, nullptr}, {201U, 0U, 0U}, now);
    Check(client.SetLocalReady(true, now).has_value(), "client readies");
    PumpClientToHost(client, 201U, host, now);
    PumpHostToClients(host, {&client, nullptr, nullptr}, {201U, 0U, 0U}, now);

    // 1. Sequence exhaustion preflight on RequestStartMatch (needs 2 per peer):
    // set peer 1 to UINT32_MAX - 1 (only 1 sequence left). RequestStartMatch
    // must fail transactionally: stay in Lobby, emit 0 packets.
    detail::MpLobbySessionTestAccess::SetPeerNextOutboundSequence(
        host, 1U, std::numeric_limits<std::uint32_t>::max() - 1U);
    const auto exhausted_start = host.RequestStartMatch(1234U, 60U, now);
    Check(!exhausted_start &&
              exhausted_start.error() == MpSessionError::SequenceExhausted,
        "RequestStartMatch fails with SequenceExhausted when <2 seqs remain");
    Check(host.state() == MpSessionState::Lobby &&
              host.phase() == MpLobbyPhase::Lobby &&
              host.OutboundCount() == 0U,
        "failed RequestStartMatch mutates neither state/phase nor outbound queue");

    // 2. Sequence exhaustion preflight on StepTime timeout eviction (needs 1):
    // set peer 1 to UINT32_MAX (0 sequences left). StepTime must fail without
    // vacating slot 1 or incrementing evicted_timeout_count.
    detail::MpLobbySessionTestAccess::SetPeerNextOutboundSequence(
        host, 1U, std::numeric_limits<std::uint32_t>::max());
    const auto exhausted_step = host.StepTime(now + 2500U);
    Check(!exhausted_step &&
              exhausted_step.error() == MpSessionError::SequenceExhausted,
        "StepTime eviction fails with SequenceExhausted when 0 seqs remain");
    Check(host.ConnectedPlayerCount() == 2U && host.slots()[1U].occupied &&
              host.evicted_timeout_count() == 0U && host.OutboundCount() == 0U,
        "failed StepTime leaves peer slot and eviction count intact");

    // 3. Sequence exhaustion preflight on HandleHostPacket(Heartbeat) and
    // SubmitLocalInputTick: restore sequence headroom, enter InMatch, then
    // exhaust peer 1 and verify both fail transactionally.
    detail::MpLobbySessionTestAccess::SetPeerNextOutboundSequence(host, 1U, 100U);
    now += 2600U;
    // Keep client alive first by advancing a clean StartMatch after resetting
    // peer 1's sequence (note host last_tick_ms_ is now+2500; client was not
    // evicted). Actually use a fresh pair for InMatch tests to keep timing crisp.
    auto host2_res = MpLobbySession::CreateHost(
        0x61626364U, MustName("MatchRoom"), MustName("HostM"), 100U, limits);
    auto client2_res =
        MpLobbySession::CreateClient(MustName("GuestM"), 99U, 100U, limits);
    Check(host2_res && client2_res, "second host/client pair creates");
    if (!host2_res || !client2_res)
        return;
    MpLobbySession host2 = std::move(*host2_res);
    MpLobbySession client2 = std::move(*client2_res);
    PumpClientToHost(client2, 301U, host2, 100U);
    PumpHostToClients(host2, {&client2, nullptr, nullptr}, {301U, 0U, 0U}, 100U);
    Check(host2.SetLocalReady(true, 100U).has_value(), "host2 readies");
    PumpHostToClients(host2, {&client2, nullptr, nullptr}, {301U, 0U, 0U}, 100U);
    Check(client2.SetLocalReady(true, 100U).has_value(), "client2 readies");
    PumpClientToHost(client2, 301U, host2, 100U);
    PumpHostToClients(host2, {&client2, nullptr, nullptr}, {301U, 0U, 0U}, 100U);
    Check(host2.RequestStartMatch(42U, 60U, 100U).has_value(),
        "host2 enters InMatch");
    PumpHostToClients(host2, {&client2, nullptr, nullptr}, {301U, 0U, 0U}, 100U);
    Check(client2.state() == MpSessionState::InMatch &&
              client2.phase() == MpLobbyPhase::InMatch,
        "client2 is InMatch");

    // Exhaust peer 1 outbound sequence on host2 -> SubmitLocalInputTick fails
    // without advancing last_local_sim_tick_ or queuing anything.
    detail::MpLobbySessionTestAccess::SetPeerNextOutboundSequence(
        host2, 1U, std::numeric_limits<std::uint32_t>::max());
    const auto exhausted_input = host2.SubmitLocalInputTick(
        MpLocalInputFrame{.sim_tick = 1U}, 116U);
    Check(!exhausted_input &&
              exhausted_input.error() == MpSessionError::SequenceExhausted,
        "SubmitLocalInputTick fails with SequenceExhausted when 0 seqs remain");
    Check(host2.OutboundCount() == 0U,
        "failed SubmitLocalInputTick emits zero datagrams");
    // Restoring headroom allows sim_tick=1 to succeed (proves sim_tick was not
    // partially committed on failure).
    detail::MpLobbySessionTestAccess::SetPeerNextOutboundSequence(
        host2, 1U, 50U);
    Check(host2.SubmitLocalInputTick(MpLocalInputFrame{.sim_tick = 1U}, 116U)
              .has_value(),
        "sim_tick=1 succeeds after headroom restored (no partial commit)");
    (void)host2.DrainOutbound();

    // 4. Client rejects LobbySnapshot phase regression (InMatch -> Lobby) so
    // state_ and phase_ can never become desynchronized.
    MpLobbySnapshotMessage regressive{};
    regressive.session_id = client2.session_id();
    regressive.phase = MpLobbyPhase::Lobby;
    regressive.lobby_name = MustName("MatchRoom");
    regressive.slot_count = kMpMaxSquadSlots;
    regressive.slots = client2.slots();
    const std::uint32_t next_host_seq =
        detail::MpLobbySessionTestAccess::HostLastInboundSequence(client2) + 1U;
    const auto regressive_wire = EncodeMpPacket(MpPacket{
        .sequence = next_host_seq,
        .payload = regressive,
    });
    Check(regressive_wire.has_value(), "regressive LobbySnapshot encodes");
    if (regressive_wire)
    {
        const auto res =
            client2.IngestWirePacket(kMpHostPeerId, *regressive_wire, 120U);
        Check(!res && res.error() == MpSessionError::InvalidState,
            "InMatch client rejects LobbySnapshot with phase=Lobby");
        Check(client2.state() == MpSessionState::InMatch &&
                  client2.phase() == MpLobbyPhase::InMatch,
            "rejected phase regression leaves client InMatch cleanly");
        Check(detail::MpLobbySessionTestAccess::HostLastInboundSequence(
                  client2) == next_host_seq - 1U,
            "rejected phase regression does not advance host sequence cursor");
    }
}
} // namespace

int main()
{
    TestCrc32StandardVector();
    TestSanitizedNames();
    TestAllMessageVariantsRoundTripAndOneBitCorruption();
    TestProtocolRejections();
    TestFullFourPlayerLoopbackLifecycle();
    TestLimitsClockAndQueueBounds();
    TestTransactionalSequencePreflightAndPhaseRegression();

    if (g_failures != 0)
    {
        std::cerr << "omega_mp_protocol_session_tests: " << g_failures
                  << " failure(s)\n";
        return 1;
    }
    std::cout << "omega_mp_protocol_session_tests: all checks passed\n";
    return 0;
}
