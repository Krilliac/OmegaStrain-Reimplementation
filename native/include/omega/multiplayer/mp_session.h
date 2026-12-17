#pragma once

// Project-owned transport-agnostic multiplayer lobby & match session state
// machine (M7).
//
// PROVENANCE: Clean-room OpenOmega replacement lobby session per
// docs/03-Milestones.md M7. Performs zero OS socket I/O, zero wall-clock reads,
// and holds no retail DNAS / PS Rewired state. All time advances are supplied
// explicitly by the caller as monotonic milliseconds; all wire I/O flows
// through bounded outbound/inbound datagram vectors.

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
namespace detail
{
struct MpLobbySessionTestAccess;
}

inline constexpr std::uint32_t kMpHostPeerId = 0U;

inline constexpr std::size_t kMpHardMaxOutboundQueue = 256U;
inline constexpr std::size_t kMpHardMaxReceivedInputs = 512U;
inline constexpr std::uint32_t kMpHardMaxSequenceJump = 4096U;
inline constexpr std::uint64_t kMpMinHeartbeatIntervalMs = 50U;
inline constexpr std::uint64_t kMpMinHeartbeatTimeoutMs = 100U;
inline constexpr std::uint64_t kMpHardMaxHeartbeatTimeoutMs = 60000U;

enum class MpSessionRole : std::uint8_t
{
    Host = 1U,
    Client = 2U,
};

enum class MpSessionState : std::uint8_t
{
    Connecting = 1U,
    Lobby = 2U,
    InMatch = 3U,
    Disconnected = 4U,
};

enum class MpSessionError : std::uint8_t
{
    InvalidLimits = 1U,
    InvalidSessionId,
    InvalidName,
    InvalidPeerId,
    InvalidState,
    NotHost,
    PlayersNotReady,
    InvalidTickRate,
    ClockRegression,
    ProtocolError,
    SessionIdMismatch,
    SlotMismatch,
    NonceMismatch,
    UnknownPeer,
    DuplicatePeer,
    UnauthorizedMessage,
    StaleOrOutOfWindowSequence,
    StaleSimulationTick,
    SequenceExhausted,
    OutboundQueueFull,
    InputQueueFull,
    AllocationFailed,
};

[[nodiscard]] constexpr std::string_view MpSessionErrorName(
    const MpSessionError error) noexcept
{
    switch (error)
    {
    case MpSessionError::InvalidLimits:
        return "InvalidLimits";
    case MpSessionError::InvalidSessionId:
        return "InvalidSessionId";
    case MpSessionError::InvalidName:
        return "InvalidName";
    case MpSessionError::InvalidPeerId:
        return "InvalidPeerId";
    case MpSessionError::InvalidState:
        return "InvalidState";
    case MpSessionError::NotHost:
        return "NotHost";
    case MpSessionError::PlayersNotReady:
        return "PlayersNotReady";
    case MpSessionError::InvalidTickRate:
        return "InvalidTickRate";
    case MpSessionError::ClockRegression:
        return "ClockRegression";
    case MpSessionError::ProtocolError:
        return "ProtocolError";
    case MpSessionError::SessionIdMismatch:
        return "SessionIdMismatch";
    case MpSessionError::SlotMismatch:
        return "SlotMismatch";
    case MpSessionError::NonceMismatch:
        return "NonceMismatch";
    case MpSessionError::UnknownPeer:
        return "UnknownPeer";
    case MpSessionError::DuplicatePeer:
        return "DuplicatePeer";
    case MpSessionError::UnauthorizedMessage:
        return "UnauthorizedMessage";
    case MpSessionError::StaleOrOutOfWindowSequence:
        return "StaleOrOutOfWindowSequence";
    case MpSessionError::StaleSimulationTick:
        return "StaleSimulationTick";
    case MpSessionError::SequenceExhausted:
        return "SequenceExhausted";
    case MpSessionError::OutboundQueueFull:
        return "OutboundQueueFull";
    case MpSessionError::InputQueueFull:
        return "InputQueueFull";
    case MpSessionError::AllocationFailed:
        return "AllocationFailed";
    }
    return "Unknown";
}

struct MpSessionLimits final
{
    std::size_t max_outbound_queue = 128U;
    std::size_t max_received_inputs = 256U;
    std::uint32_t max_sequence_jump = 1024U;
    std::uint64_t heartbeat_interval_ms = 1000U;
    std::uint64_t heartbeat_timeout_ms = 5000U;

