#include "omega/multiplayer_net/mp_session_runner.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace omega::multiplayer_net
{
namespace
{
[[nodiscard]] bool HasMagicPrefix(
    const std::span<const std::byte> bytes,
    const std::array<std::byte, 8U>& magic) noexcept
{
    if (bytes.size() < magic.size())
        return false;
    for (std::size_t i = 0U; i < magic.size(); ++i)
    {
        if (bytes[i] != magic[i])
            return false;
    }
    return true;
}

void SendCoopBatch(
    MpUdpTransport& transport,
    const std::uint32_t session_id,
    const std::uint32_t peer_id,
    const std::span<const omega::multiplayer::CoopGameplayEvent> batch,
    std::uint64_t& packets_sent) noexcept
{
    if (batch.empty())
        return;
    const auto encoded =
        omega::multiplayer::EncodeCoopEventBatchPacket(session_id, batch);
    if (encoded && transport.SendToPeer(peer_id, *encoded).has_value())
        ++packets_sent;
}
} // namespace

MpSessionRunner::~MpSessionRunner() noexcept
{
    if (running_)
        Stop(current_time_ms_);
}

std::expected<void, MpSessionRunnerError> MpSessionRunner::StartHost(
    const MpSessionRunnerHostConfig& config,
    const std::uint64_t now_ms) noexcept
{
    if (running_)
        return std::unexpected(MpSessionRunnerError::AlreadyRunning);
    if (config.session_id == 0U ||
        !config.bind_endpoint.IsValidBindAddress() ||
        config.tick_rate_hz < omega::multiplayer::kMpMinTickRateHz ||
        config.tick_rate_hz > omega::multiplayer::kMpMaxTickRateHz ||
        config.min_players_to_auto_start == 0U ||
        config.min_players_to_auto_start > omega::multiplayer::kMpMaxSquadSlots ||
        !config.session_limits.IsValid())
    {
        return std::unexpected(MpSessionRunnerError::InvalidConfig);
    }

    MpUdpTransportOptions transport_opts{};
    transport_opts.bind_endpoint = config.bind_endpoint;
    transport_opts.auto_register_inbound_peers = true;
    auto bound = MpUdpTransport::Bind(transport_opts);
    if (!bound)
        return std::unexpected(MpSessionRunnerError::TransportFailed);

    omega::multiplayer::MpLobbyController candidate_controller(config.session_limits);
    if (const auto hosted = candidate_controller.HostLobby(
            config.session_id, config.lobby_name, config.host_player_name, now_ms);
        !hosted)
    {
        return std::unexpected(MpSessionRunnerError::ControllerFailed);
    }
    if (config.auto_start_when_ready)
    {
        if (const auto ready = candidate_controller.SetReady(true, now_ms); !ready)
            return std::unexpected(MpSessionRunnerError::ControllerFailed);
    }

    transport_ = std::move(*bound);
    controller_ = std::move(candidate_controller);
    running_ = true;
    role_ = omega::multiplayer::MpSessionRole::Host;
    current_time_ms_ = now_ms;
    sub_ms_remainder_ = 0.0;
    interpolation_delay_ms_ = config.interpolation_delay_ms;
    host_match_seed_ = config.match_seed;
    host_tick_rate_hz_ = config.tick_rate_hz;
    host_auto_start_ = config.auto_start_when_ready;
    host_min_players_to_auto_start_ = config.min_players_to_auto_start;
    client_auto_ready_ = false;
    client_ready_sent_ = false;
    client_hello_retry_interval_ms_ = kMpSessionRunnerDefaultHelloRetryIntervalMs;
    client_hello_max_attempts_ = kMpSessionRunnerDefaultHelloMaxAttempts;
    client_hello_attempts_sent_ = 0U;
    client_last_hello_sent_ms_ = 0U;
    client_hello_wire_bytes_.clear();
    next_auto_peer_id_ = 1U;
    slot_to_peer_id_.fill(std::nullopt);
    last_observed_slot_names_.fill(std::nullopt);
    for (auto& history : remote_poses_)
        history.Clear();
    ResetCoopEventState();
    stats_ = {};
    return {};
}

std::expected<void, MpSessionRunnerError> MpSessionRunner::StartClient(
    const MpSessionRunnerClientConfig& config,
    const std::uint64_t now_ms) noexcept
{
    if (running_)
        return std::unexpected(MpSessionRunnerError::AlreadyRunning);
    if (!config.host_endpoint.IsValidSendTarget() ||
        !config.bind_endpoint.IsValidBindAddress() ||
        config.client_nonce == 0U ||
        config.hello_retry_interval_ms < kMpSessionRunnerMinHelloRetryIntervalMs ||
        config.hello_retry_interval_ms > kMpSessionRunnerMaxHelloRetryIntervalMs ||
        config.hello_max_attempts == 0U ||
        config.hello_max_attempts > kMpSessionRunnerMaxHelloAttempts ||
        !config.session_limits.IsValid())
    {
        return std::unexpected(MpSessionRunnerError::InvalidConfig);
    }

    MpUdpTransportOptions transport_opts{};
    transport_opts.bind_endpoint = config.bind_endpoint;
    transport_opts.auto_register_inbound_peers = false;
    auto bound = MpUdpTransport::Bind(transport_opts);
    if (!bound)
        return std::unexpected(MpSessionRunnerError::TransportFailed);

    if (const auto reg = bound->RegisterPeer(
            omega::multiplayer::kMpHostPeerId, config.host_endpoint);
        !reg)
    {
        return std::unexpected(MpSessionRunnerError::TransportFailed);
    }

    omega::multiplayer::MpLobbyController candidate_controller(config.session_limits);
    if (const auto joined = candidate_controller.JoinDirect(
            config.player_name, config.client_nonce, now_ms);
        !joined)
    {
        return std::unexpected(MpSessionRunnerError::ControllerFailed);
    }

    auto initial_outbound = candidate_controller.Step(now_ms);
    if (!initial_outbound)
    {
        if (initial_outbound.error() == omega::multiplayer::MpSessionError::AllocationFailed)
            return std::unexpected(MpSessionRunnerError::AllocationFailed);
        return std::unexpected(MpSessionRunnerError::ControllerFailed);
    }

    std::vector<std::byte> hello_wire_bytes;
    for (const auto& wire : *initial_outbound)
    {
        if (wire.peer_id != omega::multiplayer::kMpHostPeerId)
            continue;
        const auto decoded = omega::multiplayer::DecodeMpPacket(wire.bytes);
        if (decoded &&
            omega::multiplayer::MessageTypeOf(decoded->payload) ==
                omega::multiplayer::MpMessageType::Hello)
        {
            try
            {
                hello_wire_bytes = wire.bytes;
            }
            catch (const std::bad_alloc&)
            {
                return std::unexpected(MpSessionRunnerError::AllocationFailed);
            }
            break;
        }
    }

    transport_ = std::move(*bound);
    controller_ = std::move(candidate_controller);
    running_ = true;
    role_ = omega::multiplayer::MpSessionRole::Client;
    current_time_ms_ = now_ms;
    sub_ms_remainder_ = 0.0;
    interpolation_delay_ms_ = config.interpolation_delay_ms;
    client_auto_ready_ = config.auto_ready;
    client_ready_sent_ = false;
    client_hello_retry_interval_ms_ = config.hello_retry_interval_ms;
    client_hello_max_attempts_ = config.hello_max_attempts;
    client_hello_attempts_sent_ = hello_wire_bytes.empty() ? 0U : 1U;
    client_last_hello_sent_ms_ = now_ms;
    client_hello_wire_bytes_ = std::move(hello_wire_bytes);
    next_auto_peer_id_ = 1U;
    slot_to_peer_id_.fill(std::nullopt);
    slot_to_peer_id_[0U] = omega::multiplayer::kMpHostPeerId;
    last_observed_slot_names_.fill(std::nullopt);
    for (auto& history : remote_poses_)
        history.Clear();
    ResetCoopEventState();
    stats_ = {};

    // Dispatch initial Hello immediately so peers see the client without extra wait.
    // Transient OS send errors before the host binds its UDP port are absorbed;
    // StepClientHelloRetry() retransmits on hello_retry_interval_ms_.
    for (const auto& wire : *initial_outbound)
    {
        if (transport_.SendToPeer(wire.peer_id, wire.bytes).has_value())
            ++stats_.lobby_packets_sent;
    }
    return {};
}

void MpSessionRunner::Stop(const std::uint64_t now_ms) noexcept
{
    if (!running_)
        return;

    const std::uint64_t stop_ms = std::max(now_ms, current_time_ms_);
    (void)controller_.LeaveLobby(stop_ms);
    FlushOutboundLobbyDatagrams(stop_ms);

    transport_.Close();
    controller_.Reset();
    running_ = false;
    role_.reset();
    slot_to_peer_id_.fill(std::nullopt);
    last_observed_slot_names_.fill(std::nullopt);
    for (auto& history : remote_poses_)
        history.Clear();
    ResetCoopEventState();
    client_ready_sent_ = false;
    client_hello_retry_interval_ms_ = kMpSessionRunnerDefaultHelloRetryIntervalMs;
    client_hello_max_attempts_ = kMpSessionRunnerDefaultHelloMaxAttempts;
    client_hello_attempts_sent_ = 0U;
    client_last_hello_sent_ms_ = 0U;
    client_hello_wire_bytes_.clear();
}

std::expected<void, MpSessionRunnerError> MpSessionRunner::Step(
    const double dt_seconds,
    const omega::multiplayer::SandboxActorPoseFrame& local_pose) noexcept
{
    if (!running_)
        return std::unexpected(MpSessionRunnerError::NotRunning);
    if (!std::isfinite(dt_seconds) || dt_seconds < 0.0 ||
        dt_seconds > kMpSessionRunnerMaxStepDtSeconds)
    {
        return std::unexpected(MpSessionRunnerError::InvalidDeltaTime);
    }
    if (!omega::multiplayer::ValidateSandboxActorPoseFrame(local_pose).has_value())
        return std::unexpected(MpSessionRunnerError::InvalidLocalPose);

    const double total_ms = dt_seconds * 1000.0 + sub_ms_remainder_;
    const double whole_ms_double = std::floor(total_ms);
    const std::uint64_t advance_ms =
        (!std::isfinite(whole_ms_double) || whole_ms_double <= 0.0)
            ? 0ULL
            : static_cast<std::uint64_t>(whole_ms_double);
    const double next_remainder = std::max(0.0, total_ms - whole_ms_double);

    const std::uint64_t next_ms =
        (advance_ms > std::numeric_limits<std::uint64_t>::max() - current_time_ms_)
            ? std::numeric_limits<std::uint64_t>::max()
            : (current_time_ms_ + advance_ms);
    const auto stepped = StepAt(next_ms, local_pose);
    if (stepped)
        sub_ms_remainder_ = next_remainder;
    return stepped;
}

std::expected<void, MpSessionRunnerError> MpSessionRunner::StepAt(
    const std::uint64_t now_ms,
    const omega::multiplayer::SandboxActorPoseFrame& local_pose) noexcept
{
    if (!running_)
        return std::unexpected(MpSessionRunnerError::NotRunning);
    if (now_ms < current_time_ms_)
        return std::unexpected(MpSessionRunnerError::ClockRegression);
    if (!omega::multiplayer::ValidateSandboxActorPoseFrame(local_pose).has_value())
        return std::unexpected(MpSessionRunnerError::InvalidLocalPose);

    current_time_ms_ = now_ms;

    // 1. Drain bounded batch of inbound UDP datagrams (OOMP0001, OOPOSE01, OOCOOP01).
    const std::size_t max_batch = transport_.options().max_receive_batch;
    for (std::size_t i = 0U; i < max_batch; ++i)
    {
        auto received = transport_.TryReceive();
        if (!received)
        {
            if (received.error() == MpUdpTransportError::PacketEmpty ||
                received.error() == MpUdpTransportError::PacketTooLarge)
            {
                ++stats_.unknown_packets_dropped;
                continue;
            }
            // Absorb transient ICMP ECONNREFUSED/WSAECONNRESET receive errors
            // while a client is waiting for the host to bind its UDP port.
            if (received.error() == MpUdpTransportError::ReceiveFailed &&
                role_ == omega::multiplayer::MpSessionRole::Client &&
                controller_.ViewModel().state ==
                    omega::multiplayer::MpSessionState::Connecting)
            {
                break;
            }
            return std::unexpected(MpSessionRunnerError::TransportFailed);
        }
        if (!received->has_value())
            break;

        const MpUdpDatagram& datagram = **received;
        if (HasMagicPrefix(datagram.bytes, omega::multiplayer::kMpProtocolMagic))
        {
            HandleInboundLobbyDatagram(datagram, now_ms);
        }
        else if (HasMagicPrefix(datagram.bytes, omega::multiplayer::kMpPoseProtocolMagic))
        {
            HandleInboundPoseDatagram(datagram, now_ms);
        }
        else if (HasMagicPrefix(datagram.bytes, omega::multiplayer::kMpCoopProtocolMagic))
        {
            HandleInboundCoopEventDatagram(datagram);
        }
        else if (omega::multiplayer::IsMpDiscoveryDatagram(datagram.bytes))
        {
            HandleInboundDiscoveryDatagram(datagram);
        }
        else
        {
            ++stats_.unknown_packets_dropped;
        }
    }

    // 2. Drive automatic client readiness and host match start when configured.
    const auto vm_before_step = controller_.ViewModel();
    if (role_ == omega::multiplayer::MpSessionRole::Client &&
        client_auto_ready_ && !client_ready_sent_ &&
        vm_before_step.state == omega::multiplayer::MpSessionState::Lobby)
    {
        if (controller_.SetReady(true, now_ms).has_value())
            client_ready_sent_ = true;
    }
    else if (role_ == omega::multiplayer::MpSessionRole::Host &&
             host_auto_start_ &&
             vm_before_step.state == omega::multiplayer::MpSessionState::Lobby &&
             vm_before_step.connected_count >= host_min_players_to_auto_start_ &&
             vm_before_step.can_start_match)
    {
        (void)controller_.StartMatch(host_match_seed_, host_tick_rate_hz_, now_ms);
    }

    // 3. Step lobby timers and flush outbound OOMP0001 datagrams.
    FlushOutboundLobbyDatagrams(now_ms);

    // 3b. Retransmit signed OOMP0001 Hello while awaiting Welcome (or fail
    //     closed cleanly to Disconnected once hello_max_attempts is exhausted).
    StepClientHelloRetry(now_ms);

    // 4. Clean up pose histories for any slots that disconnected or timed out.
    ReconcileDisconnectedSlots();

    // 5. Transmit local pose (client -> host) or broadcast pose batch (host -> clients).
    BroadcastOrSendPoses(local_pose);

    // 6. Flush pending local and relayed OOCOOP01 co-op event batches.
    FlushOutboundCoopEvents();

    return {};
}

std::expected<void, MpSessionRunnerError> MpSessionRunner::SetReady(
    const bool ready, const std::uint64_t now_ms) noexcept
{
    if (!running_)
        return std::unexpected(MpSessionRunnerError::NotRunning);
    if (now_ms < current_time_ms_)
        return std::unexpected(MpSessionRunnerError::ClockRegression);
    current_time_ms_ = now_ms;
    const auto updated = controller_.SetReady(ready, now_ms);
    if (!updated)
        return std::unexpected(MpSessionRunnerError::ControllerFailed);
    if (role_ == omega::multiplayer::MpSessionRole::Client)
        client_ready_sent_ = ready;
    FlushOutboundLobbyDatagrams(now_ms);
    return {};
}

std::expected<void, MpSessionRunnerError> MpSessionRunner::RequestStartMatch(
    const std::uint64_t now_ms) noexcept
{
    if (!running_)
        return std::unexpected(MpSessionRunnerError::NotRunning);
    if (now_ms < current_time_ms_)
        return std::unexpected(MpSessionRunnerError::ClockRegression);
    current_time_ms_ = now_ms;
    const auto started = controller_.StartMatch(host_match_seed_, host_tick_rate_hz_, now_ms);
    if (!started)
        return std::unexpected(MpSessionRunnerError::ControllerFailed);
    FlushOutboundLobbyDatagrams(now_ms);
    return {};
}

std::expected<std::uint32_t, MpSessionRunnerError>
MpSessionRunner::QueueLocalCoopEvent(
    omega::multiplayer::CoopGameplayEvent event) noexcept
{
    if (!running_)
        return std::unexpected(MpSessionRunnerError::NotRunning);

    const auto vm = controller_.ViewModel();
    if (!vm.active || vm.session_id == 0U ||
        vm.state != omega::multiplayer::MpSessionState::InMatch ||
        vm.local_slot >= omega::multiplayer::kMpMaxSquadSlots)
    {
        return std::unexpected(MpSessionRunnerError::ControllerFailed);
    }

    if (outbound_coop_events_.size() >= kMpSessionRunnerMaxOutboundCoopEvents)
        return std::unexpected(MpSessionRunnerError::CoopEventQueueFull);

    if (next_local_coop_event_seq_ == std::numeric_limits<std::uint32_t>::max())
        return std::unexpected(MpSessionRunnerError::InvalidCoopEvent);

    const std::uint32_t assigned_seq = next_local_coop_event_seq_ + 1U;
    event.peer_slot =
        (role_ == omega::multiplayer::MpSessionRole::Host)
            ? static_cast<std::uint8_t>(0U)
            : vm.local_slot;
    event.event_seq = assigned_seq;

    if (!omega::multiplayer::ValidateCoopGameplayEvent(event).has_value())
        return std::unexpected(MpSessionRunnerError::InvalidCoopEvent);

    try
    {
        outbound_coop_events_.push_back(event);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MpSessionRunnerError::AllocationFailed);
    }

    next_local_coop_event_seq_ = assigned_seq;
    if (event.kind == omega::multiplayer::CoopEventKind::ObjectiveCompleted)
        shared_objective_mask_ |= event.mask;
    else if (event.kind == omega::multiplayer::CoopEventKind::CheckpointSynced)
        shared_checkpoint_mask_ |= event.mask;

    return assigned_seq;
}

