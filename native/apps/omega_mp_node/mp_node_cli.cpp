#include "mp_node_cli.h"

#include "omega/multiplayer/mp_coop_events.h"
#include "omega/multiplayer/mp_lobby_controller.h"
#include "omega/multiplayer/mp_sandbox_sync.h"
#include "omega/multiplayer_net/mp_session_runner.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace omega::mp_node
{
namespace
{
using omega::multiplayer::CoopEventKind;
using omega::multiplayer::CoopGameplayEvent;
using omega::multiplayer::kMpHostPeerId;
using omega::multiplayer::kMpMaxSquadSlots;
using omega::multiplayer::kMpMaxTickRateHz;
using omega::multiplayer::kMpMinTickRateHz;
using omega::multiplayer::kSandboxPoseFlagMoving;
using omega::multiplayer::MpLobbyController;
using omega::multiplayer::MpLobbyPhase;
using omega::multiplayer::MpLobbyViewModel;
using omega::multiplayer::MpLocalInputFrame;
using omega::multiplayer::MpSanitizedName;
using omega::multiplayer::MpSessionLimits;
using omega::multiplayer::MpSessionState;
using omega::multiplayer::SandboxActorPoseFrame;
using omega::multiplayer::WrapSandboxYawRadians;
using omega::multiplayer_net::MpIpv4Endpoint;
using omega::multiplayer_net::MpSessionRunner;
using omega::multiplayer_net::MpSessionRunnerClientConfig;
using omega::multiplayer_net::MpSessionRunnerHostConfig;
using omega::multiplayer_net::MpUdpTransport;
using omega::multiplayer_net::MpUdpTransportOptions;

constexpr std::uint32_t kPollWaitMs = 5U;

[[nodiscard]] constexpr std::string_view RoleName(
    const MpNodeRole role) noexcept
{
    switch (role)
    {
    case MpNodeRole::Host:
        return "host";
    case MpNodeRole::Join:
        return "join";
    }
    return "unknown";
}

[[nodiscard]] bool ParseStrictU32(const std::string_view text,
    const std::uint32_t min_value, const std::uint32_t max_value,
    std::uint32_t& out_value) noexcept
{
    if (text.empty())
        return false;
    if (text.size() > 1U && text[0] == '0')
        return false;

    std::uint32_t value = 0U;
    for (const char ch : text)
    {
        if (ch < '0' || ch > '9')
            return false;
        const std::uint32_t digit = static_cast<std::uint32_t>(ch - '0');
        if (digit > max_value || value > (max_value - digit) / 10U)
            return false;
        value = value * 10U + digit;
    }
    if (value < min_value || value > max_value)
        return false;
    out_value = value;
    return true;
}

[[nodiscard]] bool IsNonLinkRegularType(
    const std::filesystem::file_status status) noexcept
{
    return status.type() == std::filesystem::file_type::regular;
}

[[nodiscard]] bool IsNonLinkDirectoryType(
    const std::filesystem::file_status status) noexcept
{
    return status.type() == std::filesystem::file_type::directory;
}

// Walks every ancestor component of `raw_path` from root downward using
// `symlink_status` without following symlinks or Windows junctions.
[[nodiscard]] bool VerifyPortFilePathChain(
    const std::filesystem::path& raw_path) noexcept
{
    if (raw_path.empty())
        return false;
    const std::filesystem::path filename = raw_path.filename();
    if (filename.empty() || filename == "." || filename == "..")
        return false;

    std::error_code ec;
    std::filesystem::path abs_path = raw_path;
    if (!abs_path.is_absolute())
    {
        const auto cwd = std::filesystem::current_path(ec);
        if (ec)
            return false;
        abs_path = cwd / abs_path;
    }

    std::vector<std::filesystem::path> components;
    try
    {
        for (const auto& part : abs_path.relative_path())
        {
            if (part == "..")
                return false;
            if (!part.empty() && part != ".")
                components.push_back(part);
        }
    }
    catch (...)
    {
        return false;
    }

    if (components.empty())
        return false;

    std::filesystem::path current = abs_path.root_path();
    for (std::size_t i = 0U; i + 1U < components.size(); ++i)
    {
        current /= components[i];
        ec.clear();
        const auto st = std::filesystem::symlink_status(current, ec);
        if (ec || !IsNonLinkDirectoryType(st))
            return false;
    }

    current /= components.back();
    ec.clear();
    const auto leaf_status = std::filesystem::symlink_status(current, ec);
    if (ec)
        return ec == std::errc::no_such_file_or_directory;
    if (leaf_status.type() == std::filesystem::file_type::not_found)
        return true;
    return IsNonLinkRegularType(leaf_status);
}

[[nodiscard]] bool WritePortFileAtomic(
    const std::filesystem::path& path, const std::uint16_t bound_port) noexcept
{
    if (bound_port == 0U || !VerifyPortFilePathChain(path))
        return false;

    try
    {
        static std::atomic<std::uint64_t> counter{0U};
        const std::uint64_t stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const std::uint64_t seq =
            counter.fetch_add(1U, std::memory_order_relaxed);
        std::filesystem::path temp_path = path;
        temp_path +=
            ".mpnode.tmp." + std::to_string(stamp) + "." + std::to_string(seq);

        std::error_code ec;
        const auto temp_st = std::filesystem::symlink_status(temp_path, ec);
        if (!ec && temp_st.type() != std::filesystem::file_type::not_found)
            return false;

        const std::string payload = std::to_string(bound_port) + "\n";
        {
            std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
            if (!out)
                return false;
            out.write(payload.data(),
                static_cast<std::streamsize>(payload.size()));
            out.flush();
            if (!out.good())
            {
                out.close();
                std::error_code rm_ec;
                std::filesystem::remove(temp_path, rm_ec);
                return false;
            }
        }

        if (!VerifyPortFilePathChain(path))
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            return false;
        }

        ec.clear();
        std::filesystem::rename(temp_path, path, ec);
        if (ec)
        {
            // Fallback replace only when target is verified regular non-link.
            if (!VerifyPortFilePathChain(path))
            {
                std::error_code rm_ec;
                std::filesystem::remove(temp_path, rm_ec);
                return false;
            }
            std::error_code rm_old_ec;
            std::filesystem::remove(path, rm_old_ec);
            ec.clear();
            std::filesystem::rename(temp_path, path, ec);
            if (ec)
            {
                std::error_code rm_tmp_ec;
                std::filesystem::remove(temp_path, rm_tmp_ec);
                return false;
            }
        }
        return true;
    }
    catch (...)
    {
        return false;
    }
}

[[nodiscard]] std::uint64_t ElapsedMonotonicMs(
    const std::chrono::steady_clock::time_point start,
    std::uint64_t& last_now_ms) noexcept
{
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - start)
            .count();
    const std::uint64_t candidate =
        elapsed > 0 ? static_cast<std::uint64_t>(elapsed) + 1U : 1U;
    if (candidate > last_now_ms)
        last_now_ms = candidate;
    return last_now_ms;
}

