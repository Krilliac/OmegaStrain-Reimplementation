#include "omega/multiplayer_net/mp_session_runner.h"

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

namespace
{
using namespace omega::multiplayer;
using namespace omega::multiplayer_net;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool NearlyEqual(
    const float a, const float b, const float eps = 1.0e-3F) noexcept
{
    return std::abs(a - b) <= eps;
}

[[nodiscard]] SandboxActorPoseFrame MakePose(
    const std::uint8_t slot,
    const std::uint32_t tick,
    const float x,
    const float y,
    const float z,
    const float yaw,
    const float hp = 100.0F,
    const std::uint8_t flags = kSandboxPoseFlagMoving,
    const std::uint32_t obj_mask = 0x01U)
{
    return SandboxActorPoseFrame{
        .peer_slot = slot,
        .tick = tick,
        .pos = {x, y, z},
        .yaw_radians = yaw,
        .anim_phase = static_cast<float>(tick % 10U) * 0.1F,
        .hp = hp,
        .flags = flags,
        .objective_mask = obj_mask,
    };
}

void WriteU32LE(
    std::vector<std::byte>& bytes,
    const std::size_t offset,
    const std::uint32_t value)
{
    bytes[offset + 0U] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::byte>((value >> 24U) & 0xFFU);
}

void RecomputePoseCrc(std::vector<std::byte>& wire)
{
    std::vector<std::byte> hashed;
    hashed.reserve(wire.size() - 4U);
    hashed.insert(hashed.end(), wire.begin(), wire.begin() + 16);
    hashed.insert(
        hashed.end(),
        wire.begin() + static_cast<std::ptrdiff_t>(kMpPoseHeaderBytes),
        wire.end());
    WriteU32LE(wire, 16U, ComputeMpCrc32(hashed));
}

[[nodiscard]] MpLobbySnapshotMessage MakeLobbySnapshot(
    const std::uint32_t session_id,
    const MpLobbyPhase phase,
    const std::string_view lobby_name_sv,
    const std::array<std::string_view, kMpMaxSquadSlots>& slot_names)
{
    MpLobbySnapshotMessage snap{};
    snap.session_id = session_id;
    snap.phase = phase;
    snap.lobby_name = *MpSanitizedName::From(lobby_name_sv);
    snap.slot_count = kMpMaxSquadSlots;
    for (std::uint8_t i = 0U; i < kMpMaxSquadSlots; ++i)
    {
        snap.slots[i].slot_index = i;
        if (!slot_names[i].empty())
        {
            snap.slots[i].occupied = true;
            snap.slots[i].ready = true;
            snap.slots[i].is_host = (i == 0U);
            snap.slots[i].player_name = *MpSanitizedName::From(slot_names[i]);
        }
    }
    return snap;
}
} // namespace

