#include "omega/multiplayer/mp_session.h"

#include <limits>
#include <new>
#include <utility>

namespace omega::multiplayer
{
namespace
{
[[nodiscard]] constexpr bool HasSequenceHeadroom(
    const std::uint32_t seq_counter, const std::uint32_t needed) noexcept
{
    return (std::numeric_limits<std::uint32_t>::max() - seq_counter) >= needed;
}

void InitEmptySlots(
    std::array<MpLobbySlotInfo, kMpMaxSquadSlots>& slots) noexcept
{
    for (std::uint8_t i = 0U; i < kMpMaxSquadSlots; ++i)
    {
        slots[i] = MpLobbySlotInfo{
            .slot_index = i,
            .occupied = false,
            .ready = false,
            .is_host = false,
            .player_name = MpSanitizedName{},
        };
    }
}
} // namespace

std::expected<MpLobbySession, MpSessionError> MpLobbySession::CreateHost(
    const std::uint32_t session_id, const MpSanitizedName lobby_name,
    const MpSanitizedName host_player_name, const std::uint64_t now_ms,
    const MpSessionLimits limits) noexcept
{
    if (!limits.IsValid())
        return std::unexpected(MpSessionError::InvalidLimits);
    if (session_id == 0U)
        return std::unexpected(MpSessionError::InvalidSessionId);
    if (!lobby_name.IsValidNonEmpty() || !host_player_name.IsValidNonEmpty())
        return std::unexpected(MpSessionError::InvalidName);

    MpLobbySession session;
    session.role_ = MpSessionRole::Host;
    session.state_ = MpSessionState::Lobby;
    session.phase_ = MpLobbyPhase::Lobby;
    session.limits_ = limits;
    session.session_id_ = session_id;
    session.local_slot_ = 0U;
    session.lobby_name_ = lobby_name;
    session.local_player_name_ = host_player_name;
    session.last_tick_ms_ = now_ms;
    InitEmptySlots(session.slots_);
    session.slots_[0U] = MpLobbySlotInfo{
        .slot_index = 0U,
        .occupied = true,
        .ready = false,
        .is_host = true,
        .player_name = host_player_name,
    };
    return session;
}

std::expected<MpLobbySession, MpSessionError> MpLobbySession::CreateClient(
    const MpSanitizedName player_name, const std::uint32_t client_nonce,
    const std::uint64_t now_ms, const MpSessionLimits limits) noexcept
{
    if (!limits.IsValid())
        return std::unexpected(MpSessionError::InvalidLimits);
    if (!player_name.IsValidNonEmpty())
        return std::unexpected(MpSessionError::InvalidName);

    MpLobbySession session;
    session.role_ = MpSessionRole::Client;
    session.state_ = MpSessionState::Connecting;
    session.phase_ = MpLobbyPhase::Lobby;
    session.limits_ = limits;
    session.client_nonce_ = client_nonce;
    session.local_player_name_ = player_name;
    session.last_tick_ms_ = now_ms;
    session.last_host_seen_ms_ = now_ms;
    session.last_heartbeat_sent_ms_ = now_ms;
    InitEmptySlots(session.slots_);

    const auto queued = session.EnqueueForPeer(kMpHostPeerId,
        session.local_next_outbound_sequence_,
        MpHelloMessage{
            .player_name = player_name,
            .client_nonce = client_nonce,
        });
    if (!queued)
        return std::unexpected(queued.error());
    return session;
}

std::uint8_t MpLobbySession::ConnectedPlayerCount() const noexcept
{
    std::uint8_t count = 0U;
    for (const auto& slot : slots_)
    {
        if (slot.occupied)
            ++count;
    }
    return count;
}

bool MpLobbySession::AllConnectedPlayersReady() const noexcept
{
    std::uint8_t count = 0U;
    for (const auto& slot : slots_)
    {
        if (!slot.occupied)
            continue;
        ++count;
        if (!slot.ready)
            return false;
    }
    return count >= 1U;
}

bool MpLobbySession::HasOutboundRoom(const std::size_t count) const noexcept
{
    return count <= limits_.max_outbound_queue &&
           outbound_.size() <= limits_.max_outbound_queue - count;
}

bool MpLobbySession::HasSequenceHeadroomForRemotePeers(
    const std::uint32_t needed_per_peer,
    const std::optional<std::uint8_t> skip_slot) const noexcept
{
    for (std::uint8_t i = 1U; i < kMpMaxSquadSlots; ++i)
    {
        if (!peers_[i].active || (skip_slot && *skip_slot == i))
            continue;
        if (!HasSequenceHeadroom(
                peers_[i].next_outbound_sequence, needed_per_peer))
        {
            return false;
        }
    }
    return true;
}

std::size_t MpLobbySession::ActiveRemotePeerCount() const noexcept
{
    std::size_t count = 0U;
    for (std::uint8_t i = 1U; i < kMpMaxSquadSlots; ++i)
    {
        if (peers_[i].active)
            ++count;
    }
    return count;
}

std::optional<std::uint8_t> MpLobbySession::FindPeerSlot(
    const std::uint32_t peer_id) const noexcept
{
    for (std::uint8_t i = 1U; i < kMpMaxSquadSlots; ++i)
    {
        if (peers_[i].active && peers_[i].peer_id == peer_id)
            return i;
    }
    return std::nullopt;
}

bool MpLobbySession::ValidateSequenceWindow(const bool has_last,
    const std::uint32_t last_seq,
    const std::uint32_t incoming_seq) const noexcept
{
    if (incoming_seq == 0U)
        return false;
    if (!has_last)
        return incoming_seq <= limits_.max_sequence_jump;
    if (incoming_seq <= last_seq)
        return false;
    return (incoming_seq - last_seq) <= limits_.max_sequence_jump;
}

MpLobbySnapshotMessage MpLobbySession::BuildSnapshot() const noexcept
{
    return MpLobbySnapshotMessage{
        .session_id = session_id_,
        .phase = phase_,
        .lobby_name = lobby_name_,
        .slot_count = kMpMaxSquadSlots,
        .slots = slots_,
    };
}

std::expected<void, MpSessionError> MpLobbySession::EnqueueForPeer(
    const std::uint32_t peer_id, std::uint32_t& seq_counter,
    MpMessagePayload payload) noexcept
{
    if (seq_counter == std::numeric_limits<std::uint32_t>::max())
        return std::unexpected(MpSessionError::SequenceExhausted);
    const std::uint32_t assigned_sequence = seq_counter;
    const auto queued =
        EnqueueOneShot(peer_id, assigned_sequence, std::move(payload));
    if (!queued)
        return queued;
    ++seq_counter;
    return {};
}

std::expected<void, MpSessionError> MpLobbySession::EnqueueOneShot(
    const std::uint32_t peer_id, const std::uint32_t sequence,
    MpMessagePayload payload) noexcept
{
    if (!HasOutboundRoom(1U))
        return std::unexpected(MpSessionError::OutboundQueueFull);
    MpPacket packet{
        .sequence = sequence,
        .payload = std::move(payload),
    };
    auto encoded = EncodeMpPacket(packet);
    if (!encoded)
    {
        if (encoded.error() == MpProtocolError::AllocationFailed)
            return std::unexpected(MpSessionError::AllocationFailed);
        return std::unexpected(MpSessionError::ProtocolError);
    }
    try
    {
        outbound_.push_back(MpOutboundDatagram{
            .peer_id = peer_id,
            .packet = std::move(packet),
            .wire_bytes = std::move(*encoded),
        });
        return {};
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MpSessionError::AllocationFailed);
    }
}