    [[nodiscard]] constexpr bool IsValid() const noexcept
    {
        return max_outbound_queue >= 1U &&
               max_outbound_queue <= kMpHardMaxOutboundQueue &&
               max_received_inputs >= 1U &&
               max_received_inputs <= kMpHardMaxReceivedInputs &&
               max_sequence_jump >= 1U &&
               max_sequence_jump <= kMpHardMaxSequenceJump &&
               heartbeat_interval_ms >= kMpMinHeartbeatIntervalMs &&
               heartbeat_timeout_ms >= kMpMinHeartbeatTimeoutMs &&
               heartbeat_timeout_ms <= kMpHardMaxHeartbeatTimeoutMs &&
               heartbeat_interval_ms < heartbeat_timeout_ms;
    }
};

struct MpOutboundDatagram final
{
    std::uint32_t peer_id = kMpHostPeerId;
    MpPacket packet{};
    std::vector<std::byte> wire_bytes{};
};

struct MpLocalInputFrame final
{
    std::uint32_t sim_tick = 0U;
    std::uint16_t action_bits = 0U;
    std::int16_t move_x_q12 = 0;
    std::int16_t move_y_q12 = 0;
    std::int16_t aim_yaw_q12 = 0;
    std::int16_t aim_pitch_q12 = 0;
};

class MpLobbySession final
{
public:
    [[nodiscard]] static std::expected<MpLobbySession, MpSessionError>
    CreateHost(std::uint32_t session_id, MpSanitizedName lobby_name,
        MpSanitizedName host_player_name, std::uint64_t now_ms,
        MpSessionLimits limits = {}) noexcept;

    [[nodiscard]] static std::expected<MpLobbySession, MpSessionError>
    CreateClient(MpSanitizedName player_name, std::uint32_t client_nonce,
        std::uint64_t now_ms, MpSessionLimits limits = {}) noexcept;

    [[nodiscard]] MpSessionRole role() const noexcept { return role_; }
    [[nodiscard]] MpSessionState state() const noexcept { return state_; }
    [[nodiscard]] MpLobbyPhase phase() const noexcept { return phase_; }
    [[nodiscard]] std::uint32_t session_id() const noexcept
    {
        return session_id_;
    }
    [[nodiscard]] std::uint8_t local_slot() const noexcept
    {
        return local_slot_;
    }
    [[nodiscard]] const MpSanitizedName& lobby_name() const noexcept
    {
        return lobby_name_;
    }
    [[nodiscard]] const MpSessionLimits& limits() const noexcept
    {
        return limits_;
    }
    [[nodiscard]] const std::array<MpLobbySlotInfo, kMpMaxSquadSlots>&
    slots() const noexcept
    {
        return slots_;
    }
    [[nodiscard]] std::uint8_t ConnectedPlayerCount() const noexcept;
    [[nodiscard]] bool AllConnectedPlayersReady() const noexcept;
    [[nodiscard]] std::uint32_t match_seed() const noexcept
    {
        return match_seed_;
    }
    [[nodiscard]] std::uint16_t tick_rate_hz() const noexcept
    {
        return tick_rate_hz_;
    }
    [[nodiscard]] std::optional<MpRejectReason> last_reject_reason() const noexcept
    {
        return last_reject_reason_;
    }
    [[nodiscard]] std::optional<MpDisconnectReason>
    last_disconnect_reason() const noexcept
    {
        return last_disconnect_reason_;
    }
    [[nodiscard]] std::uint32_t evicted_timeout_count() const noexcept
    {
        return evicted_timeout_count_;
    }
    [[nodiscard]] std::size_t OutboundCount() const noexcept
    {
        return outbound_.size();
    }
    [[nodiscard]] std::size_t ReceivedInputCount() const noexcept
    {
        return received_inputs_.size();
    }

    // Decodes wire bytes with full protocol validation and processes the
    // resulting packet against the session state machine.
    [[nodiscard]] std::expected<void, MpSessionError> IngestWirePacket(
        std::uint32_t peer_id, std::span<const std::byte> wire_bytes,
        std::uint64_t now_ms) noexcept;

    // Local actions.
    [[nodiscard]] std::expected<void, MpSessionError> SetLocalReady(
        bool ready, std::uint64_t now_ms) noexcept;

    [[nodiscard]] std::expected<void, MpSessionError> RequestStartMatch(
        std::uint32_t match_seed, std::uint16_t tick_rate_hz,
        std::uint64_t now_ms) noexcept;

    [[nodiscard]] std::expected<void, MpSessionError> SubmitLocalInputTick(
        const MpLocalInputFrame& input, std::uint64_t now_ms) noexcept;

    // Advances monotonic session time: host evicts timed-out peers; client
    // emits periodic heartbeats or disconnects on host timeout.
    [[nodiscard]] std::expected<void, MpSessionError> StepTime(
        std::uint64_t now_ms) noexcept;