int main()
{
    // 1. Fail-closed validation before starting.
    {
        MpSessionRunner idle;
        Check(!idle.IsRunning(), "runner starts stopped");
        const auto pose = MakePose(0U, 1U, 0.0F, 0.0F, 0.0F, 0.0F);
        Check(idle.Step(0.016, pose).error() == MpSessionRunnerError::NotRunning,
              "Step fails closed when not running");

        MpSessionRunnerHostConfig bad_host{};
        bad_host.session_id = 0U;
        Check(idle.StartHost(bad_host, 0U).error() == MpSessionRunnerError::InvalidConfig,
              "StartHost rejects session_id == 0");

        MpSessionRunnerClientConfig bad_client{};
        bad_client.host_endpoint = MpIpv4Endpoint::Loopback(0U); // port 0 invalid send target
        Check(idle.StartClient(bad_client, 0U).error() == MpSessionRunnerError::InvalidConfig,
              "StartClient rejects port 0 host endpoint");

        MpSessionRunnerClientConfig bad_retry_interval{};
        bad_retry_interval.host_endpoint = MpIpv4Endpoint::Loopback(45001U);
        bad_retry_interval.hello_retry_interval_ms = 0U;
        Check(idle.StartClient(bad_retry_interval, 0U).error() ==
                  MpSessionRunnerError::InvalidConfig,
              "StartClient rejects hello_retry_interval_ms == 0");

        bad_retry_interval.hello_retry_interval_ms =
            kMpSessionRunnerMinHelloRetryIntervalMs - 1U;
        Check(idle.StartClient(bad_retry_interval, 0U).error() ==
                  MpSessionRunnerError::InvalidConfig,
              "StartClient rejects hello_retry_interval_ms below minimum");

        bad_retry_interval.hello_retry_interval_ms =
            kMpSessionRunnerMaxHelloRetryIntervalMs + 1U;
        Check(idle.StartClient(bad_retry_interval, 0U).error() ==
                  MpSessionRunnerError::InvalidConfig,
              "StartClient rejects hello_retry_interval_ms above maximum");

        MpSessionRunnerClientConfig bad_retry_attempts{};
        bad_retry_attempts.host_endpoint = MpIpv4Endpoint::Loopback(45001U);
        bad_retry_attempts.hello_max_attempts = 0U;
        Check(idle.StartClient(bad_retry_attempts, 0U).error() ==
                  MpSessionRunnerError::InvalidConfig,
              "StartClient rejects hello_max_attempts == 0");

        bad_retry_attempts.hello_max_attempts = kMpSessionRunnerMaxHelloAttempts + 1U;
        Check(idle.StartClient(bad_retry_attempts, 0U).error() ==
                  MpSessionRunnerError::InvalidConfig,
              "StartClient rejects hello_max_attempts above maximum");
    }

    // 2. Live 1 Host + 2 Clients over real OS 127.0.0.1 UDP sockets.
    MpSessionRunner host;
    MpSessionRunner client1;
    MpSessionRunner client2;

    MpSessionRunnerHostConfig host_cfg{};
    host_cfg.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
    host_cfg.session_id = 4242U;
    host_cfg.lobby_name = "CoopSandbox";
    host_cfg.host_player_name = "Leader";
    host_cfg.match_seed = 9001U;
    host_cfg.tick_rate_hz = 60U;
    host_cfg.auto_start_when_ready = true;
    host_cfg.min_players_to_auto_start = 3U;
    host_cfg.interpolation_delay_ms = 25U;

    const auto host_started = host.StartHost(host_cfg, 100U);
    Check(host_started.has_value() && host.IsRunning() && host.bound_endpoint().port != 0U,
          "Host binds real OS ephemeral 127.0.0.1 UDP port");
    if (!host_started)
        return 1;

    // Double start fails closed.
    Check(host.StartHost(host_cfg, 100U).error() == MpSessionRunnerError::AlreadyRunning,
          "StartHost rejects double start");

    MpSessionRunnerClientConfig c1_cfg{};
    c1_cfg.host_endpoint = host.bound_endpoint();
    c1_cfg.player_name = "Alpha";
    c1_cfg.client_nonce = 101U;
    c1_cfg.auto_ready = true;
    c1_cfg.interpolation_delay_ms = 25U;

    MpSessionRunnerClientConfig c2_cfg{};
    c2_cfg.host_endpoint = host.bound_endpoint();
    c2_cfg.player_name = "Bravo";
    c2_cfg.client_nonce = 202U;
    c2_cfg.auto_ready = true;
    c2_cfg.interpolation_delay_ms = 25U;

    Check(client1.StartClient(c1_cfg, 100U).has_value(), "Client 1 starts on 127.0.0.1 UDP");
    Check(client2.StartClient(c2_cfg, 100U).has_value(), "Client 2 starts on 127.0.0.1 UDP");

    // Step dt / invalid local pose rejections while running.
    {
        const auto ok_pose = MakePose(0U, 1U, 0.0F, 0.0F, 0.0F, 0.0F);
        Check(host.Step(-0.1, ok_pose).error() == MpSessionRunnerError::InvalidDeltaTime &&
                  host.Step(std::numeric_limits<double>::quiet_NaN(), ok_pose).error() ==
                      MpSessionRunnerError::InvalidDeltaTime &&
                  host.Step(100.0, ok_pose).error() == MpSessionRunnerError::InvalidDeltaTime,
              "Step rejects negative, NaN, and oversized dt_seconds");

        const auto nan_pose = MakePose(
            0U, 1U, std::numeric_limits<float>::quiet_NaN(), 0.0F, 0.0F, 0.0F);
        const std::uint64_t time_before_bad_step = host.current_time_ms();
        Check(host.Step(0.0006, nan_pose).error() == MpSessionRunnerError::InvalidLocalPose,
              "Step rejects non-finite local pose");
        Check(host.Step(0.0005, ok_pose).has_value() &&
                  host.current_time_ms() == time_before_bad_step,
              "rejected InvalidLocalPose does not leak fractional ms into sub_ms_remainder_");
    }

    // Pump handshake + auto-ready + auto-start until all 3 nodes enter InMatch.
    std::uint32_t tick = 1U;
    bool all_in_match = false;
    for (int round = 0; round < 40; ++round)
    {
        const auto h_pose = MakePose(0U, tick, 0.0F, 0.0F, 0.0F, 0.25F);
        const auto c1_pose = MakePose(1U, tick, 5.0F, 0.0F, 0.0F, 1.0F);
        const auto c2_pose = MakePose(2U, tick, -5.0F, 0.0F, 0.0F, -1.0F);
        Check(host.Step(0.02, h_pose).has_value(), "host Step succeeds during handshake");
        Check(client1.Step(0.02, c1_pose).has_value(), "client1 Step succeeds during handshake");
        Check(client2.Step(0.02, c2_pose).has_value(), "client2 Step succeeds during handshake");
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
        if (host.ViewModel().state == MpSessionState::InMatch &&
            client1.ViewModel().state == MpSessionState::InMatch &&
            client2.ViewModel().state == MpSessionState::InMatch &&
            host.ViewModel().connected_count == 3U)
        {
            all_in_match = true;
            break;
        }
    }
    Check(all_in_match, "Host + 2 Clients complete UDP handshake and enter InMatch");

    // 3. Exchange live actor poses across multiple ticks (with yaw crossing +-pi).
    for (std::uint32_t step = 0U; step < 12U; ++step)
    {
        ++tick;
        const float f = static_cast<float>(step);
        const auto h_pose = MakePose(
            0U, tick, f * 1.0F, 2.0F, 0.5F, 0.5F, 100.0F, kSandboxPoseFlagMoving, 0x01U);
        const auto c1_pose = MakePose(
            client1.ViewModel().local_slot, tick, 10.0F + f, -3.0F, 1.0F,
            (step % 2U == 0U) ? 3.0F : -3.0F, 85.0F,
            kSandboxPoseFlagMoving | kSandboxPoseFlagFiring, 0x03U);
        const auto c2_pose = MakePose(
            client2.ViewModel().local_slot, tick, -10.0F - f, 4.0F, 2.0F, -1.5F, 70.0F,
            kSandboxPoseFlagCrouching, 0x07U);

        Check(client1.Step(0.025, c1_pose).has_value(), "client1 pose Step succeeds");
        Check(client2.Step(0.025, c2_pose).has_value(), "client2 pose Step succeeds");
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
        Check(host.Step(0.025, h_pose).has_value(), "host relay Step succeeds");
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
    }
    // One extra receive pump so clients ingest the final host relay batch,
    // followed by one host drain so no legitimate client pose is still queued
    // before the adversarial UDP injection test below.
    {
        const auto c1_final = MakePose(
            client1.ViewModel().local_slot, tick + 1U, 22.0F, -3.0F, 1.0F, -3.0F, 85.0F,
            kSandboxPoseFlagMoving | kSandboxPoseFlagFiring, 0x03U);
        const auto c2_final = MakePose(
            client2.ViewModel().local_slot, tick + 1U, -22.0F, 4.0F, 2.0F, -1.5F, 70.0F,
            kSandboxPoseFlagCrouching, 0x07U);
        Check(client1.Step(0.025, c1_final).has_value(), "client1 final receive Step succeeds");
        Check(client2.Step(0.025, c2_final).has_value(), "client2 final receive Step succeeds");
        std::this_thread::sleep_for(std::chrono::milliseconds{3});
        Check(host.Step(0.025, MakePose(0U, tick + 1U, 12.0F, 2.0F, 0.5F, 0.5F)).has_value(),
              "host drains final client poses cleanly");
    }

    const auto host_remotes = host.RemotePeerSnapshots();
    const auto c1_remotes = client1.RemotePeerSnapshots();
    const auto c2_remotes = client2.RemotePeerSnapshots();
    Check(host_remotes.size() == 2U, "Host observes both remote clients");
    Check(c1_remotes.size() == 2U, "Client 1 observes Host and Client 2");
    Check(c2_remotes.size() == 2U, "Client 2 observes Host and Client 1");

    const std::uint8_t c1_slot = client1.ViewModel().local_slot;
    const std::uint8_t c2_slot = client2.ViewModel().local_slot;
    const auto host_sees_c1 = host.FindRemotePeerSnapshot(c1_slot);
    const auto host_sees_c2 = host.FindRemotePeerSnapshot(c2_slot);
    Check(host_sees_c1.has_value() && host_sees_c1->has_pose &&
              host_sees_c1->pose_frames_received >= 4U &&
              host_sees_c1->latest_pose.pos[0U] >= 15.0F &&
              NearlyEqual(host_sees_c1->latest_pose.hp, 85.0F) &&
              host_sees_c1->latest_pose.objective_mask == 0x03U &&
              std::isfinite(host_sees_c1->interpolated_pose.pos[0U]),
          "Host received and interpolated Client 1 poses accurately");
    Check(host_sees_c2.has_value() && host_sees_c2->has_pose &&
              host_sees_c2->pose_frames_received >= 4U &&
              host_sees_c2->latest_pose.pos[0U] <= -15.0F &&
              NearlyEqual(host_sees_c2->latest_pose.hp, 70.0F) &&
              host_sees_c2->latest_pose.objective_mask == 0x07U,
          "Host received Client 2 poses accurately");

    const auto c1_sees_host = client1.FindRemotePeerSnapshot(0U);
    const auto c1_sees_c2 = client1.FindRemotePeerSnapshot(c2_slot);
    Check(c1_sees_host.has_value() && c1_sees_host->has_pose &&
              c1_sees_host->latest_pose.pos[0U] >= 5.0F &&
              NearlyEqual(c1_sees_host->latest_pose.pos[1U], 2.0F),
          "Client 1 received Host poses via UDP");
    Check(c1_sees_c2.has_value() && c1_sees_c2->has_pose &&
              c1_sees_c2->latest_pose.pos[0U] <= -15.0F &&
              NearlyEqual(c1_sees_c2->latest_pose.hp, 70.0F),
          "Client 1 received Client 2 poses relayed through Host");

    // 4. Adversarial raw UDP injection (garbage, corrupted CRC, unauthenticated spoof, NaN).
    {
        auto rogue = MpUdpTransport::Bind(
            MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
        Check(rogue.has_value(), "rogue UDP socket binds for negative tests");
        if (rogue)
        {
            const std::uint64_t rejected_before = host.Stats().pose_packets_rejected;
            const std::uint64_t unknown_before = host.Stats().unknown_packets_dropped;
            const auto c1_pose_before = host.FindRemotePeerSnapshot(c1_slot)->latest_pose;

            // (a) Random garbage datagram -> unknown_packets_dropped.
            const std::array<std::byte, 12U> garbage{
                std::byte{'B'}, std::byte{'A'}, std::byte{'D'}, std::byte{'!'},
                std::byte{1U}, std::byte{2U}, std::byte{3U}, std::byte{4U},
                std::byte{5U}, std::byte{6U}, std::byte{7U}, std::byte{8U},
            };
            Check(rogue->SendTo(host.bound_endpoint(), garbage).has_value(),
                  "rogue sends garbage datagram");

            // (b) Unauthenticated spoofed valid-CRC OOPOSE01 targeting Client 1's slot.
            const auto spoof_wire = EncodeSandboxActorPosePacket(
                4242U, MakePose(c1_slot, tick + 500U, 9999.0F, 9999.0F, 0.0F, 0.0F));
            Check(spoof_wire.has_value() &&
                      rogue->SendTo(host.bound_endpoint(), *spoof_wire).has_value(),
                  "rogue sends spoofed OOPOSE01 datagram");

            // (c) 1-bit corrupted OOPOSE01 datagram.
            auto bad_crc = *spoof_wire;
            bad_crc.back() ^= std::byte{0x01U};
            Check(rogue->SendTo(host.bound_endpoint(), bad_crc).has_value(),
                  "rogue sends 1-bit corrupted OOPOSE01 datagram");

            // (d) Wire-NaN valid-CRC OOPOSE01 datagram.
            auto wire_nan = *spoof_wire;
            WriteU32LE(
                wire_nan, kMpPoseHeaderBytes + 8U,
                std::bit_cast<std::uint32_t>(std::numeric_limits<float>::quiet_NaN()));
            RecomputePoseCrc(wire_nan);
            Check(rogue->SendTo(host.bound_endpoint(), wire_nan).has_value(),
                  "rogue sends wire-NaN OOPOSE01 datagram");

            std::this_thread::sleep_for(std::chrono::milliseconds{5});
            Check(host.Step(0.02, MakePose(0U, tick + 2U, 12.0F, 2.0F, 0.5F, 0.5F)).has_value(),
                  "host survives adversarial UDP blast cleanly");

            Check(host.Stats().unknown_packets_dropped >= unknown_before + 1U,
                  "host counted garbage datagram in unknown_packets_dropped");
            Check(host.Stats().pose_packets_rejected >= rejected_before + 3U,
                  "host rejected spoofed, corrupted, and wire-NaN pose packets");
            Check(host.FindRemotePeerSnapshot(c1_slot)->latest_pose == c1_pose_before,
                  "adversarial UDP packets did not corrupt Client 1's live pose");
        }
    }

    // 5. Graceful disconnect cleanup: Client 2 stops -> removed from Host and Client 1.
    client2.Stop(client2.current_time_ms() + 10U);
    Check(!client2.IsRunning(), "Client 2 stops cleanly");

    bool disconnect_propagated = false;
    for (int round = 0; round < 20; ++round)
    {
        ++tick;
        Check(host.Step(0.025, MakePose(0U, tick, 15.0F, 2.0F, 0.5F, 0.5F)).has_value(),
              "host Step succeeds after Client 2 disconnect");
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
        Check(client1.Step(0.025, MakePose(c1_slot, tick, 30.0F, -3.0F, 1.0F, 0.0F)).has_value(),
              "client1 Step succeeds after Client 2 disconnect");
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
        if (host.RemotePeerSnapshots().size() == 1U &&
            client1.RemotePeerSnapshots().size() == 1U &&
            !host.FindRemotePeerSnapshot(c2_slot).has_value() &&
            !client1.FindRemotePeerSnapshot(c2_slot).has_value())
        {
            disconnect_propagated = true;
            break;
        }
    }
    Check(disconnect_propagated,
          "Client 2 disconnect cleans up remote pose snapshots on both Host and Client 1");
    Check(host.Stats().peers_disconnected_cleaned >= 1U &&
              client1.Stats().peers_disconnected_cleaned >= 1U,
          "disconnect cleanup counters incremented on Host and Client 1");

    client1.Stop(client1.current_time_ms() + 10U);
    host.Stop(host.current_time_ms() + 10U);
    Check(!client1.IsRunning() && !host.IsRunning(), "all runners stop cleanly");

    // 6. Authenticated cross-slot impersonation spoof test:
    //    Connected raw Client 2 (assigned slot 2) attempts to spoof Client 1's
    //    slot 1 pose, send a PoseBatch, and send a wire-NaN packet from its
    //    authenticated endpoint — exercising slot_to_peer_id_ end-to-end.
    {
        MpSessionRunner auth_host;
        MpSessionRunner auth_client1;

        MpSessionRunnerHostConfig hcfg{};
        hcfg.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
        hcfg.session_id = 7777U;
        hcfg.lobby_name = "AuthSpoofTest";
        hcfg.host_player_name = "AuthHost";
        hcfg.match_seed = 77U;
        hcfg.tick_rate_hz = 60U;
        hcfg.auto_start_when_ready = true;
        hcfg.min_players_to_auto_start = 3U;

        Check(auth_host.StartHost(hcfg, 100U).has_value(), "auth_host binds for spoof test");

        MpSessionRunnerClientConfig ac1_cfg{};
        ac1_cfg.host_endpoint = auth_host.bound_endpoint();
        ac1_cfg.player_name = "LegitOne";
        ac1_cfg.client_nonce = 501U;
        ac1_cfg.auto_ready = true;
        Check(auth_client1.StartClient(ac1_cfg, 100U).has_value(), "auth_client1 starts");

        auto raw_client2 = MpUdpTransport::Bind(
            MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
        Check(raw_client2.has_value(), "raw_client2 UDP socket binds");

        if (raw_client2)
        {
            const auto raw_name = MpSanitizedName::From("SpooferTwo");
            Check(raw_name.has_value(), "raw_client2 name valid");
            const auto hello_wire = EncodeMpPacket(MpPacket{
                .sequence = 1U,
                .payload = MpHelloMessage{.player_name = *raw_name, .client_nonce = 502U},
            });
            Check(hello_wire.has_value() &&
                      raw_client2->SendTo(auth_host.bound_endpoint(), *hello_wire).has_value(),
                  "raw_client2 sends OOMP0001 Hello");

            std::uint8_t raw_slot = 0U;
            bool raw_welcomed = false;
            bool raw_ready_sent = false;
            bool entered_match = false;
            for (int round = 0; round < 40; ++round)
            {
                Check(auth_host.Step(0.02, MakePose(0U, 1U, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                      "auth_host Step succeeds");
                Check(auth_client1.Step(0.02, MakePose(1U, 1U, 5.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                      "auth_client1 Step succeeds");
                std::this_thread::sleep_for(std::chrono::milliseconds{2});

                for (int r = 0; r < 8; ++r)
                {
                    auto dgram = raw_client2->TryReceive();
                    if (!dgram || !dgram->has_value())
                        break;
                    const auto pkt = DecodeMpPacket((*dgram)->bytes);
                    if (pkt)
                    {
                        if (const auto* w = std::get_if<MpWelcomeMessage>(&pkt->payload))
                        {
                            raw_slot = w->assigned_slot;
                            raw_welcomed = true;
                        }
                    }
                }
                if (raw_welcomed && !raw_ready_sent)
                {
                    const auto ready_wire = EncodeMpPacket(MpPacket{
                        .sequence = 2U,
                        .payload = MpSetReadyMessage{
                            .session_id = 7777U,
                            .slot_index = raw_slot,
                            .ready = true,
                        },
                    });
                    Check(ready_wire.has_value() &&
                              raw_client2->SendTo(auth_host.bound_endpoint(), *ready_wire).has_value(),
                          "raw_client2 sends SetReady");
                    raw_ready_sent = true;
                }
                if (auth_host.ViewModel().state == MpSessionState::InMatch &&
                    auth_client1.ViewModel().state == MpSessionState::InMatch)
                {
                    entered_match = true;
                    break;
                }
            }
            Check(raw_welcomed && entered_match,
                  "authenticated raw_client2 completed handshake and entered InMatch");

            const std::uint8_t legit_slot = auth_client1.ViewModel().local_slot;
            Check(legit_slot != raw_slot, "LegitOne and SpooferTwo occupy distinct slots");

            // LegitOne sends its real pose (tick 10, x = 5.0) and Host ingests it.
            Check(auth_client1.Step(0.02, MakePose(legit_slot, 10U, 5.0F, 1.0F, 0.0F, 0.0F)).has_value(),
                  "auth_client1 sends real pose");
            std::this_thread::sleep_for(std::chrono::milliseconds{3});
            Check(auth_host.Step(0.02, MakePose(0U, 10U, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "auth_host ingests legit pose");

            const auto legit_pose_before = auth_host.FindRemotePeerSnapshot(legit_slot);
            Check(legit_pose_before.has_value() && legit_pose_before->has_pose &&
                      NearlyEqual(legit_pose_before->latest_pose.pos[0U], 5.0F),
                  "auth_host recorded LegitOne pose before authenticated spoof test");

            const std::uint64_t rejected_before = auth_host.Stats().pose_packets_rejected;

            // (a) Authenticated raw_client2 sends a legitimate pose for its OWN slot -> ACCEPTED.
            const auto own_pose_wire = EncodeSandboxActorPosePacket(
                7777U, MakePose(raw_slot, 10U, -7.0F, 2.0F, 0.0F, 0.5F));
            Check(own_pose_wire.has_value() &&
                      raw_client2->SendTo(auth_host.bound_endpoint(), *own_pose_wire).has_value(),
                  "authenticated raw_client2 sends own-slot pose");

            // (b) Authenticated raw_client2 impersonates LegitOne's slot -> REJECTED by slot_to_peer_id_.
            const auto impersonate_wire = EncodeSandboxActorPosePacket(
                7777U, MakePose(legit_slot, 999U, 8888.0F, 8888.0F, 0.0F, 0.0F));
            Check(impersonate_wire.has_value() &&
                      raw_client2->SendTo(auth_host.bound_endpoint(), *impersonate_wire).has_value(),
                  "authenticated raw_client2 sends cross-slot impersonation pose");

            // (c) Authenticated raw_client2 sends a PoseBatch (clients may only send SinglePose) -> REJECTED.
            const std::array<SandboxActorPoseFrame, 1U> batch_frames{
                MakePose(raw_slot, 11U, -8.0F, 2.0F, 0.0F, 0.5F),
            };
            const auto batch_wire = EncodeSandboxActorPoseBatchPacket(7777U, batch_frames);
            Check(batch_wire.has_value() &&
                      raw_client2->SendTo(auth_host.bound_endpoint(), *batch_wire).has_value(),
                  "authenticated raw_client2 sends forbidden PoseBatch");

            // (d) Authenticated raw_client2 sends valid-CRC wire-NaN for its own slot -> REJECTED.
            auto auth_nan_wire = *own_pose_wire;
            WriteU32LE(
                auth_nan_wire, kMpPoseHeaderBytes + 8U,
                std::bit_cast<std::uint32_t>(std::numeric_limits<float>::quiet_NaN()));
            RecomputePoseCrc(auth_nan_wire);
            Check(raw_client2->SendTo(auth_host.bound_endpoint(), auth_nan_wire).has_value(),
                  "authenticated raw_client2 sends wire-NaN pose");

            std::this_thread::sleep_for(std::chrono::milliseconds{5});
            Check(auth_host.Step(0.02, MakePose(0U, 11U, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "auth_host processes authenticated spoof batch cleanly");

            const auto raw_snap = auth_host.FindRemotePeerSnapshot(raw_slot);
            const auto legit_after = auth_host.FindRemotePeerSnapshot(legit_slot);
            Check(raw_snap.has_value() && raw_snap->has_pose &&
                      NearlyEqual(raw_snap->latest_pose.pos[0U], -7.0F),
                  "auth_host accepted authenticated own-slot pose from raw_client2");
            Check(auth_host.Stats().pose_packets_rejected >= rejected_before + 3U,
                  "auth_host rejected cross-slot impersonation, client PoseBatch, and authenticated wire-NaN");
            Check(legit_after.has_value() && legit_pose_before.has_value() &&
                      legit_after->latest_pose == legit_pose_before->latest_pose,
                  "authenticated cross-slot impersonation did not modify LegitOne's pose");
        }

        auth_client1.Stop(auth_client1.current_time_ms() + 10U);
        auth_host.Stop(auth_host.current_time_ms() + 10U);
    }

    // 7. Client-before-Host startup resilience: Client starts FIRST against an
    //    unbound loopback port, steps 300ms (accumulating hello_retries_sent >= 2),
    //    then Host binds that port and starts SECOND -> automatic connection and
    //    live OOPOSE01 pose exchange with 0 rejected packets.
    {
        auto port_probe = MpUdpTransport::Bind(
            MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
        Check(port_probe.has_value() && port_probe->bound_endpoint().port != 0U,
              "probe socket acquires a free 127.0.0.1 ephemeral port");
        if (port_probe)
        {
            const MpIpv4Endpoint delayed_host_ep = port_probe->bound_endpoint();
            port_probe->Close();

            MpSessionRunner early_client;
            MpSessionRunnerClientConfig early_cfg{};
            early_cfg.host_endpoint = delayed_host_ep;
            early_cfg.player_name = "EarlyBird";
            early_cfg.client_nonce = 707U;
            early_cfg.auto_ready = true;
            early_cfg.hello_retry_interval_ms = 100U;
            early_cfg.hello_max_attempts = 50U;

            Check(early_client.StartClient(early_cfg, 100U).has_value(),
                  "early client starts before host binds UDP port");
            Check(early_client.ViewModel().state == MpSessionState::Connecting &&
                      early_client.Stats().hello_retries_sent == 0U,
                  "early client begins Connecting with 0 retries before stepping");

            // Step 300ms (15 x 20ms) while host port is still unbound.
            for (std::uint32_t i = 0U; i < 15U; ++i)
            {
                Check(early_client
                          .Step(0.02, MakePose(1U, i + 1U, 3.0F, 1.0F, 0.9F, 0.0F))
                          .has_value(),
                      "early client Step absorbs unbound host port cleanly");
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            }
            Check(early_client.ViewModel().state == MpSessionState::Connecting &&
                      early_client.Stats().hello_retries_sent >= 2U,
                  "early client accumulates >= 2 Hello retries over 300ms before host binds");

            // Now bind Host on that exact port and start SECOND.
            MpSessionRunner late_host;
            MpSessionRunnerHostConfig late_host_cfg{};
            late_host_cfg.bind_endpoint = delayed_host_ep;
            late_host_cfg.session_id = 8888U;
            late_host_cfg.lobby_name = "DelayedHost";
            late_host_cfg.host_player_name = "LateHost";
            late_host_cfg.match_seed = 88U;
            late_host_cfg.tick_rate_hz = 60U;
            late_host_cfg.auto_start_when_ready = true;
            late_host_cfg.min_players_to_auto_start = 2U;

            const auto late_host_started =
                late_host.StartHost(late_host_cfg, early_client.current_time_ms());
            Check(late_host_started.has_value(),
                  "late host binds previously unbound loopback port");
            if (late_host_started)
            {
                bool reconnected_in_match = false;
                std::uint32_t late_tick = 20U;
                for (int round = 0; round < 60; ++round)
                {
                    ++late_tick;
                    Check(early_client
                              .Step(0.02, MakePose(1U, late_tick, 4.0F, -2.0F, 0.9F, 0.5F))
                              .has_value(),
                          "early client Step succeeds while connecting to late host");
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    Check(late_host
                              .Step(0.02, MakePose(0U, late_tick, -1.0F, 3.0F, 0.9F, -0.5F))
                              .has_value(),
                          "late host Step succeeds during delayed handshake");
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});

                    if (late_host.ViewModel().state == MpSessionState::InMatch &&
                        early_client.ViewModel().state == MpSessionState::InMatch)
                    {
                        reconnected_in_match = true;
                        break;
                    }
                }
                Check(reconnected_in_match,
                      "early client automatically connects via Hello retry once host binds");

                const std::uint64_t retries_after_welcome =
                    early_client.Stats().hello_retries_sent;
                const std::uint8_t early_slot = early_client.ViewModel().local_slot;
                for (std::uint32_t s = 0U; s < 10U; ++s)
                {
                    ++late_tick;
                    const float fx = static_cast<float>(s);
                    Check(early_client
                              .Step(0.025,
                                  MakePose(early_slot, late_tick, 12.0F + fx, -4.0F, 0.9F, 1.2F))
                              .has_value(),
                          "early client transmits OOPOSE01 poses after delayed connect");
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    Check(late_host
                              .Step(0.025,
                                  MakePose(0U, late_tick, -6.0F - fx, 5.0F, 0.9F, -0.7F))
                              .has_value(),
                          "late host relays OOPOSE01 poses after delayed connect");
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                }
                Check(early_client
                          .Step(0.025,
                              MakePose(early_slot, late_tick + 1U, 22.0F, -4.0F, 0.9F, 1.2F))
                          .has_value(),
                      "early client ingests final host pose");

                const auto host_sees_early = late_host.FindRemotePeerSnapshot(early_slot);
                const auto early_sees_host = early_client.FindRemotePeerSnapshot(0U);
                Check(host_sees_early.has_value() && host_sees_early->has_pose &&
                          host_sees_early->latest_pose.pos[0U] >= 15.0F,
                      "late host received live OOPOSE01 poses from early client");
                Check(early_sees_host.has_value() && early_sees_host->has_pose &&
                          early_sees_host->latest_pose.pos[0U] <= -8.0F,
                      "early client received live OOPOSE01 poses from late host");
                Check(early_client.Stats().hello_retries_sent == retries_after_welcome,
                      "Hello retries stop immediately once Welcome arrives");
                Check(late_host.Stats().lobby_packets_rejected == 0U &&
                          late_host.Stats().pose_packets_rejected == 0U &&
                          early_client.Stats().lobby_packets_rejected == 0U &&
                          early_client.Stats().pose_packets_rejected == 0U,
                      "delayed client-before-host session completes with 0 rejected packets");
                late_host.Stop(late_host.current_time_ms() + 10U);
            }
            early_client.Stop(early_client.current_time_ms() + 10U);
        }
    }

    // 8. Hello retry exhaustion against an unbound port stops retrying cleanly
    //    and transitions to Disconnected.
    {
        auto port_probe = MpUdpTransport::Bind(
            MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
        Check(port_probe.has_value() && port_probe->bound_endpoint().port != 0U,
              "probe socket acquires unbound port for retry exhaustion test");
        if (port_probe)
        {
            const MpIpv4Endpoint unbound_ep = port_probe->bound_endpoint();
            port_probe->Close();

            MpSessionRunner exhausted_client;
            MpSessionRunnerClientConfig ex_cfg{};
            ex_cfg.host_endpoint = unbound_ep;
            ex_cfg.player_name = "RetryCap";
            ex_cfg.client_nonce = 909U;
            ex_cfg.auto_ready = true;
            ex_cfg.hello_retry_interval_ms = 100U;
            ex_cfg.hello_max_attempts = 3U;

            Check(exhausted_client.StartClient(ex_cfg, 100U).has_value(),
                  "retry exhaustion client starts against unbound port");
            Check(exhausted_client.ViewModel().state == MpSessionState::Connecting &&
                      exhausted_client.Stats().hello_retries_sent == 0U &&
                      exhausted_client.Stats().lobby_packets_sent == 1U,
                  "initial Hello counts as attempt 1 with 0 retries");

            const auto idle_pose = MakePose(1U, 1U, 0.0F, 0.0F, 0.9F, 0.0F);
            // Before first interval (150ms): no retry yet.
            Check(exhausted_client.StepAt(150U, idle_pose).has_value() &&
                      exhausted_client.Stats().hello_retries_sent == 0U &&
                      exhausted_client.ViewModel().state == MpSessionState::Connecting,
                  "no retry fires before hello_retry_interval_ms elapses");
            // Attempt 2 (retry 1) at t = 200ms.
            Check(exhausted_client.StepAt(200U, idle_pose).has_value() &&
                      exhausted_client.Stats().hello_retries_sent == 1U &&
                      exhausted_client.ViewModel().state == MpSessionState::Connecting,
                  "attempt 2 emits first Hello retry at t=200ms");
            // Attempt 3 (retry 2) at t = 300ms.
            Check(exhausted_client.StepAt(300U, idle_pose).has_value() &&
                      exhausted_client.Stats().hello_retries_sent == 2U &&
                      exhausted_client.ViewModel().state == MpSessionState::Connecting,
                  "attempt 3 emits second Hello retry at t=300ms");
            // After final attempt wait expires at t = 400ms: exhausted -> Disconnected.
            Check(exhausted_client.StepAt(400U, idle_pose).has_value() &&
                      exhausted_client.ViewModel().state == MpSessionState::Disconnected &&
                      !exhausted_client.ViewModel().active &&
                      exhausted_client.Stats().hello_retries_sent == 2U &&
                      exhausted_client.Stats().lobby_packets_sent == 3U,
                  "exhausting hello_max_attempts=3 transitions cleanly to Disconnected");
            // Further steps must send zero additional retries.
            Check(exhausted_client.StepAt(600U, idle_pose).has_value() &&
                      exhausted_client.StepAt(1000U, idle_pose).has_value() &&
                      exhausted_client.ViewModel().state == MpSessionState::Disconnected &&
                      exhausted_client.Stats().hello_retries_sent == 2U &&
                      exhausted_client.Stats().lobby_packets_sent == 3U,
                  "no further Hello retries are transmitted after exhaustion");

            exhausted_client.Stop(exhausted_client.current_time_ms() + 10U);
            Check(!exhausted_client.IsRunning(),
                  "exhausted client stops cleanly");
        }
    }

    // 9. M7 OOCOOP01 co-op gameplay event replication:
    //    - QueueLocalCoopEvent validation, slot gating, and 64-event queue cap
    //    - Live 1 Host + 2 Clients UDP relay without echo back to originator
    //    - Shared objective & checkpoint mask convergence across all 3 nodes
    //    - Rogue/corrupt/spoofed/replayed OOCOOP01 defense & stats counters
    {
        // (a) Fail-closed QueueLocalCoopEvent when stopped.
        {
            MpSessionRunner stopped_runner;
            const CoopGameplayEvent shot{
                .peer_slot = 0U,
                .event_seq = 0U,
                .tick = 1U,
                .kind = CoopEventKind::WeaponShot,
                .flags = 0U,
                .weapon_item_id = 101U,
                .target_index = 0U,
                .mask = 0U,
                .vec_a = {1.0F, 2.0F, 3.0F},
                .vec_b = {0.0F, 1.0F, 0.0F},
                .scalar_a = 0.0F,
                .scalar_b = 0.0F,
            };
            Check(stopped_runner.QueueLocalCoopEvent(shot).error() ==
                      MpSessionRunnerError::NotRunning,
                  "QueueLocalCoopEvent rejects when runner is stopped");
        }

        // (b) Live 1 Host + 2 Clients over real OS 127.0.0.1 UDP sockets.
        MpSessionRunner coop_host;
        MpSessionRunner coop_c1;
        MpSessionRunner coop_c2;

        MpSessionRunnerHostConfig ch_cfg{};
        ch_cfg.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
        ch_cfg.session_id = 5150U;
        ch_cfg.lobby_name = "CoopEventsLive";
        ch_cfg.host_player_name = "HostLead";
        ch_cfg.match_seed = 515U;
        ch_cfg.tick_rate_hz = 60U;
        ch_cfg.auto_start_when_ready = true;
        ch_cfg.min_players_to_auto_start = 3U;

        const auto ch_started = coop_host.StartHost(ch_cfg, 100U);
        Check(ch_started.has_value(), "coop_host binds ephemeral 127.0.0.1 UDP port");

        MpSessionRunnerClientConfig cc1_cfg{};
        cc1_cfg.host_endpoint = coop_host.bound_endpoint();
        cc1_cfg.player_name = "Striker1";
        cc1_cfg.client_nonce = 601U;
        cc1_cfg.auto_ready = true;

        MpSessionRunnerClientConfig cc2_cfg{};
        cc2_cfg.host_endpoint = coop_host.bound_endpoint();
        cc2_cfg.player_name = "Striker2";
        cc2_cfg.client_nonce = 602U;
        cc2_cfg.auto_ready = true;

        Check(coop_c1.StartClient(cc1_cfg, 100U).has_value(), "coop_c1 starts");
        Check(coop_c2.StartClient(cc2_cfg, 100U).has_value(), "coop_c2 starts");

        // Client still Connecting (no assigned slot yet) fails closed.
        {
            const CoopGameplayEvent early_ev{
                .peer_slot = 0U,
                .event_seq = 0U,
                .tick = 1U,
                .kind = CoopEventKind::CheckpointSynced,
                .flags = 0U,
                .weapon_item_id = 0U,
                .target_index = 0U,
                .mask = 0x01U,
                .vec_a = {0.0F, 0.0F, 0.0F},
                .vec_b = {0.0F, 0.0F, 0.0F},
                .scalar_a = 0.0F,
                .scalar_b = 0.0F,
            };
            Check(coop_c1.QueueLocalCoopEvent(early_ev).error() ==
                      MpSessionRunnerError::ControllerFailed,
                  "QueueLocalCoopEvent fails closed before client slot assignment");
        }

        // Pump handshake until all 3 enter InMatch.
        std::uint32_t coop_tick = 1U;
        bool coop_in_match = false;
        for (int round = 0; round < 40; ++round)
        {
            ++coop_tick;
            Check(coop_host.Step(0.02, MakePose(0U, coop_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "coop_host Step succeeds during handshake");
            Check(coop_c1.Step(0.02, MakePose(1U, coop_tick, 2.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "coop_c1 Step succeeds during handshake");
            Check(coop_c2.Step(0.02, MakePose(2U, coop_tick, -2.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "coop_c2 Step succeeds during handshake");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            if (coop_host.ViewModel().state == MpSessionState::InMatch &&
                coop_c1.ViewModel().state == MpSessionState::InMatch &&
                coop_c2.ViewModel().state == MpSessionState::InMatch &&
                coop_host.ViewModel().connected_count == 3U)
            {
                coop_in_match = true;
                break;
            }
        }
        Check(coop_in_match, "coop_host + 2 clients enter InMatch for OOCOOP01 live test");

        const std::uint8_t cc1_slot = coop_c1.ViewModel().local_slot;
        const std::uint8_t cc2_slot = coop_c2.ViewModel().local_slot;
        Check(cc1_slot != 0U && cc2_slot != 0U && cc1_slot != cc2_slot,
              "coop clients receive distinct non-host squad slots");

        // Invalid local event rejected without mutating masks or burning seq.
        {
            CoopGameplayEvent bad_ev{};
            bad_ev.kind = CoopEventKind::ThrowableToss;
            bad_ev.scalar_a = 99.0F; // > 60s max fuse
            Check(coop_c1.QueueLocalCoopEvent(bad_ev).error() ==
                      MpSessionRunnerError::InvalidCoopEvent,
                  "QueueLocalCoopEvent rejects out-of-range fuse_seconds");

            CoopGameplayEvent bad_obj{};
            bad_obj.kind = CoopEventKind::ObjectiveCompleted;
            bad_obj.flags = 0x01U; // invalid flag on ObjectiveCompleted
            bad_obj.mask = 0x80U;
            Check(coop_c1.QueueLocalCoopEvent(bad_obj).error() ==
                      MpSessionRunnerError::InvalidCoopEvent &&
                      coop_c1.shared_objective_mask() == 0U,
                  "rejected ObjectiveCompleted does not mutate shared_objective_mask");
        }

        // Client 1 queues WeaponShot + ThrowableToss + NpcDamaged -> Host receives all 3
        // AND relays them to Client 2 without echoing back to Client 1!
        const CoopGameplayEvent c1_shot{
            .peer_slot = 0U,
            .event_seq = 0U,
            .tick = coop_tick + 1U,
            .kind = CoopEventKind::WeaponShot,
            .flags = 0U,
            .weapon_item_id = 404U,
            .target_index = 0U,
            .mask = 0U,
            .vec_a = {3.5F, 1.25F, 1.5F},
            .vec_b = {0.0F, 1.0F, 0.0F},
            .scalar_a = 0.0F,
            .scalar_b = 0.0F,
        };
        const CoopGameplayEvent c1_toss{
            .peer_slot = 0U,
            .event_seq = 0U,
            .tick = coop_tick + 2U,
            .kind = CoopEventKind::ThrowableToss,
            .flags = 0U,
            .weapon_item_id = 505U,
            .target_index = 0U,
            .mask = 0U,
            .vec_a = {3.5F, 1.25F, 1.5F},
            .vec_b = {5.0F, 4.0F, 6.0F},
            .scalar_a = 2.75F,
            .scalar_b = 0.0F,
        };
        const CoopGameplayEvent c1_dmg{
            .peer_slot = 0U,
            .event_seq = 0U,
            .tick = coop_tick + 3U,
            .kind = CoopEventKind::NpcDamaged,
            .flags = kCoopEventFlagNeutralized,
            .weapon_item_id = 404U,
            .target_index = 12U,
            .mask = 0U,
            .vec_a = {0.0F, 0.0F, 0.0F},
            .vec_b = {0.0F, 0.0F, 0.0F},
            .scalar_a = 80.0F,
            .scalar_b = 0.0F,
        };

        const auto seq1 = coop_c1.QueueLocalCoopEvent(c1_shot);
        const auto seq2 = coop_c1.QueueLocalCoopEvent(c1_toss);
        const auto seq3 = coop_c1.QueueLocalCoopEvent(c1_dmg);
        Check(seq1.has_value() && *seq1 == 1U &&
                  seq2.has_value() && *seq2 == 2U &&
                  seq3.has_value() && *seq3 == 3U,
              "Client 1 assigns monotonic event_seq 1, 2, 3 without burning on prior invalid calls");

        std::vector<CoopGameplayEvent> host_received;
        std::vector<CoopGameplayEvent> c1_received;
        std::vector<CoopGameplayEvent> c2_received;
        for (int round = 0; round < 10; ++round)
        {
            ++coop_tick;
            Check(coop_c1.Step(0.02, MakePose(cc1_slot, coop_tick, 2.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "coop_c1 event Step succeeds");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            Check(coop_host.Step(0.02, MakePose(0U, coop_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "coop_host relay Step succeeds");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            Check(coop_c2.Step(0.02, MakePose(cc2_slot, coop_tick, -2.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "coop_c2 receive Step succeeds");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});

            auto h_batch = coop_host.DrainReceivedCoopEvents();
            host_received.insert(host_received.end(), h_batch.begin(), h_batch.end());
            auto c1_batch = coop_c1.DrainReceivedCoopEvents();
            c1_received.insert(c1_received.end(), c1_batch.begin(), c1_batch.end());
            auto c2_batch = coop_c2.DrainReceivedCoopEvents();
            c2_received.insert(c2_received.end(), c2_batch.begin(), c2_batch.end());
            if (host_received.size() >= 3U && c2_received.size() >= 3U && round >= 2)
                break;
        }

        Check(host_received.size() == 3U &&
                  host_received[0U].peer_slot == cc1_slot &&
                  host_received[0U].kind == CoopEventKind::WeaponShot &&
                  host_received[0U].weapon_item_id == 404U &&
                  host_received[1U].peer_slot == cc1_slot &&
                  host_received[1U].kind == CoopEventKind::ThrowableToss &&
                  NearlyEqual(host_received[1U].scalar_a, 2.75F) &&
                  host_received[2U].peer_slot == cc1_slot &&
                  host_received[2U].kind == CoopEventKind::NpcDamaged &&
                  host_received[2U].target_index == 12U &&
                  host_received[2U].flags == kCoopEventFlagNeutralized &&
                  NearlyEqual(host_received[2U].scalar_a, 80.0F),
              "Host received Client 1 WeaponShot + ThrowableToss + NpcDamaged accurately");
        Check(c2_received.size() == 3U && c2_received == host_received,
              "Client 2 received all 3 Client 1 events relayed through Host identically");
        Check(c1_received.empty(),
              "Host did NOT echo Client 1's events back to Client 1");

        // Shared objective & checkpoint mask convergence:
        // Host queues ObjectiveCompleted(mask=0x01) + CheckpointSynced(mask=0x10),
        // Client 2 queues ObjectiveCompleted(mask=0x02) + CheckpointSynced(mask=0x20)
        // -> Host, Client 1, and Client 2 ALL converge to 0x03 / 0x30!
        CoopGameplayEvent host_obj{};
        host_obj.tick = coop_tick + 1U;
        host_obj.kind = CoopEventKind::ObjectiveCompleted;
        host_obj.target_index = 1U;
        host_obj.mask = 0x01U;

        CoopGameplayEvent host_cp{};
        host_cp.tick = coop_tick + 1U;
        host_cp.kind = CoopEventKind::CheckpointSynced;
        host_cp.mask = 0x10U;

        CoopGameplayEvent c2_obj{};
        c2_obj.tick = coop_tick + 1U;
        c2_obj.kind = CoopEventKind::ObjectiveCompleted;
        c2_obj.target_index = 2U;
        c2_obj.mask = 0x02U;

        CoopGameplayEvent c2_cp{};
        c2_cp.tick = coop_tick + 1U;
        c2_cp.kind = CoopEventKind::CheckpointSynced;
        c2_cp.mask = 0x20U;

        Check(coop_host.QueueLocalCoopEvent(host_obj).has_value() &&
                  coop_host.QueueLocalCoopEvent(host_cp).has_value() &&
                  coop_host.shared_objective_mask() == 0x01U &&
                  coop_host.shared_checkpoint_mask() == 0x10U,
              "Host queues ObjectiveCompleted(0x01) and CheckpointSynced(0x10)");
        Check(coop_c2.QueueLocalCoopEvent(c2_obj).has_value() &&
                  coop_c2.QueueLocalCoopEvent(c2_cp).has_value() &&
                  coop_c2.shared_objective_mask() == 0x02U &&
                  coop_c2.shared_checkpoint_mask() == 0x20U,
              "Client 2 queues ObjectiveCompleted(0x02) and CheckpointSynced(0x20)");

        bool masks_converged = false;
        for (int round = 0; round < 15; ++round)
        {
            ++coop_tick;
            Check(coop_c2.Step(0.02, MakePose(cc2_slot, coop_tick, -2.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "coop_c2 objective Step succeeds");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            Check(coop_host.Step(0.02, MakePose(0U, coop_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "coop_host objective Step succeeds");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            Check(coop_c1.Step(0.02, MakePose(cc1_slot, coop_tick, 2.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "coop_c1 objective Step succeeds");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});

            if (coop_host.shared_objective_mask() == 0x03U &&
                coop_c1.shared_objective_mask() == 0x03U &&
                coop_c2.shared_objective_mask() == 0x03U &&
                coop_host.shared_checkpoint_mask() == 0x30U &&
                coop_c1.shared_checkpoint_mask() == 0x30U &&
                coop_c2.shared_checkpoint_mask() == 0x30U)
            {
                masks_converged = true;
                break;
            }
        }
        Check(masks_converged,
              "Host, Client 1, and Client 2 all converge to shared_objective_mask=0x03 and shared_checkpoint_mask=0x30");
        Check(coop_host.Stats().coop_event_packets_sent >= 2U &&
                  coop_host.Stats().coop_event_packets_received >= 2U &&
                  coop_c1.Stats().coop_event_packets_sent >= 1U &&
                  coop_c1.Stats().coop_event_packets_received >= 1U &&
                  coop_c2.Stats().coop_event_packets_sent >= 1U &&
                  coop_c2.Stats().coop_event_packets_received >= 2U,
              "OOCOOP01 sent/received counters tracked across Host, Client 1, and Client 2");

        // Drain objective/checkpoint events before queue-cap test.
        (void)coop_host.DrainReceivedCoopEvents();
        (void)coop_c1.DrainReceivedCoopEvents();
        (void)coop_c2.DrainReceivedCoopEvents();

        // Outbound queue cap (64 events) + batched flush (4 x 16 = 64).
        {
            const std::uint64_t sent_before = coop_c1.Stats().coop_event_packets_sent;
            bool queued_64 = true;
            for (std::size_t i = 0U; i < kMpSessionRunnerMaxOutboundCoopEvents; ++i)
            {
                CoopGameplayEvent burst_ev = c1_shot;
                burst_ev.tick = coop_tick + static_cast<std::uint32_t>(i);
                if (!coop_c1.QueueLocalCoopEvent(burst_ev).has_value())
                    queued_64 = false;
            }
            Check(queued_64, "Client 1 queues full 64-event outbound burst");
            Check(coop_c1.QueueLocalCoopEvent(c1_shot).error() ==
                      MpSessionRunnerError::CoopEventQueueFull,
                  "65th queued local coop event rejected with CoopEventQueueFull");

            ++coop_tick;
            Check(coop_c1.Step(0.02, MakePose(cc1_slot, coop_tick, 2.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "Client 1 flushes 64-event burst in 4 OOCOOP01 batches");
            Check(coop_c1.Stats().coop_event_packets_sent == sent_before + 4U,
                  "64 queued events flush in exact 4 packets of 16 events");
            std::vector<CoopGameplayEvent> burst_received;
            for (int round = 0; round < 10; ++round)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
                ++coop_tick;
                Check(coop_host.Step(0.02, MakePose(0U, coop_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                      "Host receives burst batches");
                auto chunk = coop_host.DrainReceivedCoopEvents();
                burst_received.insert(burst_received.end(), chunk.begin(), chunk.end());
                if (burst_received.size() >= kMpSessionRunnerMaxOutboundCoopEvents)
                    break;
            }
            Check(burst_received.size() == kMpSessionRunnerMaxOutboundCoopEvents,
                  "Host accepted all 64 burst events across 4 OOCOOP01 packets");
            // Drain any relayed burst events on Client 2 before negative tests.
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            Check(coop_c2.Step(0.02, MakePose(cc2_slot, coop_tick, -2.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "Client 2 drains relayed burst events cleanly");
            (void)coop_c2.DrainReceivedCoopEvents();
        }

        // Unauthenticated rogue & corrupt OOCOOP01 datagrams rejected cleanly.
        {
            auto rogue = MpUdpTransport::Bind(
                MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
            Check(rogue.has_value(), "rogue socket binds for OOCOOP01 negative tests");
            if (rogue)
            {
                const std::uint64_t host_rej_before =
                    coop_host.Stats().coop_event_packets_rejected;
                const std::uint64_t c1_rej_before =
                    coop_c1.Stats().coop_event_packets_rejected;

                CoopGameplayEvent forged = c1_shot;
                forged.peer_slot = cc1_slot;
                forged.event_seq = 999U;
                const auto forged_wire = EncodeCoopEventBatchPacket(
                    5150U, std::span<const CoopGameplayEvent>(&forged, 1U));
                Check(forged_wire.has_value(), "forged OOCOOP01 wire encodes");
                if (forged_wire)
                {
                    auto corrupt_wire = *forged_wire;
                    corrupt_wire.back() ^= std::byte{0x01U};
                    Check(rogue->SendTo(coop_host.bound_endpoint(), *forged_wire).has_value() &&
                              rogue->SendTo(coop_host.bound_endpoint(), corrupt_wire).has_value(),
                          "rogue sends unauthenticated and 1-bit corrupt OOCOOP01 to Host");

                    CoopGameplayEvent spoof_host = host_obj;
                    spoof_host.peer_slot = 0U;
                    spoof_host.event_seq = 999U;
                    spoof_host.mask = 0x40U;
                    const auto spoof_host_wire = EncodeCoopEventBatchPacket(
                        5150U, std::span<const CoopGameplayEvent>(&spoof_host, 1U));
                    Check(spoof_host_wire.has_value() &&
                              rogue->SendTo(coop_c1.bound_endpoint(), *spoof_host_wire).has_value(),
                          "rogue sends spoofed Host OOCOOP01 to Client 1");

                    std::this_thread::sleep_for(std::chrono::milliseconds{5});
                    ++coop_tick;
                    Check(coop_host.Step(0.02, MakePose(0U, coop_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value() &&
                              coop_c1.Step(0.02, MakePose(cc1_slot, coop_tick, 2.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "Host and Client 1 survive rogue OOCOOP01 datagrams");
                    Check(coop_host.Stats().coop_event_packets_rejected >= host_rej_before + 2U &&
                              coop_host.DrainReceivedCoopEvents().empty(),
                          "Host rejected rogue and corrupt OOCOOP01 datagrams");
                    Check(coop_c1.Stats().coop_event_packets_rejected >= c1_rej_before + 1U &&
                              coop_c1.shared_objective_mask() == 0x03U,
                          "Client 1 rejected non-host OOCOOP01 and preserved shared_objective_mask");
                }
            }
        }

        coop_c2.Stop(coop_c2.current_time_ms() + 10U);
        coop_c1.Stop(coop_c1.current_time_ms() + 10U);
        coop_host.Stop(coop_host.current_time_ms() + 10U);
        Check(coop_host.shared_objective_mask() == 0U &&
                  coop_host.shared_checkpoint_mask() == 0U &&
                  coop_host.DrainReceivedCoopEvents().empty(),
              "Stop() clears shared objective/checkpoint masks and coop queues cleanly");

        // (c) Authenticated replay, corrupt CRC, and cross-slot spoof test via raw UDP client.
        {
            MpSessionRunner replay_host;
            MpSessionRunnerHostConfig rh_cfg{};
            rh_cfg.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
            rh_cfg.session_id = 6262U;
            rh_cfg.lobby_name = "CoopReplayTest";
            rh_cfg.host_player_name = "ReplayHost";
            rh_cfg.match_seed = 62U;
            rh_cfg.tick_rate_hz = 60U;
            rh_cfg.auto_start_when_ready = true;
            rh_cfg.min_players_to_auto_start = 2U;

            Check(replay_host.StartHost(rh_cfg, 100U).has_value(),
                  "replay_host binds for authenticated OOCOOP01 replay/corrupt test");

            auto raw_peer = MpUdpTransport::Bind(
                MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
            Check(raw_peer.has_value(), "raw_peer UDP socket binds");

            if (raw_peer)
            {
                const auto pname = MpSanitizedName::From("ReplayPeer");
                Check(pname.has_value(), "raw_peer name valid");
                const auto hello_wire = EncodeMpPacket(MpPacket{
                    .sequence = 1U,
                    .payload = MpHelloMessage{.player_name = *pname, .client_nonce = 6201U},
                });
                Check(hello_wire.has_value() &&
                          raw_peer->SendTo(replay_host.bound_endpoint(), *hello_wire).has_value(),
                      "raw_peer sends OOMP0001 Hello");

                std::uint8_t assigned_slot = 0U;
                bool welcomed = false;
                bool ready_sent = false;
                bool in_match = false;
                for (int round = 0; round < 40; ++round)
                {
                    Check(replay_host.Step(0.02, MakePose(0U, static_cast<std::uint32_t>(round + 1), 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "replay_host Step succeeds");
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    for (int r = 0; r < 8; ++r)
                    {
                        auto dgram = raw_peer->TryReceive();
                        if (!dgram || !dgram->has_value())
                            break;
                        const auto pkt = DecodeMpPacket((*dgram)->bytes);
                        if (pkt)
                        {
                            if (const auto* w = std::get_if<MpWelcomeMessage>(&pkt->payload))
                            {
                                assigned_slot = w->assigned_slot;
                                welcomed = true;
                            }
                        }
                    }
                    if (welcomed && !ready_sent)
                    {
                        const auto ready_wire = EncodeMpPacket(MpPacket{
                            .sequence = 2U,
                            .payload = MpSetReadyMessage{
                                .session_id = 6262U,
                                .slot_index = assigned_slot,
                                .ready = true,
                            },
                        });
                        Check(ready_wire.has_value() &&
                                  raw_peer->SendTo(replay_host.bound_endpoint(), *ready_wire).has_value(),
                              "raw_peer sends SetReady");
                        ready_sent = true;
                    }
                    if (replay_host.ViewModel().state == MpSessionState::InMatch)
                    {
                        in_match = true;
                        break;
                    }
                }
                Check(welcomed && in_match && assigned_slot != 0U,
                      "raw_peer authenticated and entered InMatch");

                // 1. Send valid event seq=1 -> accepted once.
                const CoopGameplayEvent legit_ev{
                    .peer_slot = assigned_slot,
                    .event_seq = 1U,
                    .tick = 10U,
                    .kind = CoopEventKind::WeaponShot,
                    .flags = 0U,
                    .weapon_item_id = 77U,
                    .target_index = 0U,
                    .mask = 0U,
                    .vec_a = {1.0F, 2.0F, 3.0F},
                    .vec_b = {0.0F, 0.0F, 1.0F},
                    .scalar_a = 0.0F,
                    .scalar_b = 0.0F,
                };
                const auto legit_wire = EncodeCoopEventBatchPacket(
                    6262U, std::span<const CoopGameplayEvent>(&legit_ev, 1U));
                Check(legit_wire.has_value(), "raw_peer encodes valid OOCOOP01 seq=1");
                if (legit_wire)
                {
                    Check(raw_peer->SendTo(replay_host.bound_endpoint(), *legit_wire).has_value(),
                          "raw_peer sends valid OOCOOP01 seq=1");
                    std::this_thread::sleep_for(std::chrono::milliseconds{4});
                    Check(replay_host.Step(0.02, MakePose(0U, 50U, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "replay_host processes valid OOCOOP01 seq=1");
                    const auto first_drain = replay_host.DrainReceivedCoopEvents();
                    Check(first_drain.size() == 1U && first_drain[0U] == legit_ev &&
                              replay_host.Stats().coop_event_packets_received == 1U &&
                              replay_host.Stats().coop_events_deduplicated == 0U &&
                              replay_host.Stats().coop_event_packets_rejected == 0U,
                          "replay_host accepts initial valid OOCOOP01 seq=1 once");

                    // 2. Replay exact same OOCOOP01 seq=1 + send 1-bit corrupt CRC + send cross-slot spoof.
                    auto bad_crc_wire = *legit_wire;
                    bad_crc_wire[16U] ^= std::byte{0x01U};

                    CoopGameplayEvent spoof_host_ev = legit_ev;
                    spoof_host_ev.peer_slot = 0U; // impersonates Host slot
                    spoof_host_ev.event_seq = 2U;
                    const auto spoof_wire = EncodeCoopEventBatchPacket(
                        6262U, std::span<const CoopGameplayEvent>(&spoof_host_ev, 1U));

                    Check(raw_peer->SendTo(replay_host.bound_endpoint(), *legit_wire).has_value() &&
                              raw_peer->SendTo(replay_host.bound_endpoint(), bad_crc_wire).has_value() &&
                              spoof_wire.has_value() &&
                              raw_peer->SendTo(replay_host.bound_endpoint(), *spoof_wire).has_value(),
                          "raw_peer sends replayed seq=1, corrupted CRC, and cross-slot spoof OOCOOP01");

                    std::this_thread::sleep_for(std::chrono::milliseconds{5});
                    Check(replay_host.Step(0.02, MakePose(0U, 51U, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "replay_host processes replay/corrupt/spoof OOCOOP01 batch");
                    Check(replay_host.DrainReceivedCoopEvents().empty(),
                          "replayed, corrupted, and spoofed OOCOOP01 produce 0 accepted events");
                    Check(replay_host.Stats().coop_events_deduplicated == 1U,
                          "replayed OOCOOP01 incremented coop_events_deduplicated");
                    Check(replay_host.Stats().coop_event_packets_rejected == 2U,
                          "corrupt CRC and cross-slot spoof incremented coop_event_packets_rejected");
                }
            }

            replay_host.Stop(replay_host.current_time_ms() + 10U);
        }

        // (d) Lobby-state rejection (both Host and Client reject QueueLocalCoopEvent
        //     and inbound OOCOOP01 before InMatch without mutating masks or journal).
        {
            // Host side in Lobby.
            MpSessionRunner lobby_host;
            MpSessionRunnerHostConfig lh_cfg{};
            lh_cfg.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
            lh_cfg.session_id = 7101U;
            lh_cfg.lobby_name = "LobbyRejectHost";
            lh_cfg.host_player_name = "LobbyHost";
            lh_cfg.match_seed = 71U;
            lh_cfg.tick_rate_hz = 60U;
            lh_cfg.auto_start_when_ready = true;
            lh_cfg.min_players_to_auto_start = 2U;

            Check(lobby_host.StartHost(lh_cfg, 100U).has_value(),
                  "lobby_host starts for Lobby-state OOCOOP01 rejection test");

            auto raw_lobby_client = MpUdpTransport::Bind(
                MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
            Check(raw_lobby_client.has_value(), "raw_lobby_client binds");

            if (raw_lobby_client)
            {
                const auto cname = MpSanitizedName::From("LobbyPeer");
                const auto hello_wire = EncodeMpPacket(MpPacket{
                    .sequence = 1U,
                    .payload = MpHelloMessage{.player_name = *cname, .client_nonce = 7101U},
                });
                Check(hello_wire.has_value() &&
                          raw_lobby_client->SendTo(lobby_host.bound_endpoint(), *hello_wire)
                              .has_value(),
                      "raw_lobby_client sends Hello");

                std::uint8_t assigned_slot = 0U;
                bool welcomed = false;
                for (int round = 0; round < 30 && !welcomed; ++round)
                {
                    Check(lobby_host
                              .Step(0.02, MakePose(0U, static_cast<std::uint32_t>(round + 1),
                                                   0.0F, 0.0F, 0.0F, 0.0F))
                              .has_value(),
                          "lobby_host Step succeeds in Lobby");
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    for (int r = 0; r < 8; ++r)
                    {
                        auto dgram = raw_lobby_client->TryReceive();
                        if (!dgram || !dgram->has_value())
                            break;
                        const auto pkt = DecodeMpPacket((*dgram)->bytes);
                        if (pkt)
                        {
                            if (const auto* w = std::get_if<MpWelcomeMessage>(&pkt->payload))
                            {
                                assigned_slot = w->assigned_slot;
                                welcomed = true;
                            }
                        }
                    }
                }
                Check(welcomed && assigned_slot != 0U &&
                          lobby_host.ViewModel().state == MpSessionState::Lobby,
                      "lobby_host welcomed raw_lobby_client and remains in Lobby");

                CoopGameplayEvent lobby_obj{};
                lobby_obj.peer_slot = assigned_slot;
                lobby_obj.event_seq = 1U;
                lobby_obj.tick = 10U;
                lobby_obj.kind = CoopEventKind::ObjectiveCompleted;
                lobby_obj.target_index = 3U;
                lobby_obj.mask = 0x04U;

                Check(lobby_host.QueueLocalCoopEvent(lobby_obj).error() ==
                              MpSessionRunnerError::ControllerFailed &&
                          lobby_host.shared_objective_mask() == 0U,
                      "Host QueueLocalCoopEvent fails closed with ControllerFailed in Lobby");

                const auto lobby_coop_wire = EncodeCoopEventBatchPacket(
                    7101U, std::span<const CoopGameplayEvent>(&lobby_obj, 1U));
                Check(lobby_coop_wire.has_value() &&
                          raw_lobby_client->SendTo(lobby_host.bound_endpoint(), *lobby_coop_wire)
                              .has_value(),
                      "raw_lobby_client sends authenticated OOCOOP01 while Host is in Lobby");
                std::this_thread::sleep_for(std::chrono::milliseconds{4});
                Check(lobby_host.Step(0.02, MakePose(0U, 40U, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                      "lobby_host processes Lobby-state OOCOOP01 cleanly");
                Check(lobby_host.Stats().coop_event_packets_rejected == 1U &&
                          lobby_host.Stats().coop_event_packets_received == 0U &&
                          lobby_host.shared_objective_mask() == 0U &&
                          lobby_host.DrainReceivedCoopEvents().empty(),
                      "Host rejects inbound OOCOOP01 in Lobby without mutating shared_objective_mask");

                // Once ready -> InMatch, the same event_seq=1 is accepted cleanly (journal unpolluted).
                const auto ready_wire = EncodeMpPacket(MpPacket{
                    .sequence = 2U,
                    .payload = MpSetReadyMessage{
                        .session_id = 7101U,
                        .slot_index = assigned_slot,
                        .ready = true,
                    },
                });
                Check(ready_wire.has_value() &&
                          raw_lobby_client->SendTo(lobby_host.bound_endpoint(), *ready_wire)
                              .has_value(),
                      "raw_lobby_client sends SetReady to start match");
                for (int round = 0; round < 20; ++round)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    Check(lobby_host
                              .Step(0.02, MakePose(0U, static_cast<std::uint32_t>(41 + round),
                                                   0.0F, 0.0F, 0.0F, 0.0F))
                              .has_value(),
                          "lobby_host advances to InMatch");
                    if (lobby_host.ViewModel().state == MpSessionState::InMatch)
                        break;
                }
                Check(lobby_host.ViewModel().state == MpSessionState::InMatch,
                      "lobby_host entered InMatch after SetReady");
                Check(lobby_coop_wire.has_value() &&
                          raw_lobby_client->SendTo(lobby_host.bound_endpoint(), *lobby_coop_wire)
                              .has_value(),
                      "raw_lobby_client re-sends event_seq=1 in InMatch");
                std::this_thread::sleep_for(std::chrono::milliseconds{4});
                Check(lobby_host.Step(0.02, MakePose(0U, 80U, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                      "lobby_host processes InMatch OOCOOP01");
                Check(lobby_host.Stats().coop_event_packets_received == 1U &&
                          lobby_host.shared_objective_mask() == 0x04U &&
                          lobby_host.DrainReceivedCoopEvents().size() == 1U,
                      "Host accepts event_seq=1 once InMatch (Lobby rejection did not poison journal)");
            }
            lobby_host.Stop(lobby_host.current_time_ms() + 10U);

            // Client side in Lobby.
            auto raw_host = MpUdpTransport::Bind(
                MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
            Check(raw_host.has_value(), "raw_host binds for Client Lobby-state rejection test");
            if (raw_host)
            {
                MpSessionRunner lobby_client;
                MpSessionRunnerClientConfig lc_cfg{};
                lc_cfg.host_endpoint = raw_host->bound_endpoint();
                lc_cfg.player_name = "LobbyClient";
                lc_cfg.client_nonce = 7102U;
                lc_cfg.auto_ready = false;
                Check(lobby_client.StartClient(lc_cfg, 100U).has_value(),
                      "lobby_client starts against raw_host");

                std::optional<MpIpv4Endpoint> client_ep;
                for (int round = 0; round < 20 && !client_ep.has_value(); ++round)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    auto dgram = raw_host->TryReceive();
                    if (dgram && dgram->has_value())
                        client_ep = (*dgram)->sender;
                }
                Check(client_ep.has_value(), "raw_host received Client Hello");
                if (client_ep)
                {
                    const auto welcome_wire = EncodeMpPacket(MpPacket{
                        .sequence = 1U,
                        .payload = MpWelcomeMessage{
                            .assigned_slot = 1U,
                            .session_id = 7102U,
                            .echoed_nonce = 7102U,
                            .lobby_name = *MpSanitizedName::From("LobbyGate"),
                        },
                    });
                    const auto snap_wire = EncodeMpPacket(MpPacket{
                        .sequence = 2U,
                        .payload = MakeLobbySnapshot(
                            7102U, MpLobbyPhase::Lobby, "LobbyGate",
                            {"SimHost", "LobbyClient", "", ""}),
                    });
                    Check(welcome_wire.has_value() && snap_wire.has_value() &&
                              raw_host->SendTo(*client_ep, *welcome_wire).has_value() &&
                              raw_host->SendTo(*client_ep, *snap_wire).has_value(),
                          "raw_host sends Welcome + Lobby snapshot");
                    std::this_thread::sleep_for(std::chrono::milliseconds{4});
                    Check(lobby_client.Step(0.02, MakePose(1U, 1U, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "lobby_client enters Lobby");
                    Check(lobby_client.ViewModel().state == MpSessionState::Lobby,
                          "lobby_client is in Lobby state");

                    CoopGameplayEvent host_lobby_obj{};
                    host_lobby_obj.peer_slot = 0U;
                    host_lobby_obj.event_seq = 1U;
                    host_lobby_obj.tick = 5U;
                    host_lobby_obj.kind = CoopEventKind::ObjectiveCompleted;
                    host_lobby_obj.target_index = 1U;
                    host_lobby_obj.mask = 0x08U;

                    Check(lobby_client.QueueLocalCoopEvent(host_lobby_obj).error() ==
                                  MpSessionRunnerError::ControllerFailed &&
                              lobby_client.shared_objective_mask() == 0U,
                          "Client QueueLocalCoopEvent fails closed with ControllerFailed in Lobby");

                    const auto wire = EncodeCoopEventBatchPacket(
                        7102U, std::span<const CoopGameplayEvent>(&host_lobby_obj, 1U));
                    Check(wire.has_value() && raw_host->SendTo(*client_ep, *wire).has_value(),
                          "raw_host sends OOCOOP01 while Client is in Lobby");
                    std::this_thread::sleep_for(std::chrono::milliseconds{4});
                    Check(lobby_client.Step(0.02, MakePose(1U, 2U, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "lobby_client processes Lobby OOCOOP01 cleanly");
                    Check(lobby_client.Stats().coop_event_packets_rejected == 1U &&
                              lobby_client.Stats().coop_event_packets_received == 0U &&
                              lobby_client.shared_objective_mask() == 0U &&
                              lobby_client.DrainReceivedCoopEvents().empty(),
                          "Client rejects inbound OOCOOP01 in Lobby without mutating shared_objective_mask");
                }
                lobby_client.Stop(lobby_client.current_time_ms() + 10U);
            }
        }

        // (e) & (f-Client) Disconnected-slot replay on Client across multiple Step()
        //     ticks, slot-reuse journal reset (vacate->reoccupy AND direct name
        //     change while occupied), and Client inbound overflow protection.
        {
            auto raw_host = MpUdpTransport::Bind(
                MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
            Check(raw_host.has_value(), "raw_host binds for Client replay/slot-reuse/overflow tests");
            if (raw_host)
            {
                MpSessionRunner client;
                MpSessionRunnerClientConfig c_cfg{};
                c_cfg.host_endpoint = raw_host->bound_endpoint();
                c_cfg.player_name = "WatchClient";
                c_cfg.client_nonce = 7201U;
                c_cfg.auto_ready = false;
                Check(client.StartClient(c_cfg, 100U).has_value(),
                      "WatchClient starts against raw_host");

                std::optional<MpIpv4Endpoint> client_ep;
                for (int round = 0; round < 20 && !client_ep.has_value(); ++round)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    auto dgram = raw_host->TryReceive();
                    if (dgram && dgram->has_value())
                        client_ep = (*dgram)->sender;
                }
                Check(client_ep.has_value(), "raw_host captured WatchClient endpoint");

                if (client_ep)
                {
                    std::uint32_t host_seq = 1U;
                    const auto send_oomp = [&](const MpMessagePayload& payload) -> bool {
                        const auto wire = EncodeMpPacket(MpPacket{
                            .sequence = host_seq++,
                            .payload = payload,
                        });
                        return wire.has_value() && raw_host->SendTo(*client_ep, *wire).has_value();
                    };

                    Check(send_oomp(MpWelcomeMessage{
                              .assigned_slot = 1U,
                              .session_id = 7200U,
                              .echoed_nonce = 7201U,
                              .lobby_name = *MpSanitizedName::From("WatchLobby"),
                          }) &&
                              send_oomp(MakeLobbySnapshot(
                                  7200U, MpLobbyPhase::Lobby, "WatchLobby",
                                  {"SimHost", "WatchClient", "DepartingPeer", ""})) &&
                              send_oomp(MpStartMatchMessage{
                                  .session_id = 7200U,
                                  .match_seed = 72U,
                                  .tick_rate_hz = 60U,
                              }) &&
                              send_oomp(MakeLobbySnapshot(
                                  7200U, MpLobbyPhase::InMatch, "WatchLobby",
                                  {"SimHost", "WatchClient", "DepartingPeer", ""})),
                          "raw_host transitions WatchClient into InMatch with DepartingPeer in slot 2");

                    std::uint32_t c_tick = 1U;
                    std::this_thread::sleep_for(std::chrono::milliseconds{4});
                    Check(client.Step(0.02, MakePose(1U, c_tick++, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "WatchClient ingests handshake into InMatch");
                    Check(client.ViewModel().state == MpSessionState::InMatch &&
                              client.ViewModel().slots[2U].occupied,
                          "WatchClient is InMatch with slot 2 occupied by DepartingPeer");

                    // DepartingPeer sends event_seq=5 (ObjectiveCompleted 0x01) -> accepted once.
                    CoopGameplayEvent peer2_ev5{};
                    peer2_ev5.peer_slot = 2U;
                    peer2_ev5.event_seq = 5U;
                    peer2_ev5.tick = 10U;
                    peer2_ev5.kind = CoopEventKind::ObjectiveCompleted;
                    peer2_ev5.target_index = 1U;
                    peer2_ev5.mask = 0x01U;
                    const auto ev5_wire = EncodeCoopEventBatchPacket(
                        7200U, std::span<const CoopGameplayEvent>(&peer2_ev5, 1U));
                    Check(ev5_wire.has_value() && raw_host->SendTo(*client_ep, *ev5_wire).has_value(),
                          "raw_host relays DepartingPeer seq=5");
                    std::this_thread::sleep_for(std::chrono::milliseconds{4});
                    Check(client.Step(0.02, MakePose(1U, c_tick++, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "WatchClient processes DepartingPeer seq=5");
                    Check(client.DrainReceivedCoopEvents().size() == 1U &&
                              client.shared_objective_mask() == 0x01U,
                          "WatchClient accepted DepartingPeer seq=5 and set mask 0x01");

                    // Slot 2 disconnects.
                    Check(send_oomp(MakeLobbySnapshot(
                              7200U, MpLobbyPhase::InMatch, "WatchLobby",
                              {"SimHost", "WatchClient", "", ""})),
                          "raw_host broadcasts slot 2 disconnect");
                    std::this_thread::sleep_for(std::chrono::milliseconds{4});
                    Check(client.Step(0.02, MakePose(1U, c_tick++, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "WatchClient reconciles slot 2 disconnect");
                    Check(!client.ViewModel().slots[2U].occupied,
                          "WatchClient marks slot 2 unoccupied");

                    // (e) Replay disconnected slot 2 events across 3 consecutive Step() ticks:
                    //     must NOT re-deliver or mutate masks on any tick!
                    CoopGameplayEvent peer2_ev6 = peer2_ev5;
                    peer2_ev6.event_seq = 6U;
                    peer2_ev6.mask = 0x02U;
                    const std::array<CoopGameplayEvent, 2U> disconnected_batch{
                        peer2_ev5, peer2_ev6,
                    };
                    const auto disc_wire = EncodeCoopEventBatchPacket(7200U, disconnected_batch);
                    Check(disc_wire.has_value(), "disconnected-slot replay batch encodes");

                    const std::uint64_t dedup_before = client.Stats().coop_events_deduplicated;
                    bool all_ticks_clean = true;
                    for (int rep = 0; rep < 3; ++rep)
                    {
                        Check(disc_wire.has_value() &&
                                  raw_host->SendTo(*client_ep, *disc_wire).has_value(),
                              "raw_host replays disconnected-slot OOCOOP01");
                        std::this_thread::sleep_for(std::chrono::milliseconds{4});
                        Check(client.Step(0.02, MakePose(1U, c_tick++, 0.0F, 0.0F, 0.0F, 0.0F))
                                  .has_value(),
                              "WatchClient survives disconnected-slot replay tick");
                        if (!client.DrainReceivedCoopEvents().empty() ||
                            client.shared_objective_mask() != 0x01U)
                        {
                            all_ticks_clean = false;
                        }
                    }
                    Check(all_ticks_clean &&
                              client.Stats().coop_events_deduplicated == dedup_before + 6U,
                          "Client drops disconnected-slot OOCOOP01 replays across multiple Step() ticks without re-delivery or mask mutation");

                    // (f-Client part 1) ReplacementPeer takes vacated slot 2 and sends event_seq=1
                    //     in the same Step() as the LobbySnapshot -> journal reset allows seq=1!
                    CoopGameplayEvent repl_ev1{};
                    repl_ev1.peer_slot = 2U;
                    repl_ev1.event_seq = 1U;
                    repl_ev1.tick = 20U;
                    repl_ev1.kind = CoopEventKind::ObjectiveCompleted;
                    repl_ev1.target_index = 2U;
                    repl_ev1.mask = 0x04U;
                    const auto repl_wire = EncodeCoopEventBatchPacket(
                        7200U, std::span<const CoopGameplayEvent>(&repl_ev1, 1U));
                    Check(send_oomp(MakeLobbySnapshot(
                              7200U, MpLobbyPhase::InMatch, "WatchLobby",
                              {"SimHost", "WatchClient", "ReplacementPeer", ""})) &&
                              repl_wire.has_value() &&
                              raw_host->SendTo(*client_ep, *repl_wire).has_value(),
                          "raw_host reoccupies slot 2 with ReplacementPeer and relays seq=1");
                    std::this_thread::sleep_for(std::chrono::milliseconds{4});
                    Check(client.Step(0.02, MakePose(1U, c_tick++, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "WatchClient ingests ReplacementPeer snapshot + seq=1");
                    const auto repl_drained = client.DrainReceivedCoopEvents();
                    Check(repl_drained.size() == 1U &&
                              repl_drained[0U].peer_slot == 2U &&
                              repl_drained[0U].event_seq == 1U &&
                              client.shared_objective_mask() == 0x05U,
                          "Client accepts new peer event_seq=1 after slot vacate and reuse");

                    // (f-Client part 2) ReplacementPeer advances to seq=10, then slot 2 changes
                    //     player_name directly to ThirdPeer (without an intermediate unoccupied
                    //     snapshot!) -> name-change reconciliation clears slot 2 journal so
                    //     ThirdPeer's event_seq=1 is accepted cleanly!
                    CoopGameplayEvent repl_ev10{};
                    repl_ev10.peer_slot = 2U;
                    repl_ev10.event_seq = 10U;
                    repl_ev10.tick = 25U;
                    repl_ev10.kind = CoopEventKind::WeaponShot;
                    repl_ev10.weapon_item_id = 88U;
                    const auto repl10_wire = EncodeCoopEventBatchPacket(
                        7200U, std::span<const CoopGameplayEvent>(&repl_ev10, 1U));
                    Check(repl10_wire.has_value() &&
                              raw_host->SendTo(*client_ep, *repl10_wire).has_value(),
                          "raw_host relays ReplacementPeer seq=10");
                    std::this_thread::sleep_for(std::chrono::milliseconds{4});
                    Check(client.Step(0.02, MakePose(1U, c_tick++, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "WatchClient accepts ReplacementPeer seq=10");
                    Check(client.DrainReceivedCoopEvents().size() == 1U,
                          "ReplacementPeer advanced slot 2 journal high-water to seq=10");

                    CoopGameplayEvent third_ev1{};
                    third_ev1.peer_slot = 2U;
                    third_ev1.event_seq = 1U;
                    third_ev1.tick = 30U;
                    third_ev1.kind = CoopEventKind::CheckpointSynced;
                    third_ev1.mask = 0x10U;
                    const auto third_wire = EncodeCoopEventBatchPacket(
                        7200U, std::span<const CoopGameplayEvent>(&third_ev1, 1U));
                    Check(send_oomp(MakeLobbySnapshot(
                              7200U, MpLobbyPhase::InMatch, "WatchLobby",
                              {"SimHost", "WatchClient", "ThirdPeer", ""})) &&
                              third_wire.has_value() &&
                              raw_host->SendTo(*client_ep, *third_wire).has_value(),
                          "raw_host switches slot 2 name directly to ThirdPeer and relays seq=1");
                    std::this_thread::sleep_for(std::chrono::milliseconds{4});
                    Check(client.Step(0.02, MakePose(1U, c_tick++, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "WatchClient reconciles direct name change and ingests ThirdPeer seq=1");
                    const auto third_drained = client.DrainReceivedCoopEvents();
                    Check(third_drained.size() == 1U &&
                              third_drained[0U].peer_slot == 2U &&
                              third_drained[0U].event_seq == 1U &&
                              client.shared_checkpoint_mask() == 0x10U,
                          "Client resets slot journal on direct occupied player_name change and accepts seq=1");

                    // Client inbound queue overflow protection: fill 128 inbound slots from Host
                    // slot 0 + send 129th ObjectiveCompleted(mask=0x20, seq=328) without draining.
                    std::uint32_t ov_seq = 200U;
                    for (std::size_t pkt_i = 0U; pkt_i < 8U; ++pkt_i)
                    {
                        std::array<CoopGameplayEvent, kMpCoopMaxEventsPerPacket> fill_batch{};
                        for (std::size_t k = 0U; k < fill_batch.size(); ++k)
                        {
                            fill_batch[k].peer_slot = 0U;
                            fill_batch[k].event_seq = ov_seq++;
                            fill_batch[k].tick = 40U + static_cast<std::uint32_t>(pkt_i * 16U + k);
                            fill_batch[k].kind = CoopEventKind::WeaponShot;
                            fill_batch[k].weapon_item_id = 12U;
                        }
                        const auto w = EncodeCoopEventBatchPacket(7200U, fill_batch);
                        Check(w.has_value() && raw_host->SendTo(*client_ep, *w).has_value(),
                              "raw_host sends Client inbound fill batch");
                    }
                    CoopGameplayEvent overflow_obj{};
                    overflow_obj.peer_slot = 0U;
                    overflow_obj.event_seq = ov_seq;
                    overflow_obj.tick = 200U;
                    overflow_obj.kind = CoopEventKind::ObjectiveCompleted;
                    overflow_obj.target_index = 9U;
                    overflow_obj.mask = 0x20U;
                    const auto ov_obj_wire = EncodeCoopEventBatchPacket(
                        7200U, std::span<const CoopGameplayEvent>(&overflow_obj, 1U));
                    Check(ov_obj_wire.has_value() &&
                              raw_host->SendTo(*client_ep, *ov_obj_wire).has_value(),
                          "raw_host sends 129th ObjectiveCompleted while Client inbound queue fills");
                    std::this_thread::sleep_for(std::chrono::milliseconds{5});
                    Check(client.Step(0.02, MakePose(1U, c_tick++, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "WatchClient handles inbound queue overflow cleanly");
                    Check(client.Stats().coop_events_dropped_overflow == 1U &&
                              (client.shared_objective_mask() & 0x20U) == 0U,
                          "Client inbound overflow increments coop_events_dropped_overflow without mutating shared_objective_mask");
                    Check(client.DrainReceivedCoopEvents().size() ==
                              kMpSessionRunnerMaxInboundCoopEvents,
                          "Client inbound queue holds exact 128 events before drain");

                    // After draining, retransmitting the exact overflow-dropped seq succeeds!
                    Check(ov_obj_wire.has_value() &&
                              raw_host->SendTo(*client_ep, *ov_obj_wire).has_value(),
                          "raw_host retransmits overflow-dropped ObjectiveCompleted after drain");
                    std::this_thread::sleep_for(std::chrono::milliseconds{4});
                    Check(client.Step(0.02, MakePose(1U, c_tick++, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                          "WatchClient ingests retransmitted event after drain");
                    const auto after_drain = client.DrainReceivedCoopEvents();
                    Check(after_drain.size() == 1U &&
                              after_drain[0U].event_seq == overflow_obj.event_seq &&
                              (client.shared_objective_mask() & 0x20U) == 0x20U,
                          "Client overflow drop did not poison journal; retransmit succeeds after drain");
                }
                client.Stop(client.current_time_ms() + 10U);
            }
        }

        // (f-Host) Host Welcome slot-reuse cleanup: peer 1 joins slot 1, disconnects,
        //     peer 2 is welcomed into the same slot 1, enters InMatch, and sends seq=1.
        {
            MpSessionRunner reuse_host;
            MpSessionRunnerHostConfig rh_cfg{};
            rh_cfg.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
            rh_cfg.session_id = 7300U;
            rh_cfg.lobby_name = "HostReuseTest";
            rh_cfg.host_player_name = "ReuseHost";
            rh_cfg.match_seed = 73U;
            rh_cfg.tick_rate_hz = 60U;
            rh_cfg.auto_start_when_ready = true;
            rh_cfg.min_players_to_auto_start = 2U;

            Check(reuse_host.StartHost(rh_cfg, 100U).has_value(),
                  "reuse_host binds for Host slot-reuse Welcome test");

            auto raw_first = MpUdpTransport::Bind(
                MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
            auto raw_second = MpUdpTransport::Bind(
                MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
            Check(raw_first.has_value() && raw_second.has_value(),
                  "raw_first and raw_second sockets bind");

            if (raw_first && raw_second)
            {
                const auto h1 = EncodeMpPacket(MpPacket{
                    .sequence = 1U,
                    .payload = MpHelloMessage{
                        .player_name = *MpSanitizedName::From("FirstJoiner"),
                        .client_nonce = 7301U,
                    },
                });
                Check(h1.has_value() &&
                          raw_first->SendTo(reuse_host.bound_endpoint(), *h1).has_value(),
                      "raw_first sends Hello");

                std::uint8_t first_slot = 0U;
                bool first_welcomed = false;
                std::uint32_t r_tick = 1U;
                for (int round = 0; round < 30 && !first_welcomed; ++round)
                {
                    Check(reuse_host.Step(0.02, MakePose(0U, r_tick++, 0.0F, 0.0F, 0.0F, 0.0F))
                              .has_value(),
                          "reuse_host Step welcomes raw_first");
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    for (int r = 0; r < 8; ++r)
                    {
                        auto dgram = raw_first->TryReceive();
                        if (!dgram || !dgram->has_value())
                            break;
                        const auto pkt = DecodeMpPacket((*dgram)->bytes);
                        if (pkt)
                        {
                            if (const auto* w = std::get_if<MpWelcomeMessage>(&pkt->payload))
                            {
                                first_slot = w->assigned_slot;
                                first_welcomed = true;
                            }
                        }
                    }
                }
                Check(first_welcomed && first_slot == 1U, "raw_first assigned slot 1");

                // raw_first disconnects, freeing slot 1.
                const auto disc = EncodeMpPacket(MpPacket{
                    .sequence = 2U,
                    .payload = MpDisconnectMessage{
                        .session_id = 7300U,
                        .slot_index = first_slot,
                        .reason = MpDisconnectReason::Requested,
                    },
                });
                Check(disc.has_value() &&
                          raw_first->SendTo(reuse_host.bound_endpoint(), *disc).has_value(),
                      "raw_first sends Disconnect");
                std::this_thread::sleep_for(std::chrono::milliseconds{4});
                Check(reuse_host.Step(0.02, MakePose(0U, r_tick++, 0.0F, 0.0F, 0.0F, 0.0F))
                          .has_value(),
                      "reuse_host processes raw_first Disconnect");
                Check(reuse_host.ViewModel().connected_count == 1U,
                      "reuse_host freed slot 1 after raw_first Disconnect");

                // raw_second takes the exact same slot 1, readies up, and sends event_seq=1.
                const auto h2 = EncodeMpPacket(MpPacket{
                    .sequence = 1U,
                    .payload = MpHelloMessage{
                        .player_name = *MpSanitizedName::From("SecondJoiner"),
                        .client_nonce = 7302U,
                    },
                });
                Check(h2.has_value() &&
                          raw_second->SendTo(reuse_host.bound_endpoint(), *h2).has_value(),
                      "raw_second sends Hello");

                std::uint8_t second_slot = 0U;
                bool second_welcomed = false;
                for (int round = 0; round < 30 && !second_welcomed; ++round)
                {
                    Check(reuse_host.Step(0.02, MakePose(0U, r_tick++, 0.0F, 0.0F, 0.0F, 0.0F))
                              .has_value(),
                          "reuse_host Step welcomes raw_second");
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    for (int r = 0; r < 8; ++r)
                    {
                        auto dgram = raw_second->TryReceive();
                        if (!dgram || !dgram->has_value())
                            break;
                        const auto pkt = DecodeMpPacket((*dgram)->bytes);
                        if (pkt)
                        {
                            if (const auto* w = std::get_if<MpWelcomeMessage>(&pkt->payload))
                            {
                                second_slot = w->assigned_slot;
                                second_welcomed = true;
                            }
                        }
                    }
                }
                Check(second_welcomed && second_slot == first_slot,
                      "raw_second reuses exact vacated slot 1 via Host Welcome");

                const auto r2 = EncodeMpPacket(MpPacket{
                    .sequence = 2U,
                    .payload = MpSetReadyMessage{
                        .session_id = 7300U,
                        .slot_index = second_slot,
                        .ready = true,
                    },
                });
                Check(r2.has_value() &&
                          raw_second->SendTo(reuse_host.bound_endpoint(), *r2).has_value(),
                      "raw_second sends SetReady");
                for (int round = 0; round < 20; ++round)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    Check(reuse_host.Step(0.02, MakePose(0U, r_tick++, 0.0F, 0.0F, 0.0F, 0.0F))
                              .has_value(),
                          "reuse_host advances to InMatch with raw_second");
                    if (reuse_host.ViewModel().state == MpSessionState::InMatch)
                        break;
                }
                Check(reuse_host.ViewModel().state == MpSessionState::InMatch,
                      "reuse_host entered InMatch with raw_second");

                CoopGameplayEvent second_ev1{};
                second_ev1.peer_slot = second_slot;
                second_ev1.event_seq = 1U;
                second_ev1.tick = 50U;
                second_ev1.kind = CoopEventKind::ObjectiveCompleted;
                second_ev1.target_index = 4U;
                second_ev1.mask = 0x01U;
                const auto s2_wire = EncodeCoopEventBatchPacket(
                    7300U, std::span<const CoopGameplayEvent>(&second_ev1, 1U));
                Check(s2_wire.has_value() &&
                          raw_second->SendTo(reuse_host.bound_endpoint(), *s2_wire).has_value(),
                      "raw_second sends event_seq=1 on reused slot 1");
                std::this_thread::sleep_for(std::chrono::milliseconds{4});
                Check(reuse_host.Step(0.02, MakePose(0U, r_tick++, 0.0F, 0.0F, 0.0F, 0.0F))
                          .has_value(),
                      "reuse_host processes raw_second event_seq=1");
                const auto s2_drained = reuse_host.DrainReceivedCoopEvents();
                Check(s2_drained.size() == 1U &&
                          s2_drained[0U].peer_slot == second_slot &&
                          s2_drained[0U].event_seq == 1U &&
                          reuse_host.shared_objective_mask() == 0x01U,
                      "Host accepts event_seq=1 cleanly on Welcome-reused slot");
            }
            reuse_host.Stop(reuse_host.current_time_ms() + 10U);
        }

        // (g) Single-peer flood cap leaves relay headroom for a second peer's
        //     ObjectiveCompleted event, increments coop_events_dropped_overflow,
        //     and does NOT mutate masks or poison CoopEventJournal for dropped events.
        {
            MpSessionRunner flood_host;
            MpSessionRunner honest_client;

            MpSessionRunnerHostConfig fh_cfg{};
            fh_cfg.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
            fh_cfg.session_id = 7400U;
            fh_cfg.lobby_name = "FloodFairness";
            fh_cfg.host_player_name = "FairHost";
            fh_cfg.match_seed = 74U;
            fh_cfg.tick_rate_hz = 60U;
            fh_cfg.auto_start_when_ready = true;
            fh_cfg.min_players_to_auto_start = 3U;

            Check(flood_host.StartHost(fh_cfg, 100U).has_value(),
                  "flood_host starts for single-peer flood fairness test");

            MpSessionRunnerClientConfig hc_cfg{};
            hc_cfg.host_endpoint = flood_host.bound_endpoint();
            hc_cfg.player_name = "HonestPeer";
            hc_cfg.client_nonce = 7401U;
            hc_cfg.auto_ready = true;
            Check(honest_client.StartClient(hc_cfg, 100U).has_value(),
                  "honest_client starts");

            auto raw_flooder = MpUdpTransport::Bind(
                MpUdpTransportOptions{.bind_endpoint = MpIpv4Endpoint::Loopback(0U)});
            Check(raw_flooder.has_value(), "raw_flooder socket binds");

            if (raw_flooder)
            {
                const auto f_hello = EncodeMpPacket(MpPacket{
                    .sequence = 1U,
                    .payload = MpHelloMessage{
                        .player_name = *MpSanitizedName::From("FloodPeer"),
                        .client_nonce = 7402U,
                    },
                });
                Check(f_hello.has_value() &&
                          raw_flooder->SendTo(flood_host.bound_endpoint(), *f_hello).has_value(),
                      "raw_flooder sends Hello");

                std::uint8_t flood_slot = 0U;
                bool flood_welcomed = false;
                bool flood_ready_sent = false;
                bool flood_in_match = false;
                std::uint32_t f_tick = 1U;
                for (int round = 0; round < 40; ++round)
                {
                    ++f_tick;
                    Check(flood_host.Step(0.02, MakePose(0U, f_tick, 0.0F, 0.0F, 0.0F, 0.0F))
                              .has_value(),
                          "flood_host handshake Step succeeds");
                    Check(honest_client.Step(0.02, MakePose(1U, f_tick, 2.0F, 0.0F, 0.0F, 0.0F))
                              .has_value(),
                          "honest_client handshake Step succeeds");
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                    for (int r = 0; r < 8; ++r)
                    {
                        auto dgram = raw_flooder->TryReceive();
                        if (!dgram || !dgram->has_value())
                            break;
                        const auto pkt = DecodeMpPacket((*dgram)->bytes);
                        if (pkt)
                        {
                            if (const auto* w = std::get_if<MpWelcomeMessage>(&pkt->payload))
                            {
                                flood_slot = w->assigned_slot;
                                flood_welcomed = true;
                            }
                        }
                    }
                    if (flood_welcomed && !flood_ready_sent)
                    {
                        const auto f_ready = EncodeMpPacket(MpPacket{
                            .sequence = 2U,
                            .payload = MpSetReadyMessage{
                                .session_id = 7400U,
                                .slot_index = flood_slot,
                                .ready = true,
                            },
                        });
                        Check(f_ready.has_value() &&
                                  raw_flooder->SendTo(flood_host.bound_endpoint(), *f_ready)
                                      .has_value(),
                              "raw_flooder sends SetReady");
                        flood_ready_sent = true;
                    }
                    if (flood_host.ViewModel().state == MpSessionState::InMatch &&
                        honest_client.ViewModel().state == MpSessionState::InMatch &&
                        flood_host.ViewModel().connected_count == 3U)
                    {
                        flood_in_match = true;
                        break;
                    }
                }
                const std::uint8_t honest_slot = honest_client.ViewModel().local_slot;
                Check(flood_welcomed && flood_in_match &&
                          flood_slot != 0U && honest_slot != 0U && flood_slot != honest_slot,
                      "flood_host, honest_client, and raw_flooder entered InMatch on distinct slots");

                // Drain any pending handshake datagrams on raw_flooder before the flood tick.
                for (int r = 0; r < 16; ++r)
                {
                    auto dgram = raw_flooder->TryReceive();
                    if (!dgram || !dgram->has_value())
                        break;
                }
                (void)flood_host.DrainReceivedCoopEvents();

                // FloodPeer blasts 5 x 16 = 80 WeaponShot events (seq 1..80) + 1 ObjectiveCompleted
                // (seq 81, mask 0x04) = 81 events in ONE Host tick (17 above the 64-event per-peer cap).
                std::uint32_t flood_seq = 1U;
                for (std::size_t pkt_i = 0U; pkt_i < 5U; ++pkt_i)
                {
                    std::array<CoopGameplayEvent, kMpCoopMaxEventsPerPacket> flood_batch{};
                    for (std::size_t k = 0U; k < flood_batch.size(); ++k)
                    {
                        flood_batch[k].peer_slot = flood_slot;
                        flood_batch[k].event_seq = flood_seq++;
                        flood_batch[k].tick = f_tick + static_cast<std::uint32_t>(pkt_i * 16U + k);
                        flood_batch[k].kind = CoopEventKind::WeaponShot;
                        flood_batch[k].weapon_item_id = 55U;
                    }
                    const auto w = EncodeCoopEventBatchPacket(7400U, flood_batch);
                    Check(w.has_value() &&
                              raw_flooder->SendTo(flood_host.bound_endpoint(), *w).has_value(),
                          "raw_flooder blasts flood batch");
                }
                CoopGameplayEvent flood_dropped_obj{};
                flood_dropped_obj.peer_slot = flood_slot;
                flood_dropped_obj.event_seq = flood_seq; // 81
                flood_dropped_obj.tick = f_tick + 100U;
                flood_dropped_obj.kind = CoopEventKind::ObjectiveCompleted;
                flood_dropped_obj.target_index = 7U;
                flood_dropped_obj.mask = 0x04U;
                const auto flood_obj_wire = EncodeCoopEventBatchPacket(
                    7400U, std::span<const CoopGameplayEvent>(&flood_dropped_obj, 1U));
                Check(flood_obj_wire.has_value() &&
                          raw_flooder->SendTo(flood_host.bound_endpoint(), *flood_obj_wire)
                              .has_value(),
                      "raw_flooder sends 81st event (ObjectiveCompleted 0x04) over per-peer cap");

                // In the SAME tick, HonestPeer queues and sends ObjectiveCompleted(0x08).
                CoopGameplayEvent honest_obj{};
                honest_obj.tick = f_tick + 1U;
                honest_obj.kind = CoopEventKind::ObjectiveCompleted;
                honest_obj.target_index = 8U;
                honest_obj.mask = 0x08U;
                Check(honest_client.QueueLocalCoopEvent(honest_obj).has_value(),
                      "honest_client queues ObjectiveCompleted(0x08)");
                ++f_tick;
                Check(honest_client.Step(0.02, MakePose(honest_slot, f_tick, 2.0F, 0.0F, 0.0F, 0.0F))
                          .has_value(),
                      "honest_client transmits ObjectiveCompleted(0x08)");

                // Host steps ONCE to ingest all 7 OOCOOP01 datagrams and flush relay queue.
                std::this_thread::sleep_for(std::chrono::milliseconds{5});
                Check(flood_host.Step(0.02, MakePose(0U, f_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                      "flood_host processes flood + honest ObjectiveCompleted in one tick");

                const auto host_drained = flood_host.DrainReceivedCoopEvents();
                bool host_got_honest_obj = false;
                bool host_got_dropped_flood_obj = false;
                for (const auto& ev : host_drained)
                {
                    if (ev.peer_slot == honest_slot &&
                        ev.kind == CoopEventKind::ObjectiveCompleted &&
                        ev.mask == 0x08U)
                    {
                        host_got_honest_obj = true;
                    }
                    if (ev.peer_slot == flood_slot &&
                        ev.event_seq == flood_dropped_obj.event_seq)
                    {
                        host_got_dropped_flood_obj = true;
                    }
                }
                Check(flood_host.Stats().coop_events_dropped_overflow == 17U &&
                          host_drained.size() == kMpSessionRunnerMaxPerPeerRelayCoopEvents + 1U &&
                          host_got_honest_obj && !host_got_dropped_flood_obj &&
                          flood_host.shared_objective_mask() == 0x08U,
                      "Host per-peer flood cap drops 17 excess events without mask divergence while preserving headroom for HonestPeer ObjectiveCompleted(0x08)");

                // Verify Host actually relayed HonestPeer's ObjectiveCompleted(0x08) over UDP!
                std::this_thread::sleep_for(std::chrono::milliseconds{4});
                bool relayed_honest_obj = false;
                for (int r = 0; r < 16; ++r)
                {
                    auto dgram = raw_flooder->TryReceive();
                    if (!dgram || !dgram->has_value())
                        break;
                    const auto decoded = DecodeCoopEventBatchPacket((*dgram)->bytes);
                    if (!decoded)
                        continue;
                    for (const auto& ev : decoded->EventsSpan())
                    {
                        if (ev.peer_slot == honest_slot &&
                            ev.kind == CoopEventKind::ObjectiveCompleted &&
                            ev.mask == 0x08U)
                        {
                            relayed_honest_obj = true;
                        }
                    }
                }
                Check(relayed_honest_obj,
                      "Host relayed HonestPeer ObjectiveCompleted(0x08) to other peers despite single-peer flood");

                // Next tick (after relay flush & inbound drain): retransmitting FloodPeer's
                // previously overflow-dropped seq=81 succeeds cleanly (journal was NOT poisoned).
                Check(flood_obj_wire.has_value() &&
                          raw_flooder->SendTo(flood_host.bound_endpoint(), *flood_obj_wire)
                              .has_value(),
                      "raw_flooder retransmits overflow-dropped seq=81 on next tick");
                std::this_thread::sleep_for(std::chrono::milliseconds{4});
                ++f_tick;
                Check(flood_host.Step(0.02, MakePose(0U, f_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                      "flood_host ingests retransmitted seq=81 on next tick");
                const auto retransmit_drain = flood_host.DrainReceivedCoopEvents();
                Check(retransmit_drain.size() == 1U &&
                          retransmit_drain[0U].peer_slot == flood_slot &&
                          retransmit_drain[0U].event_seq == flood_dropped_obj.event_seq &&
                          flood_host.shared_objective_mask() == 0x0CU,
                      "Host overflow drop did not mark seq=81 accepted in journal; retransmit succeeds next tick");
            }

            honest_client.Stop(honest_client.current_time_ms() + 10U);
            flood_host.Stop(flood_host.current_time_ms() + 10U);
        }
    }

    // -------------------------------------------------------------------------
    // Manual lobby ready gating (SetReady + can_start_match + RequestStartMatch)
    // -------------------------------------------------------------------------
    {
        MpSessionRunner stopped;
        Check(stopped.SetReady(true, 10U).error() == MpSessionRunnerError::NotRunning,
              "SetReady fails closed with NotRunning when runner is stopped");

        MpSessionRunner manual_host;
        MpSessionRunner manual_client;

        MpSessionRunnerHostConfig mh_cfg{};
        mh_cfg.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
        mh_cfg.session_id = 7777U;
        mh_cfg.lobby_name = "ManualLobby";
        mh_cfg.host_player_name = "ManualHost";
        mh_cfg.match_seed = 777U;
        mh_cfg.tick_rate_hz = 60U;
        mh_cfg.auto_start_when_ready = false;

        Check(manual_host.StartHost(mh_cfg, 200U).has_value(),
              "manual_host starts with auto_start_when_ready=false");
        Check(manual_host.SetReady(true, 199U).error() == MpSessionRunnerError::ClockRegression,
              "SetReady rejects backward clock timestamps with ClockRegression");
        Check(!manual_host.ViewModel().can_start_match &&
                  !manual_host.ViewModel().slots[0U].ready,
              "manual_host starts unready and cannot start match yet");

        MpSessionRunnerClientConfig mc_cfg{};
        mc_cfg.host_endpoint = manual_host.bound_endpoint();
        mc_cfg.player_name = "ManualPeer";
        mc_cfg.client_nonce = 888U;
        mc_cfg.auto_ready = false;
        Check(manual_client.StartClient(mc_cfg, 200U).has_value(),
              "manual_client starts with auto_ready=false");

        // Client still Connecting before Welcome cannot SetReady yet.
        Check(manual_client.SetReady(true, 200U).error() ==
                  MpSessionRunnerError::ControllerFailed,
              "SetReady fails closed with ControllerFailed while client is still Connecting");

        std::uint32_t m_tick = 1U;
        bool both_in_lobby = false;
        for (int round = 0; round < 40; ++round)
        {
            ++m_tick;
            Check(manual_host.Step(0.02, MakePose(0U, m_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "manual_host Step succeeds during lobby join");
            Check(manual_client.Step(0.02, MakePose(1U, m_tick, 1.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "manual_client Step succeeds during lobby join");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            if (manual_host.ViewModel().connected_count == 2U &&
                manual_client.ViewModel().state == MpSessionState::Lobby)
            {
                both_in_lobby = true;
                break;
            }
        }
        Check(both_in_lobby && manual_host.ViewModel().state == MpSessionState::Lobby &&
                  !manual_host.ViewModel().can_start_match,
              "manual host and client join Lobby without auto-readying or auto-starting");

        // Host readies up, client still unready -> can_start_match remains false.
        Check(manual_host.SetReady(true, manual_host.current_time_ms()).has_value(),
              "manual_host SetReady(true) succeeds");
        Check(manual_host.ViewModel().slots[0U].ready &&
                  !manual_host.ViewModel().can_start_match,
              "host ready alone does not satisfy can_start_match while client is unready");

        // Client readies up -> host receives ready and enables can_start_match.
        Check(manual_client.SetReady(true, manual_client.current_time_ms()).has_value(),
              "manual_client SetReady(true) succeeds in Lobby");
        bool ready_synced = false;
        for (int round = 0; round < 30; ++round)
        {
            ++m_tick;
            Check(manual_host.Step(0.02, MakePose(0U, m_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "manual_host Step during ready sync");
            Check(manual_client.Step(0.02, MakePose(1U, m_tick, 1.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "manual_client Step during ready sync");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            if (manual_host.ViewModel().can_start_match)
            {
                ready_synced = true;
                break;
            }
        }
        Check(ready_synced && manual_host.ViewModel().state == MpSessionState::Lobby,
              "client SetReady(true) enables host can_start_match without auto-starting");

        // Client toggles back to unready -> can_start_match clears again.
        Check(manual_client.SetReady(false, manual_client.current_time_ms()).has_value(),
              "manual_client SetReady(false) succeeds");
        bool unready_synced = false;
        for (int round = 0; round < 30; ++round)
        {
            ++m_tick;
            Check(manual_host.Step(0.02, MakePose(0U, m_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "manual_host Step during unready sync");
            Check(manual_client.Step(0.02, MakePose(1U, m_tick, 1.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "manual_client Step during unready sync");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            if (!manual_host.ViewModel().can_start_match)
            {
                unready_synced = true;
                break;
            }
        }
        Check(unready_synced, "client SetReady(false) clears host can_start_match");

        // Client readies again -> host triggers RequestStartMatch -> both enter InMatch.
        Check(manual_client.SetReady(true, manual_client.current_time_ms()).has_value(),
              "manual_client re-readies cleanly");
        bool re_ready_synced = false;
        for (int round = 0; round < 30; ++round)
        {
            ++m_tick;
            Check(manual_host.Step(0.02, MakePose(0U, m_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "manual_host Step during re-ready sync");
            Check(manual_client.Step(0.02, MakePose(1U, m_tick, 1.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "manual_client Step during re-ready sync");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            if (manual_host.ViewModel().can_start_match)
            {
                re_ready_synced = true;
                break;
            }
        }
        Check(re_ready_synced, "host observes can_start_match after client re-readies");
        Check(manual_host.RequestStartMatch(manual_host.current_time_ms()).has_value(),
              "manual_host RequestStartMatch succeeds once all peers are ready");

        bool both_in_match = false;
        for (int round = 0; round < 30; ++round)
        {
            ++m_tick;
            Check(manual_host.Step(0.02, MakePose(0U, m_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "manual_host Step waiting for InMatch");
            Check(manual_client.Step(0.02, MakePose(1U, m_tick, 1.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "manual_client Step waiting for InMatch");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            if (manual_host.ViewModel().state == MpSessionState::InMatch &&
                manual_client.ViewModel().state == MpSessionState::InMatch)
            {
                both_in_match = true;
                break;
            }
        }
        Check(both_in_match,
              "manual RequestStartMatch transitions both host and client to InMatch");

        manual_client.Stop(manual_client.current_time_ms() + 10U);
        manual_host.Stop(manual_host.current_time_ms() + 10U);
    }

    // -------------------------------------------------------------------------
    // 10. OODISC01 LAN/loopback server discovery + non-interference with OOMP0001
    // -------------------------------------------------------------------------
    {
        // Empty targets with broadcast_port=0 returns empty immediately.
        const auto empty_scan = DiscoverLanServers({}, 0U, 20U, 8U);
        Check(empty_scan.empty(),
              "DiscoverLanServers returns empty when no targets or broadcast port given");

        MpSessionRunner disc_host;
        MpSessionRunnerHostConfig dh_cfg{};
        dh_cfg.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
        dh_cfg.session_id = 9191U;
        dh_cfg.lobby_name = "LanDiscoveryHost";
        dh_cfg.host_player_name = "BeaconHost";
        dh_cfg.match_seed = 919U;
        dh_cfg.tick_rate_hz = 60U;
        dh_cfg.auto_start_when_ready = true;
        dh_cfg.min_players_to_auto_start = 2U;

        Check(disc_host.StartHost(dh_cfg, 100U).has_value(),
              "disc_host binds on loopback for OODISC01 discovery test");
        const MpIpv4Endpoint host_ep = disc_host.bound_endpoint();

        // Pump host briefly on a worker thread while DiscoverLanServers runs synchronously.
        std::atomic<bool> stop_pumping{false};
        std::thread host_pumper([&]() {
            std::uint32_t tick = 1U;
            while (!stop_pumping.load(std::memory_order_relaxed))
            {
                (void)disc_host.Step(0.01, MakePose(0U, tick++, 0.0F, 0.0F, 0.0F, 0.0F));
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }
        });

        const std::array<MpIpv4Endpoint, 2U> targets{host_ep, host_ep};
        const auto lobby_found = DiscoverLanServers(targets, 0U, 250U, 8U);
        stop_pumping.store(true, std::memory_order_relaxed);
        host_pumper.join();

        Check(lobby_found.size() == 1U,
              "DiscoverLanServers discovers loopback host and deduplicates duplicate target");
        if (!lobby_found.empty())
        {
            const DiscoveredLanServer& found = lobby_found[0];
            Check(found.endpoint == host_ep &&
                      found.beacon.session_id == 9191U &&
                      found.beacon.game_port == host_ep.port &&
                      found.beacon.connected_count == 1U &&
                      found.beacon.max_slots == kMpMaxSquadSlots &&
                      !found.beacon.in_match &&
                      found.beacon.lobby_name.view() == "LanDiscoveryHost",
                  "discovered lobby beacon carries exact session_id, port, slots, state, and name");
        }
        Check(disc_host.Stats().discovery_probes_answered >= 1U &&
                  disc_host.Stats().lobby_packets_rejected == 0U &&
                  disc_host.Stats().unknown_packets_dropped == 0U,
              "OODISC01 probe answered cleanly without polluting OOMP0001 lobby stats");

        // Join a real client via OOMP0001 and verify match starts cleanly after discovery.
        MpSessionRunner disc_client;
        MpSessionRunnerClientConfig dc_cfg{};
        dc_cfg.host_endpoint = host_ep;
        dc_cfg.player_name = "BrowserJoiner";
        dc_cfg.client_nonce = 9192U;
        dc_cfg.auto_ready = true;
        Check(disc_client.StartClient(dc_cfg, 100U).has_value(),
              "client joins discovered loopback host");

        bool match_started = false;
        std::uint32_t match_tick = 100U;
        for (int round = 0; round < 50; ++round)
        {
            ++match_tick;
            Check(disc_host.Step(0.02, MakePose(0U, match_tick, 0.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "disc_host Step during client join");
            Check(disc_client.Step(0.02, MakePose(1U, match_tick, 2.0F, 0.0F, 0.0F, 0.0F)).has_value(),
                  "disc_client Step during client join");
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            if (disc_host.ViewModel().state == MpSessionState::InMatch &&
                disc_client.ViewModel().state == MpSessionState::InMatch)
            {
                match_started = true;
                break;
            }
        }
        Check(match_started && disc_host.ViewModel().connected_count == 2U,
              "OOMP0001 join and InMatch transition work unaffected after OODISC01 probes");

        // Second discovery pass while InMatch must report connected_count=2 and in_match=true.
        std::atomic<bool> stop_pumping2{false};
        std::thread host_pumper2([&]() {
            std::uint32_t tick = 200U;
            while (!stop_pumping2.load(std::memory_order_relaxed))
            {
                (void)disc_host.Step(0.01, MakePose(0U, tick++, 0.0F, 0.0F, 0.0F, 0.0F));
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }
        });
        const std::array<MpIpv4Endpoint, 1U> single_target{host_ep};
        const auto in_match_found = DiscoverLanServers(single_target, 0U, 250U, 8U);
        stop_pumping2.store(true, std::memory_order_relaxed);
        host_pumper2.join();

        Check(in_match_found.size() == 1U &&
                  in_match_found[0].beacon.connected_count == 2U &&
                  in_match_found[0].beacon.in_match,
              "DiscoverLanServers reflects updated connected_count=2 and in_match=true");

        disc_client.Stop(disc_client.current_time_ms() + 10U);
        disc_host.Stop(disc_host.current_time_ms() + 10U);
    }

    if (g_failures == 0)
        std::cout << "omega_mp_session_runner_tests: all checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