[[nodiscard]] std::uint64_t TotalRejectedPackets(
    const MpLobbyController& controller,
    const MpUdpTransport& transport) noexcept
{
    const auto vm = controller.ViewModel();
    const auto& ts = transport.stats();
    return vm.stats.packets_rejected + ts.oversized_datagrams_rejected +
           ts.empty_datagrams_rejected + ts.unknown_peer_datagrams_dropped +
           ts.peer_table_full_drops;
}

[[nodiscard]] MpLocalInputFrame BuildDeterministicInput(
    const std::uint32_t sim_tick, const std::uint8_t slot_index) noexcept
{
    const std::uint16_t action_bits = static_cast<std::uint16_t>(
        ((sim_tick & 0x0FFFU) ^ (static_cast<std::uint32_t>(slot_index) << 8U)) |
        1U);
    const std::int16_t move_x =
        static_cast<std::int16_t>(((sim_tick * 137U) % 2048U) - 1024);
    const std::int16_t move_y =
        static_cast<std::int16_t>(((sim_tick * 251U) % 2048U) - 1024);
    return MpLocalInputFrame{
        .sim_tick = sim_tick,
        .action_bits = action_bits,
        .move_x_q12 = move_x,
        .move_y_q12 = move_y,
        .aim_yaw_q12 = static_cast<std::int16_t>(slot_index * 128),
        .aim_pitch_q12 = 0,
    };
}

[[nodiscard]] SandboxActorPoseFrame BuildDeterministicPose(
    const std::uint32_t tick, const std::uint8_t slot_index) noexcept
{
    const float t = static_cast<float>(tick);
    const float lane = static_cast<float>(slot_index) * 3.0F;
    return SandboxActorPoseFrame{
        .peer_slot = slot_index,
        .tick = tick,
        .pos = {lane + t * 0.25F, static_cast<float>(slot_index) - t * 0.1F, 0.9F},
        .yaw_radians = WrapSandboxYawRadians(t * 0.1F + lane * 0.2F),
        .anim_phase = static_cast<float>(tick % 60U) / 60.0F,
        .hp = 100.0F,
        .flags = kSandboxPoseFlagMoving,
        .objective_mask = (tick >= 2U) ? 1U : 0U,
    };
}

[[nodiscard]] std::uint32_t ComputeOccupiedSlotMask(
    const MpLobbyViewModel& vm) noexcept
{
    std::uint32_t mask = 0U;
    for (std::uint8_t s = 0U; s < kMpMaxSquadSlots; ++s)
    {
        if (vm.slots[s].occupied)
            mask |= (std::uint32_t{1U} << static_cast<std::uint32_t>(s));
    }
    return mask;
}

[[nodiscard]] bool QueueScheduledCoopEventsForTick(
    MpSessionRunner& runner, const std::uint32_t in_match_tick,
    const std::uint8_t local_slot, std::uint64_t& coop_events_sent) noexcept
{
    if (local_slot >= kMpMaxSquadSlots)
        return false;

    const float lane = static_cast<float>(local_slot) * 3.0F;
    if (in_match_tick == 1U)
    {
        const CoopGameplayEvent shot{
            .peer_slot = local_slot,
            .event_seq = 0U,
            .tick = in_match_tick,
            .kind = CoopEventKind::WeaponShot,
            .flags = 0U,
            .weapon_item_id = 1U,
            .target_index = 0U,
            .mask = 0U,
            .vec_a = {lane, 0.0F, 1.4F},
            .vec_b = {1.0F, 0.0F, 0.0F},
            .scalar_a = 0.0F,
            .scalar_b = 0.0F,
        };
        if (!runner.QueueLocalCoopEvent(shot).has_value())
            return false;
        ++coop_events_sent;

        const CoopGameplayEvent toss{
            .peer_slot = local_slot,
            .event_seq = 0U,
            .tick = in_match_tick,
            .kind = CoopEventKind::ThrowableToss,
            .flags = 0U,
            .weapon_item_id = 0U,
            .target_index = 0U,
            .mask = 0U,
            .vec_a = {lane, 0.5F, 1.5F},
            .vec_b = {4.0F, 0.0F, 3.0F},
            .scalar_a = 2.0F,
            .scalar_b = 0.0F,
        };
        if (!runner.QueueLocalCoopEvent(toss).has_value())
            return false;
        ++coop_events_sent;
    }
    else if (in_match_tick == 2U)
    {
        const CoopGameplayEvent objective{
            .peer_slot = local_slot,
            .event_seq = 0U,
            .tick = in_match_tick,
            .kind = CoopEventKind::ObjectiveCompleted,
            .flags = 0U,
            .weapon_item_id = 0U,
            .target_index = static_cast<std::uint32_t>(local_slot),
            .mask = std::uint32_t{1U} << static_cast<std::uint32_t>(local_slot),
            .vec_a = {0.0F, 0.0F, 0.0F},
            .vec_b = {0.0F, 0.0F, 0.0F},
            .scalar_a = 0.0F,
            .scalar_b = 0.0F,
        };
        if (!runner.QueueLocalCoopEvent(objective).has_value())
            return false;
        ++coop_events_sent;
    }
    return true;
}

void PrintUsage(std::ostream& out)
{
    out << "Usage:\n"
        << "  omega_mp_node host --bind <ipv4> --port <0..65535> --name <host>"
        << " --expected-clients <1..3> [--ticks <1..10000>]"
        << " [--sync-ticks <1..120> [--coop-events]]"
        << " [--lobby-name <name>] [--session-id <u32>] [--match-seed <u32>]"
        << " [--tick-rate <1..240>] [--port-file <path>] [--timeout-ms <ms>]\n"
        << "  omega_mp_node join --host <ipv4> --port <1..65535> --name <client>"
        << " [--ticks <1..10000>] [--sync-ticks <1..120> [--coop-events]]"
        << " [--bind <ipv4>] [--nonce <u32>] [--timeout-ms <ms>]\n";
}

