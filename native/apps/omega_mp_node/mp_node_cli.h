#pragma once

// Project-owned standalone M7 local/LAN UDP multiplayer host & client CLI.
//
// PROVENANCE: Clean-room OpenOmega executable driving MpLobbyController and
// MpUdpTransport across real OS IPv4 UDP sockets. Contains zero retail DNAS or
// PS Rewired references, zero OS socket headers, and zero SDL/app dependencies.

#include "omega/multiplayer/mp_protocol.h"
#include "omega/multiplayer_net/mp_udp_transport.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace omega::mp_node
{
inline constexpr int kExitOk = 0;
inline constexpr int kExitRuntimeFailure = 1;
inline constexpr int kExitUsage = 64;

inline constexpr std::uint32_t kMaxTicks = 10000U;
inline constexpr std::uint32_t kMaxSyncTicks = 120U;
inline constexpr std::uint32_t kMinTimeoutMs = 50U;
inline constexpr std::uint32_t kMaxTimeoutMs =
    omega::multiplayer_net::kMpUdpMaxWaitTimeoutMs;
inline constexpr std::uint32_t kDefaultTimeoutMs = 10000U;

enum class MpNodeRole : std::uint8_t
{
    Host = 1U,
    Join = 2U,
};

struct MpNodeCommand final
{
    bool show_help = false;
    MpNodeRole role = MpNodeRole::Host;
    omega::multiplayer_net::MpIpv4Endpoint bind_endpoint =
        omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U);
    omega::multiplayer_net::MpIpv4Endpoint target_endpoint =
        omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U);
    omega::multiplayer::MpSanitizedName player_name{};
    omega::multiplayer::MpSanitizedName lobby_name{};
    std::uint32_t session_id = 1U;
    std::uint32_t client_nonce = 1U;
    std::uint32_t match_seed = 1U;
    std::uint16_t tick_rate_hz = 60U;
    std::uint8_t expected_clients = 1U;
    std::uint32_t ticks = 1U;
    std::optional<std::uint32_t> sync_ticks{};
    bool coop_events = false;
    std::uint32_t timeout_ms = kDefaultTimeoutMs;
    std::optional<std::filesystem::path> port_file{};
};

struct MpNodeRunSummary final
{
    MpNodeRole role = MpNodeRole::Host;
    std::uint16_t bound_port = 0U;
    std::uint32_t clients_joined = 0U;
    std::uint32_t ticks_exchanged = 0U;
    std::uint64_t packets_sent = 0U;
    std::uint64_t packets_received = 0U;
    std::uint64_t packets_rejected = 0U;
    bool pose_sync_mode = false;
    std::uint32_t sync_ticks = 0U;
    std::uint64_t remote_pose_packets_received = 0U;
    std::uint32_t remote_peer_snapshots = 0U;
    bool coop_events_mode = false;
    std::uint64_t coop_events_sent = 0U;
    std::uint64_t coop_events_received = 0U;
    std::uint32_t shared_objective_mask = 0U;
    bool ok = false;
    std::string_view error_category{};
};

[[nodiscard]] std::expected<MpNodeCommand, std::string> ParseMpNodeArgs(
    std::span<const std::string_view> args);

[[nodiscard]] std::string FormatMpNodeSummaryJson(
    const MpNodeRunSummary& summary);

[[nodiscard]] int RunMpNodeCli(std::span<const std::string_view> args,
    std::ostream& out, std::ostream& err);
} // namespace omega::mp_node
