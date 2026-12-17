#pragma once

// Project-owned transport-agnostic multiplayer lobby controller (M7).
//
// PROVENANCE: Clean-room OpenOmega UI-to-session bridge connecting mp_menu.h
// actions to MpLobbySession (mp_session.h) and OOMP0001 binary wire frames
// (mp_protocol.h). Platform-neutral C++23 stdlib only: ZERO OS socket headers,
// ZERO wall-clock calls, ZERO retail DNAS/PS Rewired compatibility claims.

#include "omega/multiplayer/mp_menu.h"
#include "omega/multiplayer/mp_protocol.h"
#include "omega/multiplayer/mp_session.h"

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
struct MpWireDatagram final
{
    std::uint32_t peer_id = kMpHostPeerId;
    std::vector<std::byte> bytes{};

    bool operator==(const MpWireDatagram&) const = default;
};

struct MpLobbySlotView final
{
    std::uint8_t slot_index = 0U;
    bool occupied = false;
    bool ready = false;
    bool is_host = false;
    MpSanitizedName player_name{};

    bool operator==(const MpLobbySlotView&) const noexcept = default;
};

struct MpLobbyStats final
{
    std::uint64_t packets_sent = 0U;
    std::uint64_t packets_received = 0U;
    std::uint64_t packets_rejected = 0U;
    std::uint64_t packets_corrupted = 0U;
    std::uint64_t packets_duplicate_or_reordered = 0U;
    std::uint64_t packets_dropped = 0U;
    std::uint32_t peers_timed_out = 0U;

    bool operator==(const MpLobbyStats&) const noexcept = default;
};

struct MpLobbyViewModel final
{
    bool active = false;
    std::optional<MpSessionRole> role{};
    MpSessionState state = MpSessionState::Disconnected;
    MpLobbyPhase phase = MpLobbyPhase::Lobby;
    std::uint32_t session_id = 0U;
    MpSanitizedName lobby_name{};
    std::uint8_t connected_count = 0U;
    std::array<MpLobbySlotView, kMpMaxSquadSlots> slots{};
    std::uint8_t local_slot = 0U;
    bool can_start_match = false;
    std::uint32_t match_seed = 0U;
    std::uint16_t tick_rate_hz = 60U;
    std::optional<MpSessionError> last_error_code{};
    std::optional<MpRejectReason> last_reject_reason{};
    std::optional<MpDisconnectReason> last_disconnect_reason{};
    MpLobbyStats stats{};

    bool operator==(const MpLobbyViewModel&) const noexcept = default;
};

class MpLobbyController final
{
public:
    explicit MpLobbyController(MpSessionLimits limits = {}) noexcept;

    [[nodiscard]] std::expected<void, MpSessionError> HostLobby(
        std::uint32_t session_id, std::string_view lobby_name,
        std::string_view host_player_name, std::uint64_t now_ms) noexcept;

    [[nodiscard]] std::expected<void, MpSessionError> JoinDirect(
        std::string_view player_name, std::uint32_t client_nonce,
        std::uint64_t now_ms) noexcept;

    // Bridges mp_menu.h actions into lobby transitions. Returns true when the
    // action was consumed (StartHost or Connect), false for non-session intents
    // (None, RefreshServerList, JoinSelectedServer).
    [[nodiscard]] std::expected<bool, MpSessionError> ApplyMenuAction(
        const MpMenuAction& action, std::string_view local_player_name,
        std::uint32_t session_id_or_nonce, std::uint64_t now_ms) noexcept;

    [[nodiscard]] std::expected<void, MpSessionError> SetReady(
        bool ready, std::uint64_t now_ms) noexcept;

    [[nodiscard]] std::expected<void, MpSessionError> StartMatch(
        std::uint32_t match_seed, std::uint16_t tick_rate_hz,
        std::uint64_t now_ms) noexcept;

    [[nodiscard]] std::expected<void, MpSessionError> SubmitInput(
        const MpLocalInputFrame& input, std::uint64_t now_ms) noexcept;

    [[nodiscard]] std::expected<void, MpSessionError> LeaveLobby(
        std::uint64_t now_ms) noexcept;

    // Advances session timers (heartbeat / eviction) and drains all bounded
    // outbound OOMP0001 wire datagrams ready for transport dispatch.
    [[nodiscard]] std::expected<std::vector<MpWireDatagram>, MpSessionError>
    Step(std::uint64_t now_ms) noexcept;

    // Validates and forwards an inbound OOMP0001 wire datagram into the active
    // session. Malformed, corrupted, duplicate, or unauthorized packets fail
    // closed and increment stats counters without mutating session state.
    [[nodiscard]] std::expected<void, MpSessionError> ReceiveDatagram(
        std::uint32_t peer_id, std::span<const std::byte> wire_bytes,
        std::uint64_t now_ms) noexcept;

    [[nodiscard]] std::vector<MpInputTickMessage>
    DrainReceivedInputs() noexcept;

    [[nodiscard]] MpLobbyViewModel ViewModel() const noexcept;

    [[nodiscard]] std::string_view connection_target() const noexcept
    {
        return connection_target_.view();
    }

    void Reset() noexcept;

private:
    MpSessionLimits limits_{};
    std::optional<MpLobbySession> session_{};
    MpTextField connection_target_{};
    std::optional<MpSessionError> last_error_code_{};
    MpLobbyStats stats_{};
};
} // namespace omega::multiplayer