std::vector<omega::multiplayer::CoopGameplayEvent>
MpSessionRunner::DrainReceivedCoopEvents() noexcept
{
    std::vector<omega::multiplayer::CoopGameplayEvent> drained;
    drained.swap(inbound_coop_events_);
    return drained;
}

std::vector<RemotePeerPoseSnapshot> MpSessionRunner::RemotePeerSnapshots() const noexcept
{
    try
    {
        std::vector<RemotePeerPoseSnapshot> snapshots;
        const auto vm = controller_.ViewModel();
        if (!vm.active)
            return snapshots;
        snapshots.reserve(omega::multiplayer::kMpMaxSquadSlots);
        for (std::uint8_t slot = 0U; slot < omega::multiplayer::kMpMaxSquadSlots; ++slot)
        {
            if (slot == vm.local_slot)
                continue;
            const auto& slot_view = vm.slots[slot];
            if (!slot_view.occupied)
                continue;
            const auto snap = FindRemotePeerSnapshot(slot);
            if (snap.has_value())
                snapshots.push_back(*snap);
        }
        return snapshots;
    }
    catch (const std::bad_alloc&)
    {
        return {};
    }
}

std::optional<RemotePeerPoseSnapshot> MpSessionRunner::FindRemotePeerSnapshot(
    const std::uint8_t slot_index) const noexcept
{
    if (slot_index >= omega::multiplayer::kMpMaxSquadSlots)
        return std::nullopt;
    const auto vm = controller_.ViewModel();
    if (!vm.active || slot_index == vm.local_slot)
        return std::nullopt;
    const auto& slot_view = vm.slots[slot_index];
    if (!slot_view.occupied)
        return std::nullopt;

    RemotePeerPoseSnapshot snap{};
    snap.slot_index = slot_index;
    snap.occupied = true;
    snap.player_name = slot_view.player_name;

    const auto& history = remote_poses_[slot_index];
    const auto latest = history.Latest();
    if (latest.has_value())
    {
        snap.has_pose = true;
        snap.latest_pose = *latest;
        const auto interp =
            history.SampleInterpolated(current_time_ms_, interpolation_delay_ms_);
        snap.interpolated_pose = interp.has_value() ? *interp : *latest;
        snap.last_pose_received_ms = history.LastReceivedMs();
        snap.pose_frames_received = history.TotalAccepted();
    }
    return snap;
}