[[nodiscard]] MpNodeRunSummary RunHostPoseSync(const MpNodeCommand& cmd)
{
    MpNodeRunSummary summary{};
    summary.role = MpNodeRole::Host;
    summary.pose_sync_mode = true;
    summary.coop_events_mode = cmd.coop_events;

    const std::uint32_t target_sync_ticks = *cmd.sync_ticks;
    const auto start = std::chrono::steady_clock::now();
    std::uint64_t now_ms = 1U;

    MpSessionLimits limits{};
    limits.heartbeat_interval_ms = 500U;
    limits.heartbeat_timeout_ms =
        std::clamp<std::uint64_t>(cmd.timeout_ms, 1000U, 60000U);

    MpSessionRunnerHostConfig cfg{};
    cfg.bind_endpoint = cmd.bind_endpoint;
    cfg.session_id = cmd.session_id;
    cfg.lobby_name = cmd.lobby_name.view();
    cfg.host_player_name = cmd.player_name.view();
    cfg.match_seed = cmd.match_seed;
    cfg.tick_rate_hz = cmd.tick_rate_hz;
    cfg.auto_start_when_ready = true;
    cfg.min_players_to_auto_start =
        static_cast<std::uint8_t>(1U + cmd.expected_clients);
    cfg.interpolation_delay_ms = 0U;
    cfg.session_limits = limits;

    MpSessionRunner runner;
    if (!runner.StartHost(cfg, now_ms))
    {
        summary.error_category = "bind_failed";
        return summary;
    }
    summary.bound_port = runner.bound_endpoint().port;

    if (cmd.port_file.has_value())
    {
        if (!WritePortFileAtomic(*cmd.port_file, summary.bound_port))
        {
            runner.Stop(now_ms);
            summary.error_category = "unsafe_port_file";
            return summary;
        }
    }

    std::uint32_t max_clients_seen = 0U;
    std::uint32_t peak_remote_snapshots = 0U;
    std::uint32_t host_pose_tick = 0U;
    std::uint32_t expected_objective_mask = 0U;
    std::uint32_t expected_slot_count = 0U;
    std::uint64_t coop_events_sent = 0U;
    std::uint64_t coop_events_received = 0U;
    std::array<bool, kMpMaxSquadSlots> expected_remote_slots{};
    std::array<std::uint64_t, kMpMaxSquadSlots> slot_peak_frames{};
    bool match_started = false;

    const auto is_coop_ready = [&]() noexcept -> bool {
        if (!cmd.coop_events)
            return true;
        return coop_events_sent >= 3U &&
               expected_slot_count >= cmd.expected_clients &&
               expected_objective_mask != 0U &&
               (runner.shared_objective_mask() & expected_objective_mask) ==
                   expected_objective_mask &&
               coop_events_received >=
                   static_cast<std::uint64_t>(expected_slot_count) * 2U;
    };

    const auto deadline =
        start + std::chrono::milliseconds(cmd.timeout_ms);

    while (true)
    {
        now_ms = ElapsedMonotonicMs(start, now_ms);
        const auto pre_vm = runner.ViewModel();
        if (pre_vm.state == MpSessionState::InMatch)
        {
            expected_objective_mask |= ComputeOccupiedSlotMask(pre_vm);
            ++host_pose_tick;
            if (cmd.coop_events &&
                !QueueScheduledCoopEventsForTick(
                    runner, host_pose_tick, 0U, coop_events_sent))
            {
                summary.error_category = "coop_event_queue_failed";
                break;
            }
        }

        const SandboxActorPoseFrame local_pose =
            BuildDeterministicPose(host_pose_tick, 0U);
        if (!runner.StepAt(now_ms, local_pose))
        {
            summary.error_category = "session_step_failed";
            break;
        }

        if (cmd.coop_events)
        {
            const auto drained = runner.DrainReceivedCoopEvents();
            coop_events_received += drained.size();
        }

        const auto vm = runner.ViewModel();
        if (vm.connected_count > 1U)
        {
            const std::uint32_t remote_now =
                static_cast<std::uint32_t>(vm.connected_count - 1U);
            if (remote_now > max_clients_seen)
                max_clients_seen = remote_now;
        }

        if (vm.state == MpSessionState::InMatch)
        {
            if (!match_started)
            {
                match_started = true;
                for (std::uint8_t s = 1U; s < kMpMaxSquadSlots; ++s)
                    expected_remote_slots[s] = vm.slots[s].occupied;
            }
            expected_objective_mask |= ComputeOccupiedSlotMask(vm);

            const auto snapshots = runner.RemotePeerSnapshots();
            std::uint32_t active_with_pose = 0U;
            for (const auto& snap : snapshots)
            {
                if (snap.has_pose)
                {
                    ++active_with_pose;
                    if (snap.slot_index < kMpMaxSquadSlots &&
                        snap.pose_frames_received > slot_peak_frames[snap.slot_index])
                    {
                        slot_peak_frames[snap.slot_index] = snap.pose_frames_received;
                    }
                }
            }
            if (active_with_pose > peak_remote_snapshots)
                peak_remote_snapshots = active_with_pose;

            std::uint64_t min_remote_frames = target_sync_ticks;
            expected_slot_count = 0U;
            for (std::uint8_t s = 1U; s < kMpMaxSquadSlots; ++s)
            {
                if (expected_remote_slots[s])
                {
                    ++expected_slot_count;
                    min_remote_frames =
                        std::min(min_remote_frames, slot_peak_frames[s]);
                }
            }

            const std::uint64_t required_packets =
                static_cast<std::uint64_t>(cmd.expected_clients) *
                static_cast<std::uint64_t>(target_sync_ticks);
            const bool pose_sync_ready =
                host_pose_tick >= target_sync_ticks &&
                expected_slot_count >= cmd.expected_clients &&
                peak_remote_snapshots >= cmd.expected_clients &&
                min_remote_frames >= 1U &&
                runner.Stats().pose_packets_received >= required_packets;

            if (vm.connected_count <= 1U)
            {
                if (cmd.coop_events)
                {
                    const auto drained = runner.DrainReceivedCoopEvents();
                    coop_events_received += drained.size();
                }

                if (pose_sync_ready)
                {
                    if (is_coop_ready())
                    {
                        summary.sync_ticks = target_sync_ticks;
                        summary.ticks_exchanged = target_sync_ticks;
                        summary.ok = true;
                        break;
                    }
                    // Pose sync completed, but co-op convergence has not yet
                    // satisfied all invariants; keep polling until the
                    // deadline before failing closed as coop_events_incomplete.
                }
                else
                {
                    summary.error_category = "clients_disconnected_early";
                    break;
                }
            }
        }

        const auto now_tp = std::chrono::steady_clock::now();
        if (now_tp >= deadline)
        {
            if (cmd.coop_events)
            {
                const auto drained = runner.DrainReceivedCoopEvents();
                coop_events_received += drained.size();
            }
            if (cmd.coop_events && match_started && !is_coop_ready())
            {
                summary.error_category = "coop_events_incomplete";
            }
            else
            {
                summary.error_category = "timeout";
            }
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kPollWaitMs));
    }

    if (cmd.coop_events)
    {
        const auto drained = runner.DrainReceivedCoopEvents();
        coop_events_received += drained.size();
        summary.coop_events_sent = coop_events_sent;
        summary.coop_events_received = coop_events_received;
        summary.shared_objective_mask = runner.shared_objective_mask();
    }

    now_ms = ElapsedMonotonicMs(start, now_ms);
    const auto stats = runner.Stats();
    runner.Stop(now_ms);

    summary.clients_joined = max_clients_seen;
    summary.remote_pose_packets_received = stats.pose_packets_received;
    summary.remote_peer_snapshots = peak_remote_snapshots;
    summary.packets_sent = stats.lobby_packets_sent + stats.pose_packets_sent +
                           stats.coop_event_packets_sent;
    summary.packets_received = stats.lobby_packets_received +
                               stats.pose_packets_received +
                               stats.coop_event_packets_received;
    summary.packets_rejected = stats.lobby_packets_rejected +
                               stats.pose_packets_rejected +
                               stats.coop_event_packets_rejected +
                               stats.unknown_packets_dropped;
    return summary;
}