    // Graceful shutdown: host sends HostShutdown to connected peers; client
    // sends Requested disconnect to host.
    [[nodiscard]] std::expected<void, MpSessionError> Shutdown(
        std::uint64_t now_ms) noexcept;

    // Moves out all queued outbound datagrams for transport delivery.
    [[nodiscard]] std::vector<MpOutboundDatagram> DrainOutbound() noexcept;

    // Moves out all validated incoming InputTick messages.
    [[nodiscard]] std::vector<MpInputTickMessage> DrainReceivedInputs() noexcept;

private:
    struct PeerTracker final
    {
        bool active = false;
        std::uint32_t peer_id = 0U;
        std::uint32_t last_inbound_sequence = 0U;
        std::uint32_t next_outbound_sequence = 1U;
        std::uint64_t last_seen_ms = 0U;
        bool has_sim_tick = false;
        std::uint32_t last_sim_tick = 0U;
    };

    MpLobbySession() = default;

    friend struct detail::MpLobbySessionTestAccess;

    [[nodiscard]] bool HasOutboundRoom(std::size_t count) const noexcept;
    [[nodiscard]] bool HasSequenceHeadroomForRemotePeers(
        std::uint32_t needed_per_peer,
        std::optional<std::uint8_t> skip_slot = std::nullopt) const noexcept;
    [[nodiscard]] std::size_t ActiveRemotePeerCount() const noexcept;
    [[nodiscard]] std::optional<std::uint8_t> FindPeerSlot(
        std::uint32_t peer_id) const noexcept;
    [[nodiscard]] bool ValidateSequenceWindow(
        bool has_last, std::uint32_t last_seq,
        std::uint32_t incoming_seq) const noexcept;
    [[nodiscard]] MpLobbySnapshotMessage BuildSnapshot() const noexcept;
    [[nodiscard]] std::expected<void, MpSessionError> EnqueueForPeer(
        std::uint32_t peer_id, std::uint32_t& seq_counter,
        MpMessagePayload payload) noexcept;
    [[nodiscard]] std::expected<void, MpSessionError> EnqueueOneShot(
        std::uint32_t peer_id, std::uint32_t sequence,
        MpMessagePayload payload) noexcept;
    [[nodiscard]] std::expected<void, MpSessionError> BroadcastToRemotePeers(
        const MpMessagePayload& payload,
        std::optional<std::uint8_t> skip_slot = std::nullopt) noexcept;

    [[nodiscard]] std::expected<void, MpSessionError> HandleHostPacket(
        std::uint32_t peer_id, const MpPacket& packet,
        std::uint64_t now_ms) noexcept;
    [[nodiscard]] std::expected<void, MpSessionError> HandleClientPacket(
        std::uint32_t peer_id, const MpPacket& packet,
        std::uint64_t now_ms) noexcept;

    MpSessionRole role_ = MpSessionRole::Client;
    MpSessionState state_ = MpSessionState::Disconnected;
    MpLobbyPhase phase_ = MpLobbyPhase::Lobby;
    MpSessionLimits limits_{};

    std::uint32_t session_id_ = 0U;
    std::uint8_t local_slot_ = 0U;
    std::uint32_t client_nonce_ = 0U;
    MpSanitizedName lobby_name_{};
    MpSanitizedName local_player_name_{};

    std::array<MpLobbySlotInfo, kMpMaxSquadSlots> slots_{};
    std::array<PeerTracker, kMpMaxSquadSlots> peers_{};

    // Client-side host tracking.
    std::uint32_t local_next_outbound_sequence_ = 1U;
    bool has_host_inbound_sequence_ = false;
    std::uint32_t host_last_inbound_sequence_ = 0U;
    std::uint64_t last_host_seen_ms_ = 0U;
    std::uint64_t last_heartbeat_sent_ms_ = 0U;
    std::uint32_t next_heartbeat_token_ = 1U;

    std::uint64_t last_tick_ms_ = 0U;
    std::uint32_t match_seed_ = 0U;
    std::uint16_t tick_rate_hz_ = 60U;
    bool has_local_sim_tick_ = false;
    std::uint32_t last_local_sim_tick_ = 0U;

    std::optional<MpRejectReason> last_reject_reason_{};
    std::optional<MpDisconnectReason> last_disconnect_reason_{};
    std::uint32_t evicted_timeout_count_ = 0U;

    std::vector<MpOutboundDatagram> outbound_{};
    std::vector<MpInputTickMessage> received_inputs_{};
};
} // namespace omega::multiplayer