std::uint32_t MpSessionRunner::FindUnusedNonHostPeerId() const noexcept
{
    std::uint32_t candidate = next_auto_peer_id_;
    for (std::size_t attempt = 0U; attempt <= kMpUdpMaxPeers + 1U; ++attempt)
    {
        if (candidate != omega::multiplayer::kMpHostPeerId &&
            !transport_.FindPeerEndpoint(candidate).has_value())
        {
            return candidate;
        }
        candidate = (candidate == std::numeric_limits<std::uint32_t>::max())
                        ? 1U
                        : (candidate + 1U);
    }
    return 1U;
}

void MpSessionRunner::ResetCoopEventState() noexcept
{
    coop_event_journal_.Clear();
    outbound_coop_events_.clear();
    relay_coop_events_.clear();
    inbound_coop_events_.clear();
    next_local_coop_event_seq_ = 0U;
    shared_objective_mask_ = 0U;
    shared_checkpoint_mask_ = 0U;
}

void MpSessionRunner::ClearPeerSlotBinding(const std::uint32_t peer_id) noexcept
{
    for (std::uint8_t slot = 0U; slot < omega::multiplayer::kMpMaxSquadSlots; ++slot)
    {
        if (slot_to_peer_id_[slot] == peer_id)
        {
            slot_to_peer_id_[slot].reset();
            if (!remote_poses_[slot].Empty())
                ++stats_.peers_disconnected_cleaned;
            remote_poses_[slot].Clear();
            coop_event_journal_.ClearSlot(slot);
            last_observed_slot_names_[slot].reset();
        }
    }
}