std::expected<void, MpSessionError> MpLobbySession::BroadcastToRemotePeers(
    const MpMessagePayload& payload,
    const std::optional<std::uint8_t> skip_slot) noexcept
{
    std::size_t targets = 0U;
    for (std::uint8_t i = 1U; i < kMpMaxSquadSlots; ++i)
    {
        if (!peers_[i].active || (skip_slot && *skip_slot == i))
            continue;
        if (peers_[i].next_outbound_sequence ==
            std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(MpSessionError::SequenceExhausted);
        }
        ++targets;
    }
    if (!HasOutboundRoom(targets))
        return std::unexpected(MpSessionError::OutboundQueueFull);

    for (std::uint8_t i = 1U; i < kMpMaxSquadSlots; ++i)
    {
        if (!peers_[i].active || (skip_slot && *skip_slot == i))
            continue;
        const auto queued = EnqueueForPeer(
            peers_[i].peer_id, peers_[i].next_outbound_sequence, payload);
        if (!queued)
            return queued;
    }
    return {};
}

std::expected<void, MpSessionError> MpLobbySession::IngestWirePacket(
    const std::uint32_t peer_id, const std::span<const std::byte> wire_bytes,
    const std::uint64_t now_ms) noexcept
{
    if (now_ms < last_tick_ms_)
        return std::unexpected(MpSessionError::ClockRegression);
    if (state_ == MpSessionState::Disconnected)
        return std::unexpected(MpSessionError::InvalidState);

    const auto decoded = DecodeMpPacket(wire_bytes);
    if (!decoded)
        return std::unexpected(MpSessionError::ProtocolError);

    last_tick_ms_ = now_ms;
    if (role_ == MpSessionRole::Host)
        return HandleHostPacket(peer_id, *decoded, now_ms);
    return HandleClientPacket(peer_id, *decoded, now_ms);
}

