#include "omega/multiplayer_net/mp_session_runner.h"

#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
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

    if (g_failures == 0)
        std::cout << "omega_mp_session_runner_tests: all checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