void MpSessionRunner::HandleInboundLobbyDatagram(
    const MpUdpDatagram& datagram,
    const std::uint64_t now_ms) noexcept
{
    ++stats_.lobby_packets_received;
    std::optional<std::uint32_t> peer_id = transport_.FindPeerId(datagram.sender);
    bool auto_registered = false;

    if (!peer_id)
    {
        if (role_ != omega::multiplayer::MpSessionRole::Host)
        {
            ++stats_.lobby_packets_rejected;
            return;
        }
        const auto decoded = omega::multiplayer::DecodeMpPacket(datagram.bytes);
        if (!decoded ||
            omega::multiplayer::MessageTypeOf(decoded->payload) !=
                omega::multiplayer::MpMessageType::Hello)
        {
            ++stats_.lobby_packets_rejected;
            return;
        }
        const std::uint32_t candidate_id = FindUnusedNonHostPeerId();
        next_auto_peer_id_ =
            (candidate_id == std::numeric_limits<std::uint32_t>::max())
                ? 1U
                : (candidate_id + 1U);
        if (!transport_.RegisterPeer(candidate_id, datagram.sender).has_value())
        {
            ++stats_.lobby_packets_rejected;
            return;
        }
        peer_id = candidate_id;
        auto_registered = true;
    }

    const auto delivered = controller_.ReceiveDatagram(*peer_id, datagram.bytes, now_ms);
    if (!delivered)
    {
        ++stats_.lobby_packets_rejected;
        if (auto_registered)
            (void)transport_.UnregisterPeer(*peer_id);
        return;
    }

    if (role_ == omega::multiplayer::MpSessionRole::Host &&
        *peer_id != omega::multiplayer::kMpHostPeerId)
    {
        const auto decoded = omega::multiplayer::DecodeMpPacket(datagram.bytes);
        if (decoded &&
            omega::multiplayer::MessageTypeOf(decoded->payload) ==
                omega::multiplayer::MpMessageType::Disconnect)
        {
            ClearPeerSlotBinding(*peer_id);
            (void)transport_.UnregisterPeer(*peer_id);
        }
    }

    ReconcileDisconnectedSlots();
}