std::expected<void, MpSessionError> MpLobbySession::HandleHostPacket(
    const std::uint32_t peer_id, const MpPacket& packet,
    const std::uint64_t now_ms) noexcept
{
    if (peer_id == kMpHostPeerId)
        return std::unexpected(MpSessionError::InvalidPeerId);

    const auto type = MessageTypeOf(packet.payload);
    if (type == MpMessageType::Hello)
    {
        if (!ValidateSequenceWindow(false, 0U, packet.sequence))
            return std::unexpected(MpSessionError::StaleOrOutOfWindowSequence);
        if (FindPeerSlot(peer_id).has_value())
            return std::unexpected(MpSessionError::DuplicatePeer);

        const auto& hello = std::get<MpHelloMessage>(packet.payload);
        if (phase_ != MpLobbyPhase::Lobby || state_ != MpSessionState::Lobby)
        {
            return EnqueueOneShot(peer_id, 1U,
                MpRejectMessage{.reason = MpRejectReason::MatchAlreadyStarted});
        }
        for (const auto& slot : slots_)
        {
            if (slot.occupied &&
                MpNamesEqualCaseInsensitive(
                    slot.player_name.view(), hello.player_name.view()))
            {
                return EnqueueOneShot(peer_id, 1U,
                    MpRejectMessage{.reason = MpRejectReason::DuplicateName});
            }
        }
        std::optional<std::uint8_t> free_slot;
        for (std::uint8_t i = 1U; i < kMpMaxSquadSlots; ++i)
        {
            if (!slots_[i].occupied)
            {
                free_slot = i;
                break;
            }
        }
        if (!free_slot)
        {
            return EnqueueOneShot(peer_id, 1U,
                MpRejectMessage{.reason = MpRejectReason::LobbyFull});
        }

        // Preflight room and sequence headroom for Welcome + LobbySnapshot to
        // all remote peers (including the newly admitted peer) before mutating
        // state.
        const std::size_t required_datagrams =
            1U + (ActiveRemotePeerCount() + 1U);
        if (!HasOutboundRoom(required_datagrams))
            return std::unexpected(MpSessionError::OutboundQueueFull);
        if (!HasSequenceHeadroomForRemotePeers(1U))
            return std::unexpected(MpSessionError::SequenceExhausted);

        const std::uint8_t slot_idx = *free_slot;
        slots_[slot_idx] = MpLobbySlotInfo{
            .slot_index = slot_idx,
            .occupied = true,
            .ready = false,
            .is_host = false,
            .player_name = hello.player_name,
        };
        peers_[slot_idx] = PeerTracker{
            .active = true,
            .peer_id = peer_id,
            .last_inbound_sequence = packet.sequence,
            .next_outbound_sequence = 1U,
            .last_seen_ms = now_ms,
            .has_sim_tick = false,
            .last_sim_tick = 0U,
        };

        const auto welcomed = EnqueueForPeer(peer_id,
            peers_[slot_idx].next_outbound_sequence,
            MpWelcomeMessage{
                .assigned_slot = slot_idx,
                .session_id = session_id_,
                .echoed_nonce = hello.client_nonce,
                .lobby_name = lobby_name_,
            });
        if (!welcomed)
            return welcomed;
        return BroadcastToRemotePeers(BuildSnapshot());
    }

    if (type == MpMessageType::Welcome || type == MpMessageType::Reject ||
        type == MpMessageType::LobbySnapshot ||
        type == MpMessageType::StartMatch)
    {
        return std::unexpected(MpSessionError::UnauthorizedMessage);
    }

    const auto slot_opt = FindPeerSlot(peer_id);
    if (!slot_opt)
        return std::unexpected(MpSessionError::UnknownPeer);
    const std::uint8_t slot_idx = *slot_opt;
    PeerTracker& peer = peers_[slot_idx];

    if (!ValidateSequenceWindow(
            true, peer.last_inbound_sequence, packet.sequence))
    {
        return std::unexpected(MpSessionError::StaleOrOutOfWindowSequence);
    }

    if (type == MpMessageType::SetReady)
    {
        if (state_ != MpSessionState::Lobby || phase_ != MpLobbyPhase::Lobby)
            return std::unexpected(MpSessionError::InvalidState);
        const auto& msg = std::get<MpSetReadyMessage>(packet.payload);
        if (msg.session_id != session_id_)
            return std::unexpected(MpSessionError::SessionIdMismatch);
        if (msg.slot_index != slot_idx)
            return std::unexpected(MpSessionError::SlotMismatch);
        if (!HasOutboundRoom(ActiveRemotePeerCount()))
            return std::unexpected(MpSessionError::OutboundQueueFull);
        if (!HasSequenceHeadroomForRemotePeers(1U))
            return std::unexpected(MpSessionError::SequenceExhausted);

        peer.last_inbound_sequence = packet.sequence;
        peer.last_seen_ms = now_ms;
        slots_[slot_idx].ready = msg.ready;
        return BroadcastToRemotePeers(BuildSnapshot());
    }

    if (type == MpMessageType::InputTick)
    {
        if (state_ != MpSessionState::InMatch || phase_ != MpLobbyPhase::InMatch)
            return std::unexpected(MpSessionError::InvalidState);
        const auto& msg = std::get<MpInputTickMessage>(packet.payload);
        if (msg.session_id != session_id_)
            return std::unexpected(MpSessionError::SessionIdMismatch);
        if (msg.slot_index != slot_idx)
            return std::unexpected(MpSessionError::SlotMismatch);
        if (peer.has_sim_tick && msg.sim_tick <= peer.last_sim_tick)
            return std::unexpected(MpSessionError::StaleSimulationTick);
        if (received_inputs_.size() >= limits_.max_received_inputs)
            return std::unexpected(MpSessionError::InputQueueFull);

        const std::size_t relay_targets =
            ActiveRemotePeerCount() > 0U ? ActiveRemotePeerCount() - 1U : 0U;
        if (!HasOutboundRoom(relay_targets))
            return std::unexpected(MpSessionError::OutboundQueueFull);
        if (!HasSequenceHeadroomForRemotePeers(1U, slot_idx))
            return std::unexpected(MpSessionError::SequenceExhausted);

        try
        {
            received_inputs_.push_back(msg);
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(MpSessionError::AllocationFailed);
        }
        peer.last_inbound_sequence = packet.sequence;
        peer.last_seen_ms = now_ms;
        peer.has_sim_tick = true;
        peer.last_sim_tick = msg.sim_tick;
        return BroadcastToRemotePeers(msg, slot_idx);
    }

    if (type == MpMessageType::Heartbeat)
    {
        const auto& msg = std::get<MpHeartbeatMessage>(packet.payload);
        if (msg.session_id != session_id_)
            return std::unexpected(MpSessionError::SessionIdMismatch);
        if (msg.slot_index != slot_idx)
            return std::unexpected(MpSessionError::SlotMismatch);
        if (!HasOutboundRoom(1U))
            return std::unexpected(MpSessionError::OutboundQueueFull);
        if (!HasSequenceHeadroom(peer.next_outbound_sequence, 1U))
            return std::unexpected(MpSessionError::SequenceExhausted);

        peer.last_inbound_sequence = packet.sequence;
        peer.last_seen_ms = now_ms;
        return EnqueueForPeer(peer.peer_id, peer.next_outbound_sequence,
            MpHeartbeatMessage{
                .session_id = session_id_,
                .slot_index = slot_idx,
                .ping_token = msg.ping_token,
            });
    }

    if (type == MpMessageType::Disconnect)
    {
        const auto& msg = std::get<MpDisconnectMessage>(packet.payload);
        if (msg.session_id != session_id_)
            return std::unexpected(MpSessionError::SessionIdMismatch);
        if (msg.slot_index != slot_idx)
            return std::unexpected(MpSessionError::SlotMismatch);

        const std::size_t remaining =
            ActiveRemotePeerCount() > 0U ? ActiveRemotePeerCount() - 1U : 0U;
        if (!HasOutboundRoom(remaining))
            return std::unexpected(MpSessionError::OutboundQueueFull);
        if (!HasSequenceHeadroomForRemotePeers(1U, slot_idx))
            return std::unexpected(MpSessionError::SequenceExhausted);

        peer = PeerTracker{};
        slots_[slot_idx] = MpLobbySlotInfo{
            .slot_index = slot_idx,
            .occupied = false,
            .ready = false,
            .is_host = false,
            .player_name = MpSanitizedName{},
        };
        return BroadcastToRemotePeers(BuildSnapshot());
    }

    return std::unexpected(MpSessionError::UnauthorizedMessage);
}