[[nodiscard]] MpNodeRunSummary RunJoinPoseSync(const MpNodeCommand& cmd)
{
    MpNodeRunSummary summary{};
    summary.role = MpNodeRole::Join;
    summary.pose_sync_mode = true;
    summary.coop_events_mode = cmd.coop_events;

    const std::uint32_t target_sync_ticks = *cmd.sync_ticks;
    const auto start = std::chrono::steady_clock::now();
    std::uint64_t now_ms = 1U;

    MpSessionLimits limits{};
    limits.heartbeat_interval_ms = 500U;
    limits.heartbeat_timeout_ms =
        std::clamp<std::uint64_t>(cmd.timeout_ms, 1000U, 60000U);

    MpSessionRunnerClientConfig cfg{};
    cfg.host_endpoint = cmd.target_endpoint;
    cfg.bind_endpoint = cmd.bind_endpoint;
    cfg.player_name = cmd.player_name.view();
    cfg.client_nonce = cmd.client_nonce;
    cfg.auto_ready = true;
    cfg.interpolation_delay_ms = 0U;
    cfg.session_limits = limits;

    MpSessionRunner runner;
    if (!runner.StartClient(cfg, now_ms))
    {
        summary.error_category = "bind_failed";
        return summary;
    }
    summary.bound_port = runner.bound_endpoint().port;

    bool match_entered = false;
    std::uint8_t local_slot = 0U;
    std::uint32_t expected_remote_peers = 1U;
    std::uint32_t expected_objective_mask = 0U;
    std::uint32_t local_pose_tick = 0U;
    std::uint32_t peak_remote_snapshots = 0U;
    std::uint64_t host_frames_received = 0U;
    std::uint64_t coop_events_sent = 0U;
    std::uint64_t coop_events_received = 0U;

    const auto deadline =
        start + std::chrono::milliseconds(cmd.timeout_ms);

    while (true)
    {
        now_ms = ElapsedMonotonicMs(start, now_ms);
        const auto pre_vm = runner.ViewModel();
        if (pre_vm.state == MpSessionState::InMatch)
        {
            if (!match_entered)
            {
                match_entered = true;
                local_slot = pre_vm.local_slot;
                expected_remote_peers =
                    (pre_vm.connected_count > 1U)
                        ? static_cast<std::uint32_t>(pre_vm.connected_count - 1U)
                        : 1U;
                expected_objective_mask |= ComputeOccupiedSlotMask(pre_vm);
            }
            ++local_pose_tick;
            if (cmd.coop_events &&
                !QueueScheduledCoopEventsForTick(
                    runner, local_pose_tick, local_slot, coop_events_sent))
            {
                summary.error_category = "coop_event_queue_failed";
                break;
            }
        }

        const SandboxActorPoseFrame local_pose =
            BuildDeterministicPose(local_pose_tick, local_slot);
        if (!runner.StepAt(now_ms, local_pose))
        {
            summary.error_category = "session_step_failed";
            break;
        }

        if (cmd.coop_events)
        {
            const auto drained = runner.DrainReceivedCoopEvents();
            coop_events_received += drained.size();
        }

        const auto vm = runner.ViewModel();
        if (vm.state == MpSessionState::Disconnected)
        {
            summary.error_category = vm.last_reject_reason.has_value()
                                         ? "rejected_by_host"
                                         : "disconnected_by_host";
            break;
        }

        if (vm.state == MpSessionState::InMatch)
        {
            if (!match_entered)
            {
                match_entered = true;
                local_slot = vm.local_slot;
                expected_remote_peers =
                    (vm.connected_count > 1U)
                        ? static_cast<std::uint32_t>(vm.connected_count - 1U)
                        : 1U;
            }
            expected_objective_mask |= ComputeOccupiedSlotMask(vm);

            const auto snapshots = runner.RemotePeerSnapshots();
            std::uint32_t active_with_pose = 0U;
            for (const auto& snap : snapshots)
            {
                if (snap.has_pose)
                {
                    ++active_with_pose;
                    if (snap.slot_index == 0U &&
                        snap.pose_frames_received > host_frames_received)
                    {
                        host_frames_received = snap.pose_frames_received;
                    }
                }
            }
            if (active_with_pose > peak_remote_snapshots)
                peak_remote_snapshots = active_with_pose;

            const bool coop_ready =
                !cmd.coop_events ||
                (coop_events_sent >= 3U &&
                 expected_objective_mask != 0U &&
                 (runner.shared_objective_mask() & expected_objective_mask) ==
                     expected_objective_mask &&
                 coop_events_received >=
                     static_cast<std::uint64_t>(expected_remote_peers) * 2U);

            // Keep sending a small 3-tick cushion after reaching target_sync_ticks
            // so the host receives and accounts for all client poses before our
            // graceful Disconnect arrives.
            if (local_pose_tick >= target_sync_ticks + 3U &&
                peak_remote_snapshots >= expected_remote_peers &&
                host_frames_received >= target_sync_ticks + 2U &&
                runner.Stats().pose_packets_received >= target_sync_ticks &&
                coop_ready)
            {
                summary.sync_ticks = target_sync_ticks;
                summary.ticks_exchanged = target_sync_ticks;
                summary.ok = true;
                break;
            }
        }

        const auto now_tp = std::chrono::steady_clock::now();
        if (now_tp >= deadline)
        {
            summary.error_category = "timeout";
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kPollWaitMs));
    }

    if (cmd.coop_events)
    {
        const auto drained = runner.DrainReceivedCoopEvents();
        coop_events_received += drained.size();
        summary.coop_events_sent = coop_events_sent;
        summary.coop_events_received = coop_events_received;
        summary.shared_objective_mask = runner.shared_objective_mask();
    }

    now_ms = ElapsedMonotonicMs(start, now_ms);
    const auto stats = runner.Stats();
    runner.Stop(now_ms);

    summary.clients_joined = match_entered ? 1U : 0U;
    summary.remote_pose_packets_received = stats.pose_packets_received;
    summary.remote_peer_snapshots = peak_remote_snapshots;
    summary.packets_sent = stats.lobby_packets_sent + stats.pose_packets_sent +
                           stats.coop_event_packets_sent;
    summary.packets_received = stats.lobby_packets_received +
                               stats.pose_packets_received +
                               stats.coop_event_packets_received;
    summary.packets_rejected = stats.lobby_packets_rejected +
                               stats.pose_packets_rejected +
                               stats.coop_event_packets_rejected +
                               stats.unknown_packets_dropped;
    return summary;
}