void MpSessionRunner::HandleInboundPoseDatagram(
    const MpUdpDatagram& datagram,
    const std::uint64_t now_ms) noexcept
{
    const auto vm = controller_.ViewModel();
    if (!vm.active || vm.session_id == 0U ||
        vm.state != omega::multiplayer::MpSessionState::InMatch)
    {
        ++stats_.pose_packets_rejected;
        return;
    }

    const auto peer_id = transport_.FindPeerId(datagram.sender);
    if (!peer_id)
    {
        ++stats_.pose_packets_rejected;
        return;
    }

    const auto decoded = omega::multiplayer::DecodeSandboxActorPoseBatchPacket(datagram.bytes);
    if (!decoded || decoded->session_id != vm.session_id)
    {
        ++stats_.pose_packets_rejected;
        return;
    }

    if (role_ == omega::multiplayer::MpSessionRole::Host)
    {
        // Clients transmit strictly single-pose packets authenticated to their own slot.
        if (decoded->kind != omega::multiplayer::MpPosePacketKind::SinglePose ||
            decoded->count != 1U)
        {
            ++stats_.pose_packets_rejected;
            return;
        }
        const auto& frame = decoded->frames[0U];
        if (frame.peer_slot == vm.local_slot ||
            slot_to_peer_id_[frame.peer_slot] != *peer_id)
        {
            ++stats_.pose_packets_rejected;
            return;
        }
        ++stats_.pose_packets_received;
        if (!remote_poses_[frame.peer_slot].Push(frame, now_ms))
            ++stats_.pose_frames_stale_or_dropped;
        return;
    }

    // Client role: accept pose packets strictly from the host endpoint.
    if (*peer_id != omega::multiplayer::kMpHostPeerId)
    {
        ++stats_.pose_packets_rejected;
        return;
    }

    ++stats_.pose_packets_received;
    for (std::uint8_t i = 0U; i < decoded->count; ++i)
    {
        const auto& frame = decoded->frames[i];
        if (frame.peer_slot == vm.local_slot)
            continue;
        if (!vm.slots[frame.peer_slot].occupied)
            continue;
        if (!remote_poses_[frame.peer_slot].Push(frame, now_ms))
            ++stats_.pose_frames_stale_or_dropped;
    }
}

void MpSessionRunner::HandleInboundCoopEventDatagram(
    const MpUdpDatagram& datagram) noexcept
{
    const auto vm = controller_.ViewModel();
    if (!vm.active || vm.session_id == 0U ||
        vm.state != omega::multiplayer::MpSessionState::InMatch)
    {
        ++stats_.coop_event_packets_rejected;
        return;
    }

    const auto peer_id = transport_.FindPeerId(datagram.sender);
    if (!peer_id)
    {
        ++stats_.coop_event_packets_rejected;
        return;
    }

    const bool client_role = (role_ == omega::multiplayer::MpSessionRole::Client);
    const bool host_role = (role_ == omega::multiplayer::MpSessionRole::Host);
    if (client_role && *peer_id != omega::multiplayer::kMpHostPeerId)
    {
        ++stats_.coop_event_packets_rejected;
        return;
    }

    const auto decoded = omega::multiplayer::DecodeCoopEventBatchPacket(datagram.bytes);
    if (!decoded || decoded->session_id != vm.session_id)
    {
        ++stats_.coop_event_packets_rejected;
        return;
    }

    const auto events = decoded->EventsSpan();
    if (host_role)
    {
        // Fail closed atomically if any event in the batch impersonates another
        // peer's squad slot, targets an unoccupied slot, or impersonates the
        // host's own slot.
        for (const auto& ev : events)
        {
            if (ev.peer_slot >= omega::multiplayer::kMpMaxSquadSlots ||
                ev.peer_slot == vm.local_slot ||
                !vm.slots[ev.peer_slot].occupied ||
                slot_to_peer_id_[ev.peer_slot] != *peer_id)
            {
                ++stats_.coop_event_packets_rejected;
                return;
            }
        }
    }

    std::array<std::size_t, omega::multiplayer::kMpMaxSquadSlots> relay_count_by_slot{};
    if (host_role)
    {
        for (const auto& queued : relay_coop_events_)
        {
            if (queued.peer_slot < omega::multiplayer::kMpMaxSquadSlots)
                ++relay_count_by_slot[queued.peer_slot];
        }
    }

    ++stats_.coop_event_packets_received;
    for (const auto& ev : events)
    {
        if (client_role &&
            (ev.peer_slot >= omega::multiplayer::kMpMaxSquadSlots ||
             ev.peer_slot == vm.local_slot ||
             !vm.slots[ev.peer_slot].occupied))
        {
            ++stats_.coop_events_deduplicated;
            continue;
        }

        if (inbound_coop_events_.size() >= kMpSessionRunnerMaxInboundCoopEvents ||
            (host_role &&
             (relay_coop_events_.size() >= kMpSessionRunnerMaxRelayCoopEvents ||
              relay_count_by_slot[ev.peer_slot] >=
                  kMpSessionRunnerMaxPerPeerRelayCoopEvents)))
        {
            ++stats_.coop_events_dropped_overflow;
            continue;
        }

        try
        {
            if (inbound_coop_events_.size() == inbound_coop_events_.capacity())
            {
                const std::size_t next_cap = std::min(
                    kMpSessionRunnerMaxInboundCoopEvents,
                    std::max<std::size_t>(16U, inbound_coop_events_.capacity() * 2U));
                inbound_coop_events_.reserve(next_cap);
            }
            if (host_role &&
                relay_coop_events_.size() == relay_coop_events_.capacity())
            {
                const std::size_t next_cap = std::min(
                    kMpSessionRunnerMaxRelayCoopEvents,
                    std::max<std::size_t>(16U, relay_coop_events_.capacity() * 2U));
                relay_coop_events_.reserve(next_cap);
            }
        }
        catch (const std::bad_alloc&)
        {
            ++stats_.coop_events_dropped_overflow;
            continue;
        }

        if (!coop_event_journal_.TryAccept(ev))
        {
            ++stats_.coop_events_deduplicated;
            continue;
        }

        if (ev.kind == omega::multiplayer::CoopEventKind::ObjectiveCompleted)
            shared_objective_mask_ |= ev.mask;
        else if (ev.kind == omega::multiplayer::CoopEventKind::CheckpointSynced)
            shared_checkpoint_mask_ |= ev.mask;

        inbound_coop_events_.push_back(ev);
        if (host_role)
        {
            relay_coop_events_.push_back(ev);
            ++relay_count_by_slot[ev.peer_slot];
        }
    }
}