std::expected<void, MpSessionError> MpLobbySession::HandleClientPacket(
    const std::uint32_t peer_id, const MpPacket& packet,
    const std::uint64_t now_ms) noexcept
{
    if (peer_id != kMpHostPeerId)
        return std::unexpected(MpSessionError::InvalidPeerId);

    if (!ValidateSequenceWindow(has_host_inbound_sequence_,
            host_last_inbound_sequence_, packet.sequence))
    {
        return std::unexpected(MpSessionError::StaleOrOutOfWindowSequence);
    }

    const auto type = MessageTypeOf(packet.payload);
    if (type == MpMessageType::Hello || type == MpMessageType::SetReady)
        return std::unexpected(MpSessionError::UnauthorizedMessage);

    if (type == MpMessageType::Welcome)
    {
        if (state_ != MpSessionState::Connecting)
            return std::unexpected(MpSessionError::InvalidState);
        const auto& msg = std::get<MpWelcomeMessage>(packet.payload);
        if (msg.echoed_nonce != client_nonce_)
            return std::unexpected(MpSessionError::NonceMismatch);

        has_host_inbound_sequence_ = true;
        host_last_inbound_sequence_ = packet.sequence;
        last_host_seen_ms_ = now_ms;
        last_heartbeat_sent_ms_ = now_ms;
        session_id_ = msg.session_id;
        local_slot_ = msg.assigned_slot;
        lobby_name_ = msg.lobby_name;
        state_ = MpSessionState::Lobby;
        phase_ = MpLobbyPhase::Lobby;
        return {};
    }

    if (type == MpMessageType::Reject)
    {
        if (state_ != MpSessionState::Connecting)
            return std::unexpected(MpSessionError::InvalidState);
        const auto& msg = std::get<MpRejectMessage>(packet.payload);
        has_host_inbound_sequence_ = true;
        host_last_inbound_sequence_ = packet.sequence;
        last_host_seen_ms_ = now_ms;
        last_reject_reason_ = msg.reason;
        state_ = MpSessionState::Disconnected;
        return {};
    }

    if (state_ != MpSessionState::Lobby && state_ != MpSessionState::InMatch)
        return std::unexpected(MpSessionError::InvalidState);

    if (type == MpMessageType::LobbySnapshot)
    {
        const auto& msg = std::get<MpLobbySnapshotMessage>(packet.payload);
        if (msg.session_id != session_id_)
            return std::unexpected(MpSessionError::SessionIdMismatch);
        // Reject a phase regression once in-match so a stale or malicious
        // Lobby snapshot cannot desync state_ (InMatch) and phase_ (Lobby).
        if (state_ == MpSessionState::InMatch &&
            msg.phase != MpLobbyPhase::InMatch)
        {
            return std::unexpected(MpSessionError::InvalidState);
        }

        has_host_inbound_sequence_ = true;
        host_last_inbound_sequence_ = packet.sequence;
        last_host_seen_ms_ = now_ms;
        lobby_name_ = msg.lobby_name;
        phase_ = msg.phase;
        InitEmptySlots(slots_);
        for (std::uint8_t i = 0U; i < msg.slot_count; ++i)
            slots_[i] = msg.slots[i];
        if (phase_ == MpLobbyPhase::InMatch)
            state_ = MpSessionState::InMatch;
        return {};
    }

    if (type == MpMessageType::StartMatch)
    {
        if (state_ != MpSessionState::Lobby)
            return std::unexpected(MpSessionError::InvalidState);
        const auto& msg = std::get<MpStartMatchMessage>(packet.payload);
        if (msg.session_id != session_id_)
            return std::unexpected(MpSessionError::SessionIdMismatch);

        has_host_inbound_sequence_ = true;
        host_last_inbound_sequence_ = packet.sequence;
        last_host_seen_ms_ = now_ms;
        match_seed_ = msg.match_seed;
        tick_rate_hz_ = msg.tick_rate_hz;
        phase_ = MpLobbyPhase::InMatch;
        state_ = MpSessionState::InMatch;
        return {};
    }

    if (type == MpMessageType::InputTick)
    {
        if (state_ != MpSessionState::InMatch)
            return std::unexpected(MpSessionError::InvalidState);
        const auto& msg = std::get<MpInputTickMessage>(packet.payload);
        if (msg.session_id != session_id_)
            return std::unexpected(MpSessionError::SessionIdMismatch);
        if (received_inputs_.size() >= limits_.max_received_inputs)
            return std::unexpected(MpSessionError::InputQueueFull);

        try
        {
            received_inputs_.push_back(msg);
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(MpSessionError::AllocationFailed);
        }
        has_host_inbound_sequence_ = true;
        host_last_inbound_sequence_ = packet.sequence;
        last_host_seen_ms_ = now_ms;
        return {};
    }

    if (type == MpMessageType::Heartbeat)
    {
        const auto& msg = std::get<MpHeartbeatMessage>(packet.payload);
        if (msg.session_id != session_id_)
            return std::unexpected(MpSessionError::SessionIdMismatch);
        if (msg.slot_index != local_slot_)
            return std::unexpected(MpSessionError::SlotMismatch);

        has_host_inbound_sequence_ = true;
        host_last_inbound_sequence_ = packet.sequence;
        last_host_seen_ms_ = now_ms;
        return {};
    }

    if (type == MpMessageType::Disconnect)
    {
        const auto& msg = std::get<MpDisconnectMessage>(packet.payload);
        if (msg.session_id != session_id_)
            return std::unexpected(MpSessionError::SessionIdMismatch);

        has_host_inbound_sequence_ = true;
        host_last_inbound_sequence_ = packet.sequence;
        last_host_seen_ms_ = now_ms;
        last_disconnect_reason_ = msg.reason;
        state_ = MpSessionState::Disconnected;
        return {};
    }

    return std::unexpected(MpSessionError::UnauthorizedMessage);
}