[[nodiscard]] MpNodeRunSummary RunHost(const MpNodeCommand& cmd)
{
    MpNodeRunSummary summary{};
    summary.role = MpNodeRole::Host;

    auto transport = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = cmd.bind_endpoint,
        .max_peers = omega::multiplayer_net::kMpUdpMaxPeers,
        .max_receive_batch =
            omega::multiplayer_net::kMpUdpDefaultMaxReceiveBatch,
        .auto_register_inbound_peers = true,
    });
    if (!transport)
    {
        summary.error_category = "bind_failed";
        return summary;
    }
    summary.bound_port = transport->bound_endpoint().port;

    const auto start = std::chrono::steady_clock::now();
    std::uint64_t now_ms = 1U;

    MpSessionLimits limits{};
    limits.heartbeat_interval_ms = 500U;
    limits.heartbeat_timeout_ms =
        std::clamp<std::uint64_t>(cmd.timeout_ms, 1000U, 60000U);

    MpLobbyController controller(limits);
    if (!controller.HostLobby(cmd.session_id, cmd.lobby_name.view(),
            cmd.player_name.view(), now_ms))
    {
        summary.error_category = "host_lobby_failed";
        return summary;
    }
    if (!controller.SetReady(true, now_ms))
    {
        summary.error_category = "host_ready_failed";
        return summary;
    }

    // Publish the OS-assigned port file only after the UDP socket is bound and
    // the Host lobby session is initialized and ready for incoming Hellos.
    if (cmd.port_file.has_value())
    {
        if (!WritePortFileAtomic(*cmd.port_file, summary.bound_port))
        {
            summary.error_category = "unsafe_port_file";
            return summary;
        }
    }

    const std::uint8_t target_players =
        static_cast<std::uint8_t>(1U + cmd.expected_clients);
    bool match_started = false;
    std::uint32_t next_host_tick = 1U;
    std::array<std::uint32_t, kMpMaxSquadSlots> remote_max_tick{};
    std::array<bool, kMpMaxSquadSlots> expected_remote_slots{};
    std::uint32_t max_clients_seen = 0U;

    const auto deadline =
        start + std::chrono::milliseconds(cmd.timeout_ms);

    while (true)
    {
        now_ms = ElapsedMonotonicMs(start, now_ms);
        const auto pumped = transport->PumpController(controller, now_ms);
        if (!pumped)
        {
            summary.error_category = "transport_pump_failed";
            break;
        }

        const auto vm = controller.ViewModel();
        if (vm.connected_count > 1U)
        {
            const std::uint32_t remote_now =
                static_cast<std::uint32_t>(vm.connected_count - 1U);
            if (remote_now > max_clients_seen)
                max_clients_seen = remote_now;
        }

        if (!match_started && vm.state == MpSessionState::Lobby &&
            vm.connected_count == target_players && vm.can_start_match)
        {
            for (std::uint8_t s = 1U; s < kMpMaxSquadSlots; ++s)
                expected_remote_slots[s] = vm.slots[s].occupied;

            if (!controller.StartMatch(
                    cmd.match_seed, cmd.tick_rate_hz, now_ms))
            {
                summary.error_category = "start_match_failed";
                break;
            }
            match_started = true;
            if (!transport->PumpController(controller, now_ms))
            {
                summary.error_category = "transport_pump_failed";
                break;
            }
        }

        if (match_started)
        {
            const auto inputs = controller.DrainReceivedInputs();
            for (const auto& input : inputs)
            {
                if (input.slot_index < kMpMaxSquadSlots &&
                    input.sim_tick > remote_max_tick[input.slot_index])
                {
                    remote_max_tick[input.slot_index] = input.sim_tick;
                }
            }

            std::uint32_t min_remote_tick = cmd.ticks;
            for (std::uint8_t s = 1U; s < kMpMaxSquadSlots; ++s)
            {
                if (expected_remote_slots[s])
                    min_remote_tick = std::min(min_remote_tick, remote_max_tick[s]);
            }

            bool submitted_any = false;
            while (next_host_tick <= cmd.ticks &&
                   next_host_tick <= min_remote_tick + 1U)
            {
                if (!controller.SubmitInput(
                        BuildDeterministicInput(next_host_tick, 0U), now_ms))
                {
                    summary.error_category = "submit_input_failed";
                    break;
                }
                ++next_host_tick;
                submitted_any = true;
            }
            if (!summary.error_category.empty())
                break;

            if (submitted_any)
            {
                if (!transport->PumpController(controller, now_ms))
                {
                    summary.error_category = "transport_pump_failed";
                    break;
                }
            }

            const std::uint32_t host_submitted = next_host_tick - 1U;
            summary.ticks_exchanged = std::min(host_submitted, min_remote_tick);

            // Once all ticks have been exchanged and every client has cleanly
            // disconnected, shut down the host and finish immediately.
            const auto latest_vm = controller.ViewModel();
            if (summary.ticks_exchanged >= cmd.ticks &&
                latest_vm.connected_count <= 1U)
            {
                (void)controller.LeaveLobby(now_ms);
                (void)transport->PumpController(controller, now_ms);
                summary.ok = true;
                break;
            }
        }

        const auto now_tp = std::chrono::steady_clock::now();
        if (now_tp >= deadline)
        {
            (void)controller.LeaveLobby(now_ms);
            (void)transport->PumpController(controller, now_ms);
            summary.error_category = "timeout";
            break;
        }

        const auto remaining_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - now_tp)
                .count();
        const std::uint32_t wait_ms = static_cast<std::uint32_t>(
            std::clamp<std::int64_t>(remaining_ms, 1, kPollWaitMs));
        if (!transport->WaitReadable(wait_ms))
        {
            summary.error_category = "poll_failed";
            break;
        }
    }

    summary.clients_joined = max_clients_seen;
    summary.packets_sent = transport->stats().datagrams_sent;
    summary.packets_received = transport->stats().datagrams_received;
    summary.packets_rejected = TotalRejectedPackets(controller, *transport);
    return summary;
}