void MpSessionRunner::FlushOutboundLobbyDatagrams(const std::uint64_t now_ms) noexcept
{
    auto outbound = controller_.Step(now_ms);
    if (!outbound)
        return;

    for (const auto& wire : *outbound)
    {
        if (role_ == omega::multiplayer::MpSessionRole::Host &&
            wire.peer_id != omega::multiplayer::kMpHostPeerId)
        {
            const auto decoded = omega::multiplayer::DecodeMpPacket(wire.bytes);
            if (decoded)
            {
                if (const auto* welcome =
                        std::get_if<omega::multiplayer::MpWelcomeMessage>(&decoded->payload))
                {
                    if (welcome->assigned_slot < omega::multiplayer::kMpMaxSquadSlots)
                    {
                        slot_to_peer_id_[welcome->assigned_slot] = wire.peer_id;
                        remote_poses_[welcome->assigned_slot].Clear();
                        coop_event_journal_.ClearSlot(welcome->assigned_slot);
                    }
                }
            }
        }

        if (transport_.SendToPeer(wire.peer_id, wire.bytes).has_value())
            ++stats_.lobby_packets_sent;

        if (role_ == omega::multiplayer::MpSessionRole::Host &&
            wire.peer_id != omega::multiplayer::kMpHostPeerId)
        {
            const auto decoded = omega::multiplayer::DecodeMpPacket(wire.bytes);
            if (decoded)
            {
                const auto msg_type = omega::multiplayer::MessageTypeOf(decoded->payload);
                if (msg_type == omega::multiplayer::MpMessageType::Reject ||
                    msg_type == omega::multiplayer::MpMessageType::Disconnect)
                {
                    ClearPeerSlotBinding(wire.peer_id);
                    (void)transport_.UnregisterPeer(wire.peer_id);
                }
            }
        }
    }
}

void MpSessionRunner::StepClientHelloRetry(const std::uint64_t now_ms) noexcept
{
    if (role_ != omega::multiplayer::MpSessionRole::Client ||
        client_hello_wire_bytes_.empty())
    {
        return;
    }

    const auto vm = controller_.ViewModel();
    if (vm.state != omega::multiplayer::MpSessionState::Connecting)
    {
        client_hello_wire_bytes_.clear();
        return;
    }

    if (now_ms < client_last_hello_sent_ms_ ||
        (now_ms - client_last_hello_sent_ms_) < client_hello_retry_interval_ms_)
    {
        return;
    }

    if (client_hello_attempts_sent_ >= client_hello_max_attempts_)
    {
        client_hello_wire_bytes_.clear();
        (void)controller_.LeaveLobby(now_ms);
        return;
    }

    if (transport_.SendToPeer(
            omega::multiplayer::kMpHostPeerId, client_hello_wire_bytes_)
            .has_value())
    {
        ++stats_.lobby_packets_sent;
        ++stats_.hello_retries_sent;
    }
    ++client_hello_attempts_sent_;
    client_last_hello_sent_ms_ = now_ms;
}

void MpSessionRunner::ReconcileDisconnectedSlots() noexcept
{
    const auto vm = controller_.ViewModel();
    if (!vm.active)
    {
        for (std::uint8_t slot = 0U; slot < omega::multiplayer::kMpMaxSquadSlots; ++slot)
        {
            if (!remote_poses_[slot].Empty())
                ++stats_.peers_disconnected_cleaned;
            remote_poses_[slot].Clear();
            slot_to_peer_id_[slot].reset();
            last_observed_slot_names_[slot].reset();
        }
        coop_event_journal_.Clear();
        return;
    }

    for (std::uint8_t slot = 0U; slot < omega::multiplayer::kMpMaxSquadSlots; ++slot)
    {
        if (slot == vm.local_slot)
            continue;
        if (!vm.slots[slot].occupied)
        {
            if (!remote_poses_[slot].Empty())
                ++stats_.peers_disconnected_cleaned;
            remote_poses_[slot].Clear();
            coop_event_journal_.ClearSlot(slot);
            last_observed_slot_names_[slot].reset();
            if (role_ == omega::multiplayer::MpSessionRole::Host &&
                slot_to_peer_id_[slot].has_value())
            {
                (void)transport_.UnregisterPeer(*slot_to_peer_id_[slot]);
                slot_to_peer_id_[slot].reset();
            }
        }
        else
        {
            if (last_observed_slot_names_[slot].has_value() &&
                *last_observed_slot_names_[slot] != vm.slots[slot].player_name)
            {
                if (!remote_poses_[slot].Empty())
                    ++stats_.peers_disconnected_cleaned;
                remote_poses_[slot].Clear();
                coop_event_journal_.ClearSlot(slot);
            }
            last_observed_slot_names_[slot] = vm.slots[slot].player_name;
        }
    }
}