std::expected<void, MpSessionError> MpLobbySession::SetLocalReady(
    const bool ready, const std::uint64_t now_ms) noexcept
{
    if (now_ms < last_tick_ms_)
        return std::unexpected(MpSessionError::ClockRegression);
    if (state_ != MpSessionState::Lobby || phase_ != MpLobbyPhase::Lobby)
        return std::unexpected(MpSessionError::InvalidState);

    last_tick_ms_ = now_ms;
    if (role_ == MpSessionRole::Host)
    {
        if (!HasOutboundRoom(ActiveRemotePeerCount()))
            return std::unexpected(MpSessionError::OutboundQueueFull);
        if (!HasSequenceHeadroomForRemotePeers(1U))
            return std::unexpected(MpSessionError::SequenceExhausted);
        slots_[0U].ready = ready;
        return BroadcastToRemotePeers(BuildSnapshot());
    }

    return EnqueueForPeer(kMpHostPeerId, local_next_outbound_sequence_,
        MpSetReadyMessage{
            .session_id = session_id_,
            .slot_index = local_slot_,
            .ready = ready,
        });
}

std::expected<void, MpSessionError> MpLobbySession::RequestStartMatch(
    const std::uint32_t match_seed, const std::uint16_t tick_rate_hz,
    const std::uint64_t now_ms) noexcept
{
    if (now_ms < last_tick_ms_)
        return std::unexpected(MpSessionError::ClockRegression);
    if (role_ != MpSessionRole::Host)
        return std::unexpected(MpSessionError::NotHost);
    if (state_ != MpSessionState::Lobby || phase_ != MpLobbyPhase::Lobby)
        return std::unexpected(MpSessionError::InvalidState);
    if (tick_rate_hz < kMpMinTickRateHz || tick_rate_hz > kMpMaxTickRateHz)
        return std::unexpected(MpSessionError::InvalidTickRate);
    if (!AllConnectedPlayersReady())
        return std::unexpected(MpSessionError::PlayersNotReady);

    const std::size_t remotes = ActiveRemotePeerCount();
    if (!HasOutboundRoom(remotes * 2U))
        return std::unexpected(MpSessionError::OutboundQueueFull);
    if (!HasSequenceHeadroomForRemotePeers(2U))
        return std::unexpected(MpSessionError::SequenceExhausted);

    last_tick_ms_ = now_ms;
    match_seed_ = match_seed;
    tick_rate_hz_ = tick_rate_hz;
    phase_ = MpLobbyPhase::InMatch;
    state_ = MpSessionState::InMatch;

    const auto sent_start = BroadcastToRemotePeers(MpStartMatchMessage{
        .session_id = session_id_,
        .match_seed = match_seed_,
        .tick_rate_hz = tick_rate_hz_,
    });
    if (!sent_start)
        return sent_start;
    return BroadcastToRemotePeers(BuildSnapshot());
}

