#pragma once

// Project-owned OS non-blocking UDP transport leaf for M7 multiplayer.
//
// PROVENANCE: Clean-room OpenOmega local/LAN replacement UDP transport bridging
// MpLobbyController (omega_multiplayer) to OS IPv4 UDP sockets (Winsock2 on
// Windows, POSIX sockets on non-Windows). Contains zero retail DNAS or PS
// Rewired logic, zero credentials, and claims no retail online compatibility.
//
// Architectural boundary: this header intentionally exposes zero OS socket
// headers; platform socket APIs are confined strictly to mp_udp_transport.cpp.

#include "omega/multiplayer/mp_lobby_controller.h"
#include "omega/multiplayer/mp_protocol.h"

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
inline constexpr std::size_t kMpUdpMaxPacketBytes =
    omega::multiplayer::kMpMaxPacketBytes;
inline constexpr std::size_t kMpUdpMaxDatagramBytes = kMpUdpMaxPacketBytes;
inline constexpr std::size_t kMpUdpMaxPeers = 16U;
inline constexpr std::size_t kMpUdpDefaultMaxReceiveBatch = 64U;
inline constexpr std::size_t kMpUdpHardMaxReceiveBatch = 256U;
inline constexpr std::uint32_t kMpUdpMaxWaitTimeoutMs = 60000U;

enum class MpUdpTransportError : std::uint8_t
{
    InvalidEndpoint = 1U,
    InvalidPeerId,
    InvalidLimits,
    NotBound,
    PlatformInitFailed,
    SocketCreateFailed,
    SocketOptionFailed,
    BindFailed,
    AddressQueryFailed,
    PacketEmpty,
    PacketTooLarge,
    PeerTableFull,
    UnknownPeer,
    DuplicatePeer,
    SendFailed,
    ReceiveFailed,
    PollFailed,
    ControllerStepFailed,
    AllocationFailed,
};

[[nodiscard]] constexpr std::string_view MpUdpTransportErrorName(
    const MpUdpTransportError error) noexcept
{
    switch (error)
    {
    case MpUdpTransportError::InvalidEndpoint:
        return "InvalidEndpoint";
    case MpUdpTransportError::InvalidPeerId:
        return "InvalidPeerId";
    case MpUdpTransportError::InvalidLimits:
        return "InvalidLimits";
    case MpUdpTransportError::NotBound:
        return "NotBound";
    case MpUdpTransportError::PlatformInitFailed:
        return "PlatformInitFailed";
    case MpUdpTransportError::SocketCreateFailed:
        return "SocketCreateFailed";
    case MpUdpTransportError::SocketOptionFailed:
        return "SocketOptionFailed";
    case MpUdpTransportError::BindFailed:
        return "BindFailed";
    case MpUdpTransportError::AddressQueryFailed:
        return "AddressQueryFailed";
    case MpUdpTransportError::PacketEmpty:
        return "PacketEmpty";
    case MpUdpTransportError::PacketTooLarge:
        return "PacketTooLarge";
    case MpUdpTransportError::PeerTableFull:
        return "PeerTableFull";
    case MpUdpTransportError::UnknownPeer:
        return "UnknownPeer";
    case MpUdpTransportError::DuplicatePeer:
        return "DuplicatePeer";
    case MpUdpTransportError::SendFailed:
        return "SendFailed";
    case MpUdpTransportError::ReceiveFailed:
        return "ReceiveFailed";
    case MpUdpTransportError::PollFailed:
        return "PollFailed";
    case MpUdpTransportError::ControllerStepFailed:
        return "ControllerStepFailed";
    case MpUdpTransportError::AllocationFailed:
        return "AllocationFailed";
    }
    return "Unknown";
}

// Fixed-capacity formatted IPv4 "a.b.c.d:port" text ("255.255.255.255:65535"
// is 21 characters). Owns its characters by value without heap allocation.
struct MpIpv4EndpointText final
{
    [[nodiscard]] constexpr std::string_view view() const noexcept
    {
        return std::string_view(chars.data(), length);
    }

    std::array<char, 22U> chars{};
    std::uint8_t length = 0U;

    bool operator==(const MpIpv4EndpointText&) const noexcept = default;
};

struct MpIpv4Endpoint final
{
    std::array<std::uint8_t, 4U> octets{0U, 0U, 0U, 0U};
    std::uint16_t port = 0U;

    [[nodiscard]] static constexpr MpIpv4Endpoint Loopback(
        const std::uint16_t port = 0U) noexcept
    {
        return MpIpv4Endpoint{
            .octets = {127U, 0U, 0U, 1U},
            .port = port,
        };
    }