void MpSessionRunner::BroadcastOrSendPoses(
    const omega::multiplayer::SandboxActorPoseFrame& local_pose) noexcept
{
    const auto vm = controller_.ViewModel();
    if (!vm.active || vm.session_id == 0U ||
        vm.state != omega::multiplayer::MpSessionState::InMatch)
    {
        return;
    }

    omega::multiplayer::SandboxActorPoseFrame stamped_local = local_pose;
    stamped_local.peer_slot = vm.local_slot;
    stamped_local.yaw_radians =
        omega::multiplayer::WrapSandboxYawRadians(stamped_local.yaw_radians);

    if (role_ == omega::multiplayer::MpSessionRole::Client)
    {
        const auto encoded =
            omega::multiplayer::EncodeSandboxActorPosePacket(vm.session_id, stamped_local);
        if (encoded &&
            transport_.SendToPeer(omega::multiplayer::kMpHostPeerId, *encoded).has_value())
        {
            ++stats_.pose_packets_sent;
        }
        return;
    }

    // Host role: collect host pose + every occupied remote slot's latest pose and
    // broadcast one compact OOPOSE01 batch to every connected client peer.
    std::array<omega::multiplayer::SandboxActorPoseFrame,
        omega::multiplayer::kMpMaxSquadSlots>
        batch{};
    std::size_t batch_count = 0U;
    batch[batch_count++] = stamped_local;

    for (std::uint8_t slot = 0U; slot < omega::multiplayer::kMpMaxSquadSlots; ++slot)
    {
        if (slot == vm.local_slot || !vm.slots[slot].occupied)
            continue;
        const auto latest = remote_poses_[slot].Latest();
        if (latest.has_value() && batch_count < omega::multiplayer::kMpMaxSquadSlots)
            batch[batch_count++] = *latest;
    }

    const auto encoded = omega::multiplayer::EncodeSandboxActorPoseBatchPacket(
        vm.session_id,
        std::span<const omega::multiplayer::SandboxActorPoseFrame>(
            batch.data(), batch_count));
    if (!encoded)
        return;

    for (std::uint8_t slot = 0U; slot < omega::multiplayer::kMpMaxSquadSlots; ++slot)
    {
        if (slot == vm.local_slot || !slot_to_peer_id_[slot].has_value())
            continue;
        if (transport_.SendToPeer(*slot_to_peer_id_[slot], *encoded).has_value())
            ++stats_.pose_packets_sent;
    }
}

void MpSessionRunner::FlushOutboundCoopEvents() noexcept
{
    const auto vm = controller_.ViewModel();
    if (!vm.active || vm.session_id == 0U ||
        vm.state != omega::multiplayer::MpSessionState::InMatch)
    {
        return;
    }

    if (role_ == omega::multiplayer::MpSessionRole::Client)
    {
        if (outbound_coop_events_.empty())
            return;

        std::size_t offset = 0U;
        while (offset < outbound_coop_events_.size())
        {
            const std::size_t chunk = std::min(
                omega::multiplayer::kMpCoopMaxEventsPerPacket,
                outbound_coop_events_.size() - offset);
            SendCoopBatch(
                transport_,
                vm.session_id,
                omega::multiplayer::kMpHostPeerId,
                std::span<const omega::multiplayer::CoopGameplayEvent>(
                    outbound_coop_events_.data() + offset, chunk),
                stats_.coop_event_packets_sent);
            offset += chunk;
        }
        outbound_coop_events_.clear();
        return;
    }

    if (outbound_coop_events_.empty() && relay_coop_events_.empty())
        return;

    for (std::uint8_t dst_slot = 0U; dst_slot < omega::multiplayer::kMpMaxSquadSlots; ++dst_slot)
    {
        if (dst_slot == vm.local_slot || !slot_to_peer_id_[dst_slot].has_value())
            continue;
        const std::uint32_t dst_peer_id = *slot_to_peer_id_[dst_slot];

        std::array<omega::multiplayer::CoopGameplayEvent,
            omega::multiplayer::kMpCoopMaxEventsPerPacket>
            batch{};
        std::size_t batch_count = 0U;

        const auto push_and_maybe_flush =
            [&](const omega::multiplayer::CoopGameplayEvent& ev) noexcept
        {
            batch[batch_count++] = ev;
            if (batch_count == omega::multiplayer::kMpCoopMaxEventsPerPacket)
            {
                SendCoopBatch(
                    transport_,
                    vm.session_id,
                    dst_peer_id,
                    std::span<const omega::multiplayer::CoopGameplayEvent>(
                        batch.data(), batch_count),
                    stats_.coop_event_packets_sent);
                batch_count = 0U;
            }
        };

        for (const auto& ev : outbound_coop_events_)
        {
            if (ev.peer_slot != dst_slot)
                push_and_maybe_flush(ev);
        }
        for (const auto& ev : relay_coop_events_)
        {
            if (ev.peer_slot != dst_slot)
                push_and_maybe_flush(ev);
        }

        if (batch_count > 0U)
        {
            SendCoopBatch(
                transport_,
                vm.session_id,
                dst_peer_id,
                std::span<const omega::multiplayer::CoopGameplayEvent>(
                    batch.data(), batch_count),
                stats_.coop_event_packets_sent);
        }
    }

    outbound_coop_events_.clear();
    relay_coop_events_.clear();
}