std::expected<void, MpSessionError> MpLobbySession::SubmitLocalInputTick(
    const MpLocalInputFrame& input, const std::uint64_t now_ms) noexcept
{
    if (now_ms < last_tick_ms_)
        return std::unexpected(MpSessionError::ClockRegression);
    if (state_ != MpSessionState::InMatch || phase_ != MpLobbyPhase::InMatch)
        return std::unexpected(MpSessionError::InvalidState);
    if (has_local_sim_tick_ && input.sim_tick <= last_local_sim_tick_)
        return std::unexpected(MpSessionError::StaleSimulationTick);

    const MpInputTickMessage msg{
        .session_id = session_id_,
        .slot_index = local_slot_,
        .sim_tick = input.sim_tick,
        .action_bits = input.action_bits,
        .move_x_q12 = input.move_x_q12,
        .move_y_q12 = input.move_y_q12,
        .aim_yaw_q12 = input.aim_yaw_q12,
        .aim_pitch_q12 = input.aim_pitch_q12,
    };

    if (role_ == MpSessionRole::Host)
    {
        if (!HasOutboundRoom(ActiveRemotePeerCount()))
            return std::unexpected(MpSessionError::OutboundQueueFull);
        if (!HasSequenceHeadroomForRemotePeers(1U))
            return std::unexpected(MpSessionError::SequenceExhausted);
        last_tick_ms_ = now_ms;
        has_local_sim_tick_ = true;
        last_local_sim_tick_ = input.sim_tick;
        return BroadcastToRemotePeers(msg);
    }

    const auto queued =
        EnqueueForPeer(kMpHostPeerId, local_next_outbound_sequence_, msg);
    if (!queued)
        return queued;
    last_tick_ms_ = now_ms;
    has_local_sim_tick_ = true;
    last_local_sim_tick_ = input.sim_tick;
    return {};
}