    [[nodiscard]] static constexpr MpIpv4Endpoint Any(
        const std::uint16_t port = 0U) noexcept
    {
        return MpIpv4Endpoint{
            .octets = {0U, 0U, 0U, 0U},
            .port = port,
        };
    }

    [[nodiscard]] static std::expected<MpIpv4Endpoint, MpUdpTransportError>
    ParseIpv4(std::string_view dotted_ipv4, std::uint16_t port) noexcept;

    [[nodiscard]] static std::expected<MpIpv4Endpoint, MpUdpTransportError>
    ParseHostPort(std::string_view host_port) noexcept;

    [[nodiscard]] constexpr bool IsUnspecified() const noexcept
    {
        return octets[0] == 0U && octets[1] == 0U && octets[2] == 0U &&
               octets[3] == 0U;
    }

    [[nodiscard]] constexpr bool IsLoopback() const noexcept
    {
        return octets[0] == 127U;
    }

    [[nodiscard]] constexpr bool IsBroadcast() const noexcept
    {
        return octets[0] == 255U && octets[1] == 255U && octets[2] == 255U &&
               octets[3] == 255U;
    }

    [[nodiscard]] constexpr bool IsMulticast() const noexcept
    {
        return (octets[0] & 0xF0U) == 0xE0U;
    }

    [[nodiscard]] constexpr bool IsPrivateLan() const noexcept
    {
        return octets[0] == 10U ||
               (octets[0] == 172U && octets[1] >= 16U && octets[1] <= 31U) ||
               (octets[0] == 192U && octets[1] == 168U) ||
               (octets[0] == 169U && octets[1] == 254U);
    }

    [[nodiscard]] constexpr bool IsValidBindAddress() const noexcept
    {
        return !IsBroadcast() && !IsMulticast();
    }

    [[nodiscard]] constexpr bool IsValidSendTarget() const noexcept
    {
        return port != 0U && !IsUnspecified() && !IsBroadcast() &&
               !IsMulticast();
    }

    [[nodiscard]] constexpr std::uint32_t ToHostOrderU32() const noexcept
    {
        return (static_cast<std::uint32_t>(octets[0]) << 24U) |
               (static_cast<std::uint32_t>(octets[1]) << 16U) |
               (static_cast<std::uint32_t>(octets[2]) << 8U) |
               static_cast<std::uint32_t>(octets[3]);
    }

    [[nodiscard]] MpIpv4EndpointText Format() const noexcept;

    bool operator==(const MpIpv4Endpoint&) const noexcept = default;
};

struct MpUdpTransportOptions final
{
    MpIpv4Endpoint bind_endpoint = MpIpv4Endpoint::Loopback(0U);
    std::size_t max_peers = kMpUdpMaxPeers;
    std::size_t max_receive_batch = kMpUdpDefaultMaxReceiveBatch;
    bool auto_register_inbound_peers = true;
    bool allow_broadcast = false;

    [[nodiscard]] constexpr bool IsValid() const noexcept
    {
        return bind_endpoint.IsValidBindAddress() && max_peers >= 1U &&
               max_peers <= kMpUdpMaxPeers && max_receive_batch >= 1U &&
               max_receive_batch <= kMpUdpHardMaxReceiveBatch;
    }
};

struct MpUdpDatagram final
{
    MpIpv4Endpoint sender{};
    std::vector<std::byte> bytes{};

    bool operator==(const MpUdpDatagram&) const = default;
};

struct MpUdpTransportStats final
{
    std::uint64_t datagrams_sent = 0U;
    std::uint64_t bytes_sent = 0U;
    std::uint64_t datagrams_received = 0U;
    std::uint64_t bytes_received = 0U;
    std::uint64_t empty_datagrams_rejected = 0U;
    std::uint64_t oversized_datagrams_rejected = 0U;
    std::uint64_t malformed_unknown_datagrams_rejected = 0U;
    std::uint64_t unknown_peer_datagrams_dropped = 0U;
    std::uint64_t peer_table_full_drops = 0U;
    std::uint64_t outbound_unknown_peer_dropped = 0U;
    std::uint64_t send_errors = 0U;
    std::uint64_t receive_errors = 0U;

    bool operator==(const MpUdpTransportStats&) const noexcept = default;
};

struct MpUdpPumpResult final
{
    std::size_t inbound_received = 0U;
    std::size_t inbound_accepted = 0U;
    std::size_t inbound_rejected = 0U;
    std::size_t inbound_oversized_or_empty = 0U;
    std::size_t inbound_unknown_or_table_full = 0U;
    std::size_t outbound_sent = 0U;
    std::size_t outbound_dropped_unknown_peer = 0U;
    std::size_t outbound_send_failed = 0U;
    bool receive_batch_limit_hit = false;

    bool operator==(const MpUdpPumpResult&) const noexcept = default;
};