[[nodiscard]] MpNodeRunSummary RunJoin(const MpNodeCommand& cmd)
{
    MpNodeRunSummary summary{};
    summary.role = MpNodeRole::Join;

    auto transport = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = cmd.bind_endpoint,
        .max_peers = 4U,
        .max_receive_batch =
            omega::multiplayer_net::kMpUdpDefaultMaxReceiveBatch,
        .auto_register_inbound_peers = false,
    });
    if (!transport)
    {
        summary.error_category = "bind_failed";
        return summary;
    }
    summary.bound_port = transport->bound_endpoint().port;

    if (!transport->RegisterPeer(kMpHostPeerId, cmd.target_endpoint))
    {
        summary.error_category = "register_host_failed";
        return summary;
    }

    const auto start = std::chrono::steady_clock::now();
    std::uint64_t now_ms = 1U;

    MpSessionLimits limits{};
    limits.heartbeat_interval_ms = 500U;
    limits.heartbeat_timeout_ms =
        std::clamp<std::uint64_t>(cmd.timeout_ms, 1000U, 60000U);

    MpLobbyController controller(limits);
    if (!controller.JoinDirect(cmd.player_name.view(), cmd.client_nonce, now_ms))
    {
        summary.error_category = "join_direct_failed";
        return summary;
    }

    bool ready_sent = false;
    bool match_entered = false;
    std::uint8_t local_slot = 0U;
    std::array<bool, kMpMaxSquadSlots> expected_peer_slots{};
    std::array<std::uint32_t, kMpMaxSquadSlots> peer_max_tick{};
    std::uint32_t next_local_tick = 1U;

    const auto deadline =
        start + std::chrono::milliseconds(cmd.timeout_ms);

    while (true)
    {
        now_ms = ElapsedMonotonicMs(start, now_ms);
        const auto pumped = transport->PumpController(controller, now_ms);
        if (!pumped)
        {
            summary.error_category = "transport_pump_failed";
            break;
        }

        const auto vm = controller.ViewModel();
        if (vm.state == MpSessionState::Disconnected)
        {
            summary.error_category = vm.last_reject_reason.has_value()
                                         ? "rejected_by_host"
                                         : "disconnected_by_host";
            break;
        }

        if (vm.state == MpSessionState::Lobby && !ready_sent)
        {
            if (!controller.SetReady(true, now_ms))
            {
                summary.error_category = "client_ready_failed";
                break;
            }
            ready_sent = true;
            if (!transport->PumpController(controller, now_ms))
            {
                summary.error_category = "transport_pump_failed";
                break;
            }
        }

        if (vm.state == MpSessionState::InMatch)
        {
            if (!match_entered)
            {
                match_entered = true;
                local_slot = vm.local_slot;
                for (std::uint8_t s = 0U; s < kMpMaxSquadSlots; ++s)
                {
                    expected_peer_slots[s] =
                        vm.slots[s].occupied && s != local_slot;
                }
                // Host is always slot 0 even if lobby snapshot was minimal.
                if (local_slot != 0U)
                    expected_peer_slots[0U] = true;
            }

            const auto inputs = controller.DrainReceivedInputs();
            for (const auto& input : inputs)
            {
                if (input.slot_index < kMpMaxSquadSlots &&
                    input.slot_index != local_slot &&
                    input.sim_tick > peer_max_tick[input.slot_index])
                {
                    peer_max_tick[input.slot_index] = input.sim_tick;
                }
            }

            std::uint32_t min_peer_tick = cmd.ticks;
            for (std::uint8_t s = 0U; s < kMpMaxSquadSlots; ++s)
            {
                if (expected_peer_slots[s])
                    min_peer_tick = std::min(min_peer_tick, peer_max_tick[s]);
            }

            bool submitted_any = false;
            while (next_local_tick <= cmd.ticks &&
                   next_local_tick <= min_peer_tick + 1U)
            {
                if (!controller.SubmitInput(
                        BuildDeterministicInput(next_local_tick, local_slot),
                        now_ms))
                {
                    summary.error_category = "submit_input_failed";
                    break;
                }
                ++next_local_tick;
                submitted_any = true;
            }
            if (!summary.error_category.empty())
                break;

            if (submitted_any)
            {
                if (!transport->PumpController(controller, now_ms))
                {
                    summary.error_category = "transport_pump_failed";
                    break;
                }
            }

            const std::uint32_t local_submitted = next_local_tick - 1U;
            summary.ticks_exchanged = std::min(local_submitted, min_peer_tick);

            if (summary.ticks_exchanged >= cmd.ticks)
            {
                (void)controller.LeaveLobby(now_ms);
                (void)transport->PumpController(controller, now_ms);
                summary.ok = true;
                break;
            }
        }

        const auto now_tp = std::chrono::steady_clock::now();
        if (now_tp >= deadline)
        {
            (void)controller.LeaveLobby(now_ms);
            (void)transport->PumpController(controller, now_ms);
            summary.error_category = "timeout";
            break;
        }

        const auto remaining_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - now_tp)
                .count();
        const std::uint32_t wait_ms = static_cast<std::uint32_t>(
            std::clamp<std::int64_t>(remaining_ms, 1, kPollWaitMs));
        if (!transport->WaitReadable(wait_ms))
        {
            summary.error_category = "poll_failed";
            break;
        }
    }

    summary.clients_joined = match_entered ? 1U : 0U;
    summary.packets_sent = transport->stats().datagrams_sent;
    summary.packets_received = transport->stats().datagrams_received;
    summary.packets_rejected = TotalRejectedPackets(controller, *transport);
    return summary;
}
} // namespace