std::expected<void, MpSessionError> MpLobbySession::StepTime(
    const std::uint64_t now_ms) noexcept
{
    if (now_ms < last_tick_ms_)
        return std::unexpected(MpSessionError::ClockRegression);
    last_tick_ms_ = now_ms;

    if (state_ == MpSessionState::Disconnected)
        return {};

    if (role_ == MpSessionRole::Host)
    {
        std::array<bool, kMpMaxSquadSlots> timed_out{};
        std::size_t evictions = 0U;
        for (std::uint8_t i = 1U; i < kMpMaxSquadSlots; ++i)
        {
            if (peers_[i].active &&
                (now_ms - peers_[i].last_seen_ms) >=
                    limits_.heartbeat_timeout_ms)
            {
                timed_out[i] = true;
                ++evictions;
            }
        }
        if (evictions == 0U)
            return {};

        const std::size_t survivors = ActiveRemotePeerCount() - evictions;
        if (!HasOutboundRoom(evictions + survivors))
            return std::unexpected(MpSessionError::OutboundQueueFull);
        // Every active remote peer receives 1 datagram (Disconnect if evicted,
        // updated LobbySnapshot if surviving); preflight before any mutation.
        if (!HasSequenceHeadroomForRemotePeers(1U))
            return std::unexpected(MpSessionError::SequenceExhausted);

        for (std::uint8_t i = 1U; i < kMpMaxSquadSlots; ++i)
        {
            if (!timed_out[i])
                continue;
            const auto sent = EnqueueForPeer(peers_[i].peer_id,
                peers_[i].next_outbound_sequence,
                MpDisconnectMessage{
                    .session_id = session_id_,
                    .slot_index = i,
                    .reason = MpDisconnectReason::HeartbeatTimeout,
                });
            if (!sent)
                return sent;
            peers_[i] = PeerTracker{};
            slots_[i] = MpLobbySlotInfo{
                .slot_index = i,
                .occupied = false,
                .ready = false,
                .is_host = false,
                .player_name = MpSanitizedName{},
            };
            ++evicted_timeout_count_;
        }
        return BroadcastToRemotePeers(BuildSnapshot());
    }

    // Client time step: timeout check first, else periodic heartbeat.
    if ((now_ms - last_host_seen_ms_) >= limits_.heartbeat_timeout_ms)
    {
        last_disconnect_reason_ = MpDisconnectReason::HeartbeatTimeout;
        state_ = MpSessionState::Disconnected;
        return {};
    }
    if ((state_ == MpSessionState::Lobby || state_ == MpSessionState::InMatch) &&
        (now_ms - last_heartbeat_sent_ms_) >= limits_.heartbeat_interval_ms)
    {
        const auto queued = EnqueueForPeer(kMpHostPeerId,
            local_next_outbound_sequence_,
            MpHeartbeatMessage{
                .session_id = session_id_,
                .slot_index = local_slot_,
                .ping_token = next_heartbeat_token_,
            });
        if (!queued)
            return queued;
        ++next_heartbeat_token_;
        last_heartbeat_sent_ms_ = now_ms;
    }
    return {};
}

