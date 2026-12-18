#pragma once

// Project-owned live UDP session and actor-pose replication runner (M7).
//
// PROVENANCE: Clean-room OpenOmega coordinator composing MpUdpTransport,
// MpLobbyController, and SandboxPeerPoseHistory so a host and up to 3 clients
// can run real loopback/LAN UDP multiplayer sessions and inspect interpolated
// remote actor poses. Strictly platform-neutral public header: ZERO OS socket
// headers, ZERO SDL headers, ZERO retail DNAS/PS Rewired logic.

#include "omega/multiplayer/mp_coop_events.h"
#include "omega/multiplayer/mp_discovery.h"
#include "omega/multiplayer/mp_lobby_controller.h"
#include "omega/multiplayer/mp_sandbox_sync.h"
#include "omega/multiplayer_net/mp_udp_transport.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace omega::multiplayer_net
{
inline constexpr double kMpSessionRunnerMaxStepDtSeconds = 10.0;
inline constexpr std::uint64_t kMpSessionRunnerDefaultInterpDelayMs = 50U;
inline constexpr std::uint64_t kMpSessionRunnerMinHelloRetryIntervalMs = 10U;
inline constexpr std::uint64_t kMpSessionRunnerMaxHelloRetryIntervalMs = 10000U;
inline constexpr std::uint64_t kMpSessionRunnerDefaultHelloRetryIntervalMs = 100U;
inline constexpr std::uint32_t kMpSessionRunnerMaxHelloAttempts = 600U;
inline constexpr std::uint32_t kMpSessionRunnerDefaultHelloMaxAttempts = 50U;
inline constexpr std::size_t kMpSessionRunnerMaxOutboundCoopEvents = 64U;
inline constexpr std::size_t kMpSessionRunnerMaxInboundCoopEvents = 128U;
inline constexpr std::size_t kMpSessionRunnerMaxRelayCoopEvents = 128U;
// Per-peer pending relay cap on Host: matches kMpSessionRunnerMaxOutboundCoopEvents
// so a single legitimate client burst never self-overflows while capping any one
// flooding peer to half of kMpSessionRunnerMaxRelayCoopEvents, leaving 64 slots
// of relay headroom for other peers.
inline constexpr std::size_t kMpSessionRunnerMaxPerPeerRelayCoopEvents = 64U;
static_assert(kMpSessionRunnerMaxPerPeerRelayCoopEvents >=
              kMpSessionRunnerMaxOutboundCoopEvents);
static_assert(kMpSessionRunnerMaxPerPeerRelayCoopEvents <
              kMpSessionRunnerMaxRelayCoopEvents);

enum class MpSessionRunnerError : std::uint8_t
{
    InvalidConfig = 1U,
    AlreadyRunning,
    NotRunning,
    InvalidDeltaTime,
    ClockRegression,
    InvalidLocalPose,
    InvalidCoopEvent,
    CoopEventQueueFull,
    TransportFailed,
    ControllerFailed,
    AllocationFailed,
};

[[nodiscard]] constexpr std::string_view MpSessionRunnerErrorName(
    const MpSessionRunnerError error) noexcept
{
    switch (error)
    {
    case MpSessionRunnerError::InvalidConfig:
        return "InvalidConfig";
    case MpSessionRunnerError::AlreadyRunning:
        return "AlreadyRunning";
    case MpSessionRunnerError::NotRunning:
        return "NotRunning";
    case MpSessionRunnerError::InvalidDeltaTime:
        return "InvalidDeltaTime";
    case MpSessionRunnerError::ClockRegression:
        return "ClockRegression";
    case MpSessionRunnerError::InvalidLocalPose:
        return "InvalidLocalPose";
    case MpSessionRunnerError::InvalidCoopEvent:
        return "InvalidCoopEvent";
    case MpSessionRunnerError::CoopEventQueueFull:
        return "CoopEventQueueFull";
    case MpSessionRunnerError::TransportFailed:
        return "TransportFailed";
    case MpSessionRunnerError::ControllerFailed:
        return "ControllerFailed";
    case MpSessionRunnerError::AllocationFailed:
        return "AllocationFailed";
    }
    return "Unknown";
}

struct MpSessionRunnerHostConfig final
{
    MpIpv4Endpoint bind_endpoint = MpIpv4Endpoint::Loopback(0U);
    std::uint32_t session_id = 1U;
    std::string_view lobby_name = "OpenOmegaCoop";
    std::string_view host_player_name = "Host";
    std::uint32_t match_seed = 1U;
    std::uint16_t tick_rate_hz = 60U;
    bool auto_start_when_ready = true;
    std::uint8_t min_players_to_auto_start = 2U;
    std::uint64_t interpolation_delay_ms = kMpSessionRunnerDefaultInterpDelayMs;
    omega::multiplayer::MpSessionLimits session_limits{};
};

struct MpSessionRunnerClientConfig final
{
    MpIpv4Endpoint host_endpoint{};
    MpIpv4Endpoint bind_endpoint = MpIpv4Endpoint::Loopback(0U);
    std::string_view player_name = "Client";
    std::uint32_t client_nonce = 1U;
    bool auto_ready = true;
    std::uint64_t interpolation_delay_ms = kMpSessionRunnerDefaultInterpDelayMs;
    omega::multiplayer::MpSessionLimits session_limits{};
    std::uint64_t hello_retry_interval_ms = kMpSessionRunnerDefaultHelloRetryIntervalMs;
    std::uint32_t hello_max_attempts = kMpSessionRunnerDefaultHelloMaxAttempts;
};

struct RemotePeerPoseSnapshot final
{
    std::uint8_t slot_index = 0U;
    bool occupied = false;
    bool has_pose = false;
    omega::multiplayer::MpSanitizedName player_name{};
    omega::multiplayer::SandboxActorPoseFrame latest_pose{};
    omega::multiplayer::SandboxActorPoseFrame interpolated_pose{};
    std::uint64_t last_pose_received_ms = 0U;
    std::uint64_t pose_frames_received = 0U;

    bool operator==(const RemotePeerPoseSnapshot&) const noexcept = default;
};

struct MpSessionRunnerStats final
{
    std::uint64_t lobby_packets_sent = 0U;
    std::uint64_t lobby_packets_received = 0U;
    std::uint64_t lobby_packets_rejected = 0U;
    std::uint64_t pose_packets_sent = 0U;
    std::uint64_t pose_packets_received = 0U;
    std::uint64_t pose_packets_rejected = 0U;
    std::uint64_t pose_frames_stale_or_dropped = 0U;
    std::uint64_t unknown_packets_dropped = 0U;
    std::uint64_t peers_disconnected_cleaned = 0U;
    std::uint64_t hello_retries_sent = 0U;
    std::uint64_t coop_event_packets_sent = 0U;
    std::uint64_t coop_event_packets_received = 0U;
    std::uint64_t coop_event_packets_rejected = 0U;
    std::uint64_t coop_events_deduplicated = 0U;
    std::uint64_t coop_events_dropped_overflow = 0U;
    std::uint64_t discovery_probes_answered = 0U;

    bool operator==(const MpSessionRunnerStats&) const noexcept = default;
};

// Coordinates one live UDP host or client session (OOMP0001 lobby, OOPOSE01
// actor-pose replication, and OOCOOP01 gameplay event replication) with
// bounded remote peer pose rings and event deduplication.
class MpSessionRunner final
{
public:
    MpSessionRunner() noexcept = default;
    ~MpSessionRunner() noexcept;

    MpSessionRunner(const MpSessionRunner&) = delete;
    MpSessionRunner& operator=(const MpSessionRunner&) = delete;
    MpSessionRunner(MpSessionRunner&&) = delete;
    MpSessionRunner& operator=(MpSessionRunner&&) = delete;

    [[nodiscard]] std::expected<void, MpSessionRunnerError> StartHost(
        const MpSessionRunnerHostConfig& config,
        std::uint64_t now_ms = 0U) noexcept;

    [[nodiscard]] std::expected<void, MpSessionRunnerError> StartClient(
        const MpSessionRunnerClientConfig& config,
        std::uint64_t now_ms = 0U) noexcept;

    // Sends graceful Disconnect/LeaveLobby, flushes outbound datagrams once,
    // closes the UDP socket, and clears all remote peer pose histories.
    void Stop(std::uint64_t now_ms) noexcept;

    // Advances the internal monotonic clock by `dt_seconds` (finite, in
    // [0.0, 10.0]), drains inbound lobby + pose datagrams, steps session state,
    // and transmits outbound lobby + local/relayed pose datagrams.
    [[nodiscard]] std::expected<void, MpSessionRunnerError> Step(
        double dt_seconds,
        const omega::multiplayer::SandboxActorPoseFrame& local_pose) noexcept;

    // Deterministic explicit-timestamp variant of Step().
    [[nodiscard]] std::expected<void, MpSessionRunnerError> StepAt(
        std::uint64_t now_ms,
        const omega::multiplayer::SandboxActorPoseFrame& local_pose) noexcept;

    // Manual lobby ready toggle for host or client sessions (typically used with
    // auto_start_when_ready == false / auto_ready == false).
    [[nodiscard]] std::expected<void, MpSessionRunnerError> SetReady(
        bool ready, std::uint64_t now_ms) noexcept;

    // Manual match-start trigger for hosts with auto_start_when_ready == false.
    [[nodiscard]] std::expected<void, MpSessionRunnerError> RequestStartMatch(
        std::uint64_t now_ms) noexcept;

    // Validates and enqueues one local co-op gameplay event for OOCOOP01 batch
    // transmission during Step()/StepAt(). Requires InMatch state (fails closed
    // with ControllerFailed before match start). Assigns local peer_slot and
    // monotonic event_seq, updates shared objective/checkpoint masks on
    // success, and returns the assigned event_seq.
    [[nodiscard]] std::expected<std::uint32_t, MpSessionRunnerError>
    QueueLocalCoopEvent(omega::multiplayer::CoopGameplayEvent event) noexcept;

    // Moves out all validated, deduplicated remote co-op gameplay events
    // received since the previous drain.
    [[nodiscard]] std::vector<omega::multiplayer::CoopGameplayEvent>
    DrainReceivedCoopEvents() noexcept;

    [[nodiscard]] std::uint32_t shared_objective_mask() const noexcept
    {
        return shared_objective_mask_;
    }

    [[nodiscard]] std::uint32_t shared_checkpoint_mask() const noexcept
    {
        return shared_checkpoint_mask_;
    }

    [[nodiscard]] bool IsRunning() const noexcept { return running_; }
    [[nodiscard]] std::optional<omega::multiplayer::MpSessionRole> role() const noexcept
    {
        return role_;
    }
    [[nodiscard]] MpIpv4Endpoint bound_endpoint() const noexcept
    {
        return transport_.bound_endpoint();
    }
    [[nodiscard]] std::uint64_t current_time_ms() const noexcept { return current_time_ms_; }
    [[nodiscard]] omega::multiplayer::MpLobbyViewModel ViewModel() const noexcept
    {
        return controller_.ViewModel();
    }
    [[nodiscard]] const MpSessionRunnerStats& Stats() const noexcept { return stats_; }

    // Returns latest + interpolated pose snapshots for all occupied non-local
    // squad slots in canonical ascending slot order.
    [[nodiscard]] std::vector<RemotePeerPoseSnapshot> RemotePeerSnapshots() const noexcept;

    [[nodiscard]] std::optional<RemotePeerPoseSnapshot> FindRemotePeerSnapshot(
        std::uint8_t slot_index) const noexcept;

private:
    void HandleInboundLobbyDatagram(
        const MpUdpDatagram& datagram,
        std::uint64_t now_ms) noexcept;
    void HandleInboundPoseDatagram(
        const MpUdpDatagram& datagram,
        std::uint64_t now_ms) noexcept;
    void HandleInboundCoopEventDatagram(const MpUdpDatagram& datagram) noexcept;
    void HandleInboundDiscoveryDatagram(const MpUdpDatagram& datagram) noexcept;
    void FlushOutboundLobbyDatagrams(std::uint64_t now_ms) noexcept;
    void StepClientHelloRetry(std::uint64_t now_ms) noexcept;
    void ReconcileDisconnectedSlots() noexcept;
    void BroadcastOrSendPoses(
        const omega::multiplayer::SandboxActorPoseFrame& local_pose) noexcept;
    void FlushOutboundCoopEvents() noexcept;
    void ResetCoopEventState() noexcept;
    void ClearPeerSlotBinding(std::uint32_t peer_id) noexcept;
    [[nodiscard]] std::uint32_t FindUnusedNonHostPeerId() const noexcept;

    bool running_ = false;
    std::optional<omega::multiplayer::MpSessionRole> role_{};
    MpUdpTransport transport_{};
    omega::multiplayer::MpLobbyController controller_{};
    std::uint64_t current_time_ms_ = 0U;
    double sub_ms_remainder_ = 0.0;
    std::uint64_t interpolation_delay_ms_ = kMpSessionRunnerDefaultInterpDelayMs;
    std::uint32_t host_match_seed_ = 1U;
    std::uint16_t host_tick_rate_hz_ = 60U;
    bool host_auto_start_ = true;
    std::uint8_t host_min_players_to_auto_start_ = 2U;
    bool client_auto_ready_ = true;
    bool client_ready_sent_ = false;
    std::uint64_t client_hello_retry_interval_ms_ =
        kMpSessionRunnerDefaultHelloRetryIntervalMs;
    std::uint32_t client_hello_max_attempts_ =
        kMpSessionRunnerDefaultHelloMaxAttempts;
    std::uint32_t client_hello_attempts_sent_ = 0U;
    std::uint64_t client_last_hello_sent_ms_ = 0U;
    std::vector<std::byte> client_hello_wire_bytes_{};
    std::uint32_t next_auto_peer_id_ = 1U;
    std::array<std::optional<std::uint32_t>, omega::multiplayer::kMpMaxSquadSlots>
        slot_to_peer_id_{};
    std::array<std::optional<omega::multiplayer::MpSanitizedName>,
        omega::multiplayer::kMpMaxSquadSlots>
        last_observed_slot_names_{};
    std::array<omega::multiplayer::SandboxPeerPoseHistory,
        omega::multiplayer::kMpMaxSquadSlots>
        remote_poses_{};
    omega::multiplayer::CoopEventJournal coop_event_journal_{};
    std::vector<omega::multiplayer::CoopGameplayEvent> outbound_coop_events_{};
    std::vector<omega::multiplayer::CoopGameplayEvent> relay_coop_events_{};
    std::vector<omega::multiplayer::CoopGameplayEvent> inbound_coop_events_{};
    std::uint32_t next_local_coop_event_seq_ = 0U;
    std::uint32_t shared_objective_mask_ = 0U;
    std::uint32_t shared_checkpoint_mask_ = 0U;
    MpSessionRunnerStats stats_{};
};

struct DiscoveredLanServer final
{
    MpIpv4Endpoint endpoint{};
    omega::multiplayer::MpDiscoveryBeacon beacon{};

    bool operator==(const DiscoveredLanServer&) const noexcept = default;
};

// Sends clean-room OODISC01 discovery probes to explicit IPv4 targets and an
// optional LAN broadcast port (0 disables broadcast), waits up to timeout_ms
// for valid nonce-matched CRC-32 beacons, deduplicates by endpoint, and
// returns at most max_results entries.
[[nodiscard]] std::vector<DiscoveredLanServer> DiscoverLanServers(
    std::span<const MpIpv4Endpoint> explicit_targets,
    std::uint16_t broadcast_port = 0U,
    std::uint32_t timeout_ms = 80U,
    std::size_t max_results = 8U);
} // namespace omega::multiplayer_net