class MpUdpTransport final
{
public:
    [[nodiscard]] static std::expected<MpUdpTransport, MpUdpTransportError>
    Bind(const MpUdpTransportOptions& options = {}) noexcept;

    MpUdpTransport() noexcept = default;
    ~MpUdpTransport() noexcept;

    MpUdpTransport(const MpUdpTransport&) = delete;
    MpUdpTransport& operator=(const MpUdpTransport&) = delete;

    MpUdpTransport(MpUdpTransport&& other) noexcept;
    MpUdpTransport& operator=(MpUdpTransport&& other) noexcept;

    void Close() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept
    {
        return socket_handle_ != kInvalidSocketHandle;
    }

    [[nodiscard]] MpIpv4Endpoint bound_endpoint() const noexcept
    {
        return bound_endpoint_;
    }

    [[nodiscard]] const MpUdpTransportOptions& options() const noexcept
    {
        return options_;
    }

    [[nodiscard]] const MpUdpTransportStats& stats() const noexcept
    {
        return stats_;
    }

    // Bounded peer-endpoint <-> peer_id mapping table (capacity <= 16).
    [[nodiscard]] std::expected<void, MpUdpTransportError> RegisterPeer(
        std::uint32_t peer_id, MpIpv4Endpoint endpoint) noexcept;

    bool UnregisterPeer(std::uint32_t peer_id) noexcept;
    void ClearPeers() noexcept;

    [[nodiscard]] std::optional<MpIpv4Endpoint> FindPeerEndpoint(
        std::uint32_t peer_id) const noexcept;
    [[nodiscard]] std::optional<std::uint32_t> FindPeerId(
        MpIpv4Endpoint endpoint) const noexcept;
    [[nodiscard]] std::size_t PeerCount() const noexcept;

    // Sends one bounded UDP datagram (1..kMpUdpMaxPacketBytes bytes).
    [[nodiscard]] std::expected<void, MpUdpTransportError> SendTo(
        MpIpv4Endpoint destination,
        std::span<const std::byte> bytes) noexcept;

    [[nodiscard]] std::expected<void, MpUdpTransportError> SendToPeer(
        std::uint32_t peer_id, std::span<const std::byte> bytes) noexcept;

    // Opt-in IPv4 limited broadcast (255.255.255.255:port). Fails closed unless
    // options.allow_broadcast == true, port != 0, and payload size is in
    // [1, kMpUdpMaxDatagramBytes]. Returns bytes transmitted on success.
    [[nodiscard]] std::expected<std::size_t, MpUdpTransportError>
    SendBroadcast(
        std::uint16_t port,
        std::span<const std::byte> payload) noexcept;

    // Non-blocking receive of one UDP datagram. Returns std::nullopt when no
    // datagram is currently queued; returns PacketEmpty or PacketTooLarge when
    // a received datagram violates [1, kMpUdpMaxPacketBytes].
    [[nodiscard]] std::expected<std::optional<MpUdpDatagram>,
        MpUdpTransportError>
    TryReceive() noexcept;

    // Waits up to timeout_ms (clamped/validated against kMpUdpMaxWaitTimeoutMs)
    // for the socket to become readable.
    [[nodiscard]] std::expected<bool, MpUdpTransportError> WaitReadable(
        std::uint32_t timeout_ms) const noexcept;

    // Bridges inbound UDP datagrams into controller.ReceiveDatagram(...) and
    // dispatches outbound MpWireDatagrams produced by controller.Step(now_ms).
    [[nodiscard]] std::expected<MpUdpPumpResult, MpUdpTransportError>
    PumpController(omega::multiplayer::MpLobbyController& controller,
        std::uint64_t now_ms) noexcept;

private:
    struct PeerEntry final
    {
        bool occupied = false;
        std::uint32_t peer_id = 0U;
        MpIpv4Endpoint endpoint{};
    };

    static constexpr std::uintptr_t kInvalidSocketHandle =
        ~static_cast<std::uintptr_t>(0U);

    [[nodiscard]] std::uint32_t FindUnusedNonHostPeerId() const noexcept;
    [[nodiscard]] std::uint32_t AllocateUnusedAutoPeerId() noexcept;
    [[nodiscard]] std::expected<std::uint32_t, MpUdpTransportError>
    RegisterInboundPeer(MpIpv4Endpoint endpoint) noexcept;

    std::uintptr_t socket_handle_ = kInvalidSocketHandle;
    bool platform_acquired_ = false;
    MpUdpTransportOptions options_{};
    MpIpv4Endpoint bound_endpoint_{};
    std::array<PeerEntry, kMpUdpMaxPeers> peers_{};
    std::uint32_t next_auto_peer_id_ = 1U;
    MpUdpTransportStats stats_{};
};
} // namespace omega::multiplayer_net