std::expected<void, MpSessionError> MpLobbySession::Shutdown(
    const std::uint64_t now_ms) noexcept
{
    if (now_ms < last_tick_ms_)
        return std::unexpected(MpSessionError::ClockRegression);
    if (state_ == MpSessionState::Disconnected)
        return {};
    last_tick_ms_ = now_ms;

    if (role_ == MpSessionRole::Host)
    {
        if (!HasOutboundRoom(ActiveRemotePeerCount()))
            return std::unexpected(MpSessionError::OutboundQueueFull);
        if (!HasSequenceHeadroomForRemotePeers(1U))
            return std::unexpected(MpSessionError::SequenceExhausted);
        for (std::uint8_t i = 1U; i < kMpMaxSquadSlots; ++i)
        {
            if (!peers_[i].active)
                continue;
            const auto sent = EnqueueForPeer(peers_[i].peer_id,
                peers_[i].next_outbound_sequence,
                MpDisconnectMessage{
                    .session_id = session_id_,
                    .slot_index = i,
                    .reason = MpDisconnectReason::HostShutdown,
                });
            if (!sent)
                return sent;
            peers_[i] = PeerTracker{};
        }
        InitEmptySlots(slots_);
        last_disconnect_reason_ = MpDisconnectReason::HostShutdown;
        state_ = MpSessionState::Disconnected;
        return {};
    }

    if (state_ == MpSessionState::Lobby || state_ == MpSessionState::InMatch)
    {
        const auto sent = EnqueueForPeer(kMpHostPeerId,
            local_next_outbound_sequence_,
            MpDisconnectMessage{
                .session_id = session_id_,
                .slot_index = local_slot_,
                .reason = MpDisconnectReason::Requested,
            });
        if (!sent)
            return sent;
    }
    last_disconnect_reason_ = MpDisconnectReason::Requested;
    state_ = MpSessionState::Disconnected;
    return {};
}

std::vector<MpOutboundDatagram> MpLobbySession::DrainOutbound() noexcept
{
    std::vector<MpOutboundDatagram> drained;
    drained.swap(outbound_);
    return drained;
}

std::vector<MpInputTickMessage> MpLobbySession::DrainReceivedInputs() noexcept
{
    std::vector<MpInputTickMessage> drained;
    drained.swap(received_inputs_);
    return drained;
}
} // namespace omega::multiplayer