std::expected<MpNodeCommand, std::string> ParseMpNodeArgs(
    const std::span<const std::string_view> args)
{
    if (args.empty())
        return std::unexpected(std::string("missing subcommand (host|join)"));

    if (args.size() == 1U && (args[0] == "--help" || args[0] == "-h"))
    {
        MpNodeCommand help_cmd{};
        help_cmd.show_help = true;
        return help_cmd;
    }

    MpNodeCommand cmd{};
    if (args[0] == "host")
    {
        cmd.role = MpNodeRole::Host;
    }
    else if (args[0] == "join")
    {
        cmd.role = MpNodeRole::Join;
    }
    else
    {
        return std::unexpected(std::string("unknown subcommand"));
    }

    const auto default_lobby = MpSanitizedName::From("OpenOmega LAN");
    if (!default_lobby)
        return std::unexpected(std::string("internal default lobby invalid"));
    cmd.lobby_name = *default_lobby;

    bool seen_bind = false;
    bool seen_host = false;
    bool seen_port = false;
    bool seen_name = false;
    bool seen_lobby_name = false;
    bool seen_expected_clients = false;
    bool seen_ticks = false;
    bool seen_sync_ticks = false;
    bool seen_coop_events = false;
    bool seen_port_file = false;
    bool seen_timeout = false;
    bool seen_session_id = false;
    bool seen_nonce = false;
    bool seen_match_seed = false;
    bool seen_tick_rate = false;

    std::string_view bind_ip = "127.0.0.1";
    std::string_view host_ip{};
    std::uint16_t port = 0U;

    auto require_value = [&](const std::size_t idx,
                             std::string_view& out_val) -> bool {
        if (idx + 1U >= args.size())
            return false;
        out_val = args[idx + 1U];
        return true;
    };

    for (std::size_t i = 1U; i < args.size();)
    {
        const std::string_view flag = args[i];
        std::string_view val{};

        if (flag == "--coop-events")
        {
            if (seen_coop_events)
            {
                return std::unexpected(
                    std::string("duplicate --coop-events"));
            }
            seen_coop_events = true;
            cmd.coop_events = true;
            ++i;
            continue;
        }
        else if (flag == "--bind")
        {
            if (seen_bind || !require_value(i, val))
                return std::unexpected(std::string("invalid or duplicate --bind"));
            seen_bind = true;
            bind_ip = val;
        }
        else if (flag == "--host")
        {
            if (cmd.role != MpNodeRole::Join || seen_host ||
                !require_value(i, val))
            {
                return std::unexpected(std::string("invalid or duplicate --host"));
            }
            seen_host = true;
            host_ip = val;
        }
        else if (flag == "--port")
        {
            if (seen_port || !require_value(i, val))
                return std::unexpected(std::string("invalid or duplicate --port"));
            std::uint32_t parsed_port = 0U;
            const std::uint32_t min_port =
                (cmd.role == MpNodeRole::Join) ? 1U : 0U;
            if (!ParseStrictU32(val, min_port, 65535U, parsed_port))
                return std::unexpected(std::string("invalid --port value"));
            seen_port = true;
            port = static_cast<std::uint16_t>(parsed_port);
        }
        else if (flag == "--name")
        {
            if (seen_name || !require_value(i, val))
                return std::unexpected(std::string("invalid or duplicate --name"));
            const auto parsed_name = MpSanitizedName::From(val);
            if (!parsed_name)
                return std::unexpected(std::string("invalid --name value"));
            seen_name = true;
            cmd.player_name = *parsed_name;
        }
        else if (flag == "--lobby-name")
        {
            if (cmd.role != MpNodeRole::Host || seen_lobby_name ||
                !require_value(i, val))
            {
                return std::unexpected(
                    std::string("invalid or duplicate --lobby-name"));
            }
            const auto parsed_lobby = MpSanitizedName::From(val);
            if (!parsed_lobby)
                return std::unexpected(std::string("invalid --lobby-name value"));
            seen_lobby_name = true;
            cmd.lobby_name = *parsed_lobby;
        }
        else if (flag == "--expected-clients")
        {
            if (cmd.role != MpNodeRole::Host || seen_expected_clients ||
                !require_value(i, val))
            {
                return std::unexpected(
                    std::string("invalid or duplicate --expected-clients"));
            }
            std::uint32_t count = 0U;
            if (!ParseStrictU32(
                    val, 1U, static_cast<std::uint32_t>(kMpMaxSquadSlots - 1U),
                    count))
            {
                return std::unexpected(
                    std::string("--expected-clients must be in 1..3"));
            }
            seen_expected_clients = true;
            cmd.expected_clients = static_cast<std::uint8_t>(count);
        }
        else if (flag == "--ticks")
        {
            if (seen_ticks || !require_value(i, val))
                return std::unexpected(std::string("invalid or duplicate --ticks"));
            std::uint32_t ticks = 0U;
            if (!ParseStrictU32(val, 1U, kMaxTicks, ticks))
                return std::unexpected(std::string("--ticks must be in 1..10000"));
            seen_ticks = true;
            cmd.ticks = ticks;
        }
        else if (flag == "--sync-ticks")
        {
            if (seen_sync_ticks || !require_value(i, val))
            {
                return std::unexpected(
                    std::string("invalid or duplicate --sync-ticks"));
            }
            std::uint32_t sync_ticks = 0U;
            if (!ParseStrictU32(val, 1U, kMaxSyncTicks, sync_ticks))
            {
                return std::unexpected(
                    std::string("--sync-ticks must be in 1..120"));
            }
            seen_sync_ticks = true;
            cmd.sync_ticks = sync_ticks;
        }
        else if (flag == "--port-file")
        {
            if (cmd.role != MpNodeRole::Host || seen_port_file ||
                !require_value(i, val) || val.empty())
            {
                return std::unexpected(
                    std::string("invalid or duplicate --port-file"));
            }
            seen_port_file = true;
            cmd.port_file = std::filesystem::path(val);
        }
        else if (flag == "--timeout-ms")
        {
            if (seen_timeout || !require_value(i, val))
            {
                return std::unexpected(
                    std::string("invalid or duplicate --timeout-ms"));
            }
            std::uint32_t timeout_ms = 0U;
            if (!ParseStrictU32(val, kMinTimeoutMs, kMaxTimeoutMs, timeout_ms))
            {
                return std::unexpected(
                    std::string("--timeout-ms must be in 50..60000"));
            }
            seen_timeout = true;
            cmd.timeout_ms = timeout_ms;
        }
        else if (flag == "--session-id")
        {
            if (cmd.role != MpNodeRole::Host || seen_session_id ||
                !require_value(i, val))
            {
                return std::unexpected(
                    std::string("invalid or duplicate --session-id"));
            }
            std::uint32_t session_id = 0U;
            if (!ParseStrictU32(
                    val, 1U, std::numeric_limits<std::uint32_t>::max(),
                    session_id))
            {
                return std::unexpected(std::string("invalid --session-id value"));
            }
            seen_session_id = true;
            cmd.session_id = session_id;
        }
        else if (flag == "--nonce")
        {
            if (cmd.role != MpNodeRole::Join || seen_nonce ||
                !require_value(i, val))
            {
                return std::unexpected(
                    std::string("invalid or duplicate --nonce"));
            }
            std::uint32_t nonce = 0U;
            if (!ParseStrictU32(
                    val, 0U, std::numeric_limits<std::uint32_t>::max(), nonce))
            {
                return std::unexpected(std::string("invalid --nonce value"));
            }
            seen_nonce = true;
            cmd.client_nonce = nonce;
        }
        else if (flag == "--match-seed")
        {
            if (cmd.role != MpNodeRole::Host || seen_match_seed ||
                !require_value(i, val))
            {
                return std::unexpected(
                    std::string("invalid or duplicate --match-seed"));
            }
            std::uint32_t seed = 0U;
            if (!ParseStrictU32(
                    val, 0U, std::numeric_limits<std::uint32_t>::max(), seed))
            {
                return std::unexpected(std::string("invalid --match-seed value"));
            }
            seen_match_seed = true;
            cmd.match_seed = seed;
        }
        else if (flag == "--tick-rate")
        {
            if (cmd.role != MpNodeRole::Host || seen_tick_rate ||
                !require_value(i, val))
            {
                return std::unexpected(
                    std::string("invalid or duplicate --tick-rate"));
            }
            std::uint32_t rate = 0U;
            if (!ParseStrictU32(val, kMpMinTickRateHz, kMpMaxTickRateHz, rate))
            {
                return std::unexpected(std::string("invalid --tick-rate value"));
            }
            seen_tick_rate = true;
            cmd.tick_rate_hz = static_cast<std::uint16_t>(rate);
        }
        else
        {
            return std::unexpected(std::string("unknown option"));
        }
        i += 2U;
    }

    if (seen_coop_events && !seen_sync_ticks)
    {
        return std::unexpected(
            std::string("--coop-events requires --sync-ticks"));
    }
    if (!seen_name)
        return std::unexpected(std::string("--name is required"));
    if (seen_ticks && seen_sync_ticks)
    {
        return std::unexpected(
            std::string("--ticks and --sync-ticks are mutually exclusive"));
    }
    if (!seen_ticks && !seen_sync_ticks)
        return std::unexpected(std::string("--ticks or --sync-ticks is required"));
    if (seen_sync_ticks)
        cmd.ticks = *cmd.sync_ticks;

    if (cmd.role == MpNodeRole::Host)
    {
        if (!seen_expected_clients)
            return std::unexpected(std::string("--expected-clients is required"));
        const auto bind_ep = MpIpv4Endpoint::ParseIpv4(bind_ip, port);
        if (!bind_ep || !bind_ep->IsValidBindAddress())
            return std::unexpected(std::string("invalid --bind IPv4 address"));
        cmd.bind_endpoint = *bind_ep;
    }
    else
    {
        if (!seen_host)
            return std::unexpected(std::string("--host is required"));
        if (!seen_port)
            return std::unexpected(std::string("--port is required"));
        const auto bind_ep = MpIpv4Endpoint::ParseIpv4(bind_ip, 0U);
        if (!bind_ep || !bind_ep->IsValidBindAddress())
            return std::unexpected(std::string("invalid --bind IPv4 address"));
        const auto target_ep = MpIpv4Endpoint::ParseIpv4(host_ip, port);
        if (!target_ep || !target_ep->IsValidSendTarget())
            return std::unexpected(std::string("invalid --host/--port target"));
        cmd.bind_endpoint = *bind_ep;
        cmd.target_endpoint = *target_ep;
    }

    return cmd;
}