void MpSessionRunner::HandleInboundDiscoveryDatagram(
    const MpUdpDatagram& datagram) noexcept
{
    if (role_ != omega::multiplayer::MpSessionRole::Host)
        return;

    const auto probe = omega::multiplayer::DecodeMpDiscoveryProbe(datagram.bytes);
    if (!probe)
        return;

    const auto vm = controller_.ViewModel();
    const std::uint16_t game_port = transport_.bound_endpoint().port;
    if (!vm.active || vm.session_id == 0U || game_port == 0U ||
        !datagram.sender.IsValidSendTarget())
    {
        return;
    }

    const std::string_view lobby_name_text =
        vm.lobby_name.empty() ? std::string_view("OPENOMEGA HOST") : vm.lobby_name.view();

    const omega::multiplayer::MpDiscoveryBeacon beacon{
        .nonce = probe->nonce,
        .session_id = vm.session_id,
        .game_port = game_port,
        .connected_count = vm.connected_count,
        .max_slots = omega::multiplayer::kMpMaxSquadSlots,
        .in_match = (vm.state == omega::multiplayer::MpSessionState::InMatch),
        .lobby_name = omega::multiplayer::MakeMpDiscoveryLobbyName(lobby_name_text),
    };

    const auto encoded = omega::multiplayer::EncodeMpDiscoveryBeacon(beacon);
    if (encoded && transport_.SendTo(datagram.sender, *encoded).has_value())
        ++stats_.discovery_probes_answered;
}

std::vector<DiscoveredLanServer> DiscoverLanServers(
    const std::span<const MpIpv4Endpoint> explicit_targets,
    const std::uint16_t broadcast_port,
    const std::uint32_t timeout_ms,
    const std::size_t max_results)
{
    constexpr std::size_t kMaxResultsCap = 32U;
    constexpr std::size_t kMaxExplicitTargets = 64U;
    constexpr std::uint32_t kMaxTimeoutMs = 5000U;

    std::vector<DiscoveredLanServer> results;
    if (max_results == 0U || (explicit_targets.empty() && broadcast_port == 0U))
        return results;

    const std::size_t effective_max = std::min(max_results, kMaxResultsCap);
    const std::uint32_t effective_timeout_ms = std::min(timeout_ms, kMaxTimeoutMs);

    std::vector<MpIpv4Endpoint> valid_targets;
    valid_targets.reserve(std::min(explicit_targets.size(), kMaxExplicitTargets));
    bool all_loopback = (broadcast_port == 0U);
    for (const MpIpv4Endpoint& target : explicit_targets)
    {
        if (valid_targets.size() >= kMaxExplicitTargets)
            break;
        if (!target.IsValidSendTarget())
            continue;
        if (std::find(valid_targets.begin(), valid_targets.end(), target) != valid_targets.end())
            continue;
        if (!target.IsLoopback())
            all_loopback = false;
        valid_targets.push_back(target);
    }

    if (valid_targets.empty() && broadcast_port == 0U)
        return results;

    MpUdpTransportOptions transport_opts{};
    transport_opts.bind_endpoint =
        (all_loopback && !valid_targets.empty())
            ? MpIpv4Endpoint::Loopback(0U)
            : MpIpv4Endpoint::Any(0U);
    transport_opts.auto_register_inbound_peers = false;
    transport_opts.allow_broadcast = (broadcast_port != 0U);

    auto bound = MpUdpTransport::Bind(transport_opts);
    if (!bound)
        return results;
    MpUdpTransport socket = std::move(*bound);

    static std::atomic<std::uint32_t> g_discovery_nonce{0x4F4F4401U};
    std::uint32_t nonce = g_discovery_nonce.fetch_add(1U, std::memory_order_relaxed);
    if (nonce == 0U)
        nonce = g_discovery_nonce.fetch_add(1U, std::memory_order_relaxed);
    if (nonce == 0U)
        nonce = 1U;

    const auto probe_bytes =
        omega::multiplayer::EncodeMpDiscoveryProbe(omega::multiplayer::MpDiscoveryProbe{
            .nonce = nonce,
        });
    if (!probe_bytes)
        return results;

    for (const MpIpv4Endpoint& target : valid_targets)
        (void)socket.SendTo(target, *probe_bytes);
    if (broadcast_port != 0U)
        (void)socket.SendBroadcast(broadcast_port, *probe_bytes);

    results.reserve(effective_max);
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(effective_timeout_ms);

    const std::size_t max_batch = socket.options().max_receive_batch;
    for (;;)
    {
        const auto now = std::chrono::steady_clock::now();
        std::uint32_t wait_ms = 0U;
        if (now < deadline)
        {
            const auto remaining =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            wait_ms = static_cast<std::uint32_t>(
                std::clamp<long long>(remaining, 1LL, 10LL));
        }

        const auto readable = socket.WaitReadable(wait_ms);
        if (readable && *readable)
        {
            for (std::size_t i = 0U; i < max_batch && results.size() < effective_max; ++i)
            {
                auto received = socket.TryReceive();
                if (!received)
                {
                    if (received.error() == MpUdpTransportError::PacketEmpty ||
                        received.error() == MpUdpTransportError::PacketTooLarge)
                    {
                        continue;
                    }
                    break;
                }
                if (!received->has_value())
                    break;

                const MpUdpDatagram& datagram = **received;
                if (!omega::multiplayer::IsMpDiscoveryDatagram(datagram.bytes))
                    continue;
                const auto beacon =
                    omega::multiplayer::DecodeMpDiscoveryBeacon(datagram.bytes);
                if (!beacon || beacon->nonce != nonce || beacon->session_id == 0U ||
                    beacon->game_port == 0U)
                {
                    continue;
                }

                MpIpv4Endpoint server_endpoint = datagram.sender;
                server_endpoint.port = beacon->game_port;
                if (!server_endpoint.IsValidSendTarget())
                    continue;

                const bool duplicate = std::any_of(
                    results.begin(),
                    results.end(),
                    [&](const DiscoveredLanServer& existing)
                    { return existing.endpoint == server_endpoint; });
                if (!duplicate)
                {
                    results.push_back(DiscoveredLanServer{
                        .endpoint = server_endpoint,
                        .beacon = *beacon,
                    });
                }
            }
        }

        if (results.size() >= effective_max)
            break;
        if (broadcast_port == 0U && results.size() >= valid_targets.size())
            break;
        if (std::chrono::steady_clock::now() >= deadline)
            break;
    }

    return results;
}
} // namespace omega::multiplayer_net
