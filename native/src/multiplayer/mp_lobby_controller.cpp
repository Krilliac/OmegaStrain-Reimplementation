#include "omega/multiplayer/mp_lobby_controller.h"

#include <new>
#include <utility>

namespace omega::multiplayer
{
MpLobbyController::MpLobbyController(const MpSessionLimits limits) noexcept
    : limits_(limits)
{
}

std::expected<void, MpSessionError> MpLobbyController::HostLobby(
    const std::uint32_t session_id, const std::string_view lobby_name,
    const std::string_view host_player_name,
    const std::uint64_t now_ms) noexcept
{
    const auto parsed_lobby = MpSanitizedName::From(lobby_name);
    const auto parsed_host = MpSanitizedName::From(host_player_name);
    if (!parsed_lobby || !parsed_host)
    {
        last_error_code_ = MpSessionError::InvalidName;
        return std::unexpected(MpSessionError::InvalidName);
    }

    auto created = MpLobbySession::CreateHost(
        session_id, *parsed_lobby, *parsed_host, now_ms, limits_);
    if (!created)
    {
        last_error_code_ = created.error();
        return std::unexpected(created.error());
    }

    session_ = std::move(*created);
    connection_target_ = MpTextField{};
    last_error_code_.reset();
    stats_ = MpLobbyStats{};
    return {};
}

std::expected<void, MpSessionError> MpLobbyController::JoinDirect(
    const std::string_view player_name, const std::uint32_t client_nonce,
    const std::uint64_t now_ms) noexcept
{
    const auto parsed_player = MpSanitizedName::From(player_name);
    if (!parsed_player)
    {
        last_error_code_ = MpSessionError::InvalidName;
        return std::unexpected(MpSessionError::InvalidName);
    }

    auto created = MpLobbySession::CreateClient(
        *parsed_player, client_nonce, now_ms, limits_);
    if (!created)
    {
        last_error_code_ = created.error();
        return std::unexpected(created.error());
    }

    session_ = std::move(*created);
    connection_target_ = MpTextField{};
    last_error_code_.reset();
    stats_ = MpLobbyStats{};
    return {};
}

std::expected<bool, MpSessionError> MpLobbyController::ApplyMenuAction(
    const MpMenuAction& action, const std::string_view local_player_name,
    const std::uint32_t session_id_or_nonce,
    const std::uint64_t now_ms) noexcept
{
    switch (action.type)
    {
    case MpMenuActionType::StartHost:
    {
        const auto hosted = HostLobby(session_id_or_nonce,
            action.server_name.view(), local_player_name, now_ms);
        if (!hosted)
            return std::unexpected(hosted.error());
        return true;
    }
    case MpMenuActionType::Connect:
    {
        if (action.connection_target.empty())
        {
            last_error_code_ = MpSessionError::InvalidName;
            return std::unexpected(MpSessionError::InvalidName);
        }
        const auto joined =
            JoinDirect(local_player_name, session_id_or_nonce, now_ms);
        if (!joined)
            return std::unexpected(joined.error());
        connection_target_ = action.connection_target;
        return true;
    }
    case MpMenuActionType::None:
    case MpMenuActionType::JoinSelectedServer:
    case MpMenuActionType::RefreshServerList:
        return false;
    }
    last_error_code_ = MpSessionError::InvalidState;
    return std::unexpected(MpSessionError::InvalidState);
}

std::expected<void, MpSessionError> MpLobbyController::SetReady(
    const bool ready, const std::uint64_t now_ms) noexcept
{
    if (!session_)
    {
        last_error_code_ = MpSessionError::InvalidState;
        return std::unexpected(MpSessionError::InvalidState);
    }
    const auto res = session_->SetLocalReady(ready, now_ms);
    if (!res)
    {
        last_error_code_ = res.error();
        if (res.error() == MpSessionError::OutboundQueueFull)
            ++stats_.packets_dropped;
        return res;
    }
    return {};
}

std::expected<void, MpSessionError> MpLobbyController::StartMatch(
    const std::uint32_t match_seed, const std::uint16_t tick_rate_hz,
    const std::uint64_t now_ms) noexcept
{
    if (!session_)
    {
        last_error_code_ = MpSessionError::InvalidState;
        return std::unexpected(MpSessionError::InvalidState);
    }
    const auto res = session_->RequestStartMatch(match_seed, tick_rate_hz, now_ms);
    if (!res)
    {
        last_error_code_ = res.error();
        if (res.error() == MpSessionError::OutboundQueueFull)
            ++stats_.packets_dropped;
        return res;
    }
    return {};
}

std::expected<void, MpSessionError> MpLobbyController::SubmitInput(
    const MpLocalInputFrame& input, const std::uint64_t now_ms) noexcept
{
    if (!session_)
    {
        last_error_code_ = MpSessionError::InvalidState;
        return std::unexpected(MpSessionError::InvalidState);
    }
    const auto res = session_->SubmitLocalInputTick(input, now_ms);
    if (!res)
    {
        last_error_code_ = res.error();
        if (res.error() == MpSessionError::OutboundQueueFull)
            ++stats_.packets_dropped;
        return res;
    }
    return {};
}

std::expected<void, MpSessionError> MpLobbyController::LeaveLobby(
    const std::uint64_t now_ms) noexcept
{
    if (!session_)
    {
        last_error_code_ = MpSessionError::InvalidState;
        return std::unexpected(MpSessionError::InvalidState);
    }
    const auto res = session_->Shutdown(now_ms);
    if (!res)
    {
        last_error_code_ = res.error();
        if (res.error() == MpSessionError::OutboundQueueFull)
            ++stats_.packets_dropped;
        return res;
    }
    return {};
}

std::expected<std::vector<MpWireDatagram>, MpSessionError>
MpLobbyController::Step(const std::uint64_t now_ms) noexcept
{
    if (!session_)
        return std::vector<MpWireDatagram>{};

    const auto stepped = session_->StepTime(now_ms);
    if (!stepped)
    {
        last_error_code_ = stepped.error();
        if (stepped.error() == MpSessionError::OutboundQueueFull)
            ++stats_.packets_dropped;
        return std::unexpected(stepped.error());
    }
    stats_.peers_timed_out = session_->evicted_timeout_count();

    try
    {
        // Reserve before DrainOutbound() so a bad_alloc cannot discard drained
        // datagrams out of the session queue.
        std::vector<MpWireDatagram> wire_out;
        wire_out.reserve(session_->OutboundCount());
        auto pending = session_->DrainOutbound();
        for (auto& datagram : pending)
        {
            wire_out.push_back(MpWireDatagram{
                .peer_id = datagram.peer_id,
                .bytes = std::move(datagram.wire_bytes),
            });
        }
        stats_.packets_sent += static_cast<std::uint64_t>(wire_out.size());
        return wire_out;
    }
    catch (const std::bad_alloc&)
    {
        last_error_code_ = MpSessionError::AllocationFailed;
        return std::unexpected(MpSessionError::AllocationFailed);
    }
}

std::expected<void, MpSessionError> MpLobbyController::ReceiveDatagram(
    const std::uint32_t peer_id, const std::span<const std::byte> wire_bytes,
    const std::uint64_t now_ms) noexcept
{
    if (!session_)
    {
        ++stats_.packets_dropped;
        last_error_code_ = MpSessionError::InvalidState;
        return std::unexpected(MpSessionError::InvalidState);
    }

    // Forward directly to IngestWirePacket (single CRC-32 decode, preserving
    // Disconnected and ClockRegression precedence over ProtocolError).
    const auto res = session_->IngestWirePacket(peer_id, wire_bytes, now_ms);
    if (!res)
    {
        ++stats_.packets_rejected;
        if (res.error() == MpSessionError::ProtocolError)
        {
            ++stats_.packets_corrupted;
        }
        else if (res.error() == MpSessionError::StaleOrOutOfWindowSequence ||
                 res.error() == MpSessionError::StaleSimulationTick)
        {
            ++stats_.packets_duplicate_or_reordered;
        }
        else if (res.error() == MpSessionError::OutboundQueueFull ||
                 res.error() == MpSessionError::InputQueueFull)
        {
            ++stats_.packets_dropped;
        }
        last_error_code_ = res.error();
        return res;
    }

    ++stats_.packets_received;
    return {};
}

std::vector<MpInputTickMessage>
MpLobbyController::DrainReceivedInputs() noexcept
{
    if (!session_)
        return {};
    return session_->DrainReceivedInputs();
}

MpLobbyViewModel MpLobbyController::ViewModel() const noexcept
{
    MpLobbyViewModel view{};
    view.last_error_code = last_error_code_;
    view.stats = stats_;
    for (std::uint8_t i = 0U; i < kMpMaxSquadSlots; ++i)
        view.slots[i].slot_index = i;

    if (!session_)
        return view;

    view.active = session_->state() != MpSessionState::Disconnected;
    view.role = session_->role();
    view.state = session_->state();
    view.phase = session_->phase();
    view.session_id = session_->session_id();
    view.lobby_name = session_->lobby_name();
    view.connected_count = session_->ConnectedPlayerCount();
    view.local_slot = session_->local_slot();
    view.can_start_match =
        session_->role() == MpSessionRole::Host &&
        session_->state() == MpSessionState::Lobby &&
        session_->phase() == MpLobbyPhase::Lobby &&
        session_->AllConnectedPlayersReady();
    view.match_seed = session_->match_seed();
    view.tick_rate_hz = session_->tick_rate_hz();
    view.last_reject_reason = session_->last_reject_reason();
    view.last_disconnect_reason = session_->last_disconnect_reason();
    view.stats.peers_timed_out = session_->evicted_timeout_count();

    const auto& raw_slots = session_->slots();
    for (std::uint8_t i = 0U; i < kMpMaxSquadSlots; ++i)
    {
        view.slots[i] = MpLobbySlotView{
            .slot_index = raw_slots[i].slot_index,
            .occupied = raw_slots[i].occupied,
            .ready = raw_slots[i].ready,
            .is_host = raw_slots[i].is_host,
            .player_name = raw_slots[i].player_name,
        };
    }
    return view;
}

void MpLobbyController::Reset() noexcept
{
    session_.reset();
    connection_target_ = MpTextField{};
    last_error_code_.reset();
    stats_ = MpLobbyStats{};
}
} // namespace omega::multiplayer