std::string FormatMpNodeSummaryJson(const MpNodeRunSummary& summary)
{
    std::ostringstream oss;
    oss << "{"
        << "\"role\":\"" << RoleName(summary.role) << "\","
        << "\"bound_port\":" << summary.bound_port << ","
        << "\"clients_joined\":" << summary.clients_joined << ","
        << "\"ticks_exchanged\":" << summary.ticks_exchanged << ","
        << "\"packets_sent\":" << summary.packets_sent << ","
        << "\"packets_received\":" << summary.packets_received << ","
        << "\"packets_rejected\":" << summary.packets_rejected;
    if (summary.pose_sync_mode)
    {
        oss << ",\"sync_ticks\":" << summary.sync_ticks
            << ",\"remote_pose_packets_received\":"
            << summary.remote_pose_packets_received
            << ",\"remote_peer_snapshots\":" << summary.remote_peer_snapshots;
    }
    oss << ",\"coop_events_mode\":"
        << (summary.coop_events_mode ? "true" : "false")
        << ",\"coop_events_sent\":" << summary.coop_events_sent
        << ",\"coop_events_received\":" << summary.coop_events_received
        << ",\"shared_objective_mask\":" << summary.shared_objective_mask;
    oss << ",\"ok\":" << (summary.ok ? "true" : "false");
    if (!summary.error_category.empty())
        oss << ",\"error\":\"" << summary.error_category << "\"";
    oss << "}\n";
    return oss.str();
}

int RunMpNodeCli(const std::span<const std::string_view> args,
    std::ostream& out, std::ostream& err)
{
    const auto parsed = ParseMpNodeArgs(args);
    if (!parsed)
    {
        err << "omega_mp_node usage error: " << parsed.error() << '\n';
        PrintUsage(err);
        return kExitUsage;
    }

    if (parsed->show_help)
    {
        PrintUsage(out);
        return kExitOk;
    }

    MpNodeRunSummary summary{};
    if (parsed->sync_ticks.has_value())
    {
        summary = (parsed->role == MpNodeRole::Host) ? RunHostPoseSync(*parsed)
                                                     : RunJoinPoseSync(*parsed);
    }
    else
    {
        summary = (parsed->role == MpNodeRole::Host) ? RunHost(*parsed)
                                                     : RunJoin(*parsed);
    }
    out << FormatMpNodeSummaryJson(summary);
    out.flush();
    if (!summary.ok)
    {
        err << "omega_mp_node failed: "
            << (summary.error_category.empty() ? "runtime_error"
                                               : summary.error_category)
            << '\n';
        return kExitRuntimeFailure;
    }
    return kExitOk;
}
} // namespace omega::mp_node
