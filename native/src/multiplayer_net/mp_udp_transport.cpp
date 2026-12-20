#include "omega/multiplayer_net/mp_udp_transport.h"

#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace omega::multiplayer_net
{
namespace
{
#if defined(_WIN32)
using NativeSocket = SOCKET;
static_assert(sizeof(NativeSocket) <= sizeof(std::uintptr_t));

std::mutex& WsaMutex() noexcept
{
    static std::mutex mutex;
    return mutex;
}

std::size_t g_wsa_refcount = 0U;

[[nodiscard]] bool AcquirePlatformSockets() noexcept
{
    try
    {
        std::lock_guard<std::mutex> lock(WsaMutex());
        if (g_wsa_refcount == 0U)
        {
            WSADATA wsa_data{};
            if (::WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0)
                return false;
            if (LOBYTE(wsa_data.wVersion) != 2 ||
                HIBYTE(wsa_data.wVersion) != 2)
            {
                (void)::WSACleanup();
                return false;
            }
        }
        else if (g_wsa_refcount == std::numeric_limits<std::size_t>::max())
        {
            return false;
        }
        ++g_wsa_refcount;
        return true;
    }
    catch (...)
    {
        return false;
    }
}

void ReleasePlatformSockets() noexcept
{
    try
    {
        std::lock_guard<std::mutex> lock(WsaMutex());
        if (g_wsa_refcount == 0U)
            return;
        --g_wsa_refcount;
        if (g_wsa_refcount == 0U)
            (void)::WSACleanup();
    }
    catch (...)
    {
    }
}

[[nodiscard]] NativeSocket ToNativeSocket(
    const std::uintptr_t handle) noexcept
{
    return static_cast<NativeSocket>(handle);
}

[[nodiscard]] std::uintptr_t FromNativeSocket(
    const NativeSocket sock) noexcept
{
    return static_cast<std::uintptr_t>(sock);
}

void CloseNativeSocket(const NativeSocket sock) noexcept
{
    (void)::closesocket(sock);
}

[[nodiscard]] bool ConfigureUdpSocket(const NativeSocket sock) noexcept
{
    u_long non_blocking = 1UL;
    if (::ioctlsocket(sock, FIONBIO, &non_blocking) != 0)
        return false;

    // Suppress ICMP Port Unreachable -> WSAECONNRESET poisoning on UDP sockets
    // when a peer closes its loopback or LAN socket.
    BOOL new_behavior = FALSE;
    DWORD bytes_returned = 0UL;
    (void)::WSAIoctl(sock, SIO_UDP_CONNRESET, &new_behavior,
        sizeof(new_behavior), nullptr, 0UL, &bytes_returned, nullptr, nullptr);
    return true;
}
#else
using NativeSocket = int;

[[nodiscard]] bool AcquirePlatformSockets() noexcept { return true; }
void ReleasePlatformSockets() noexcept {}

[[nodiscard]] NativeSocket ToNativeSocket(
    const std::uintptr_t handle) noexcept
{
    return static_cast<NativeSocket>(handle);
}

[[nodiscard]] std::uintptr_t FromNativeSocket(
    const NativeSocket sock) noexcept
{
    return static_cast<std::uintptr_t>(sock);
}

void CloseNativeSocket(const NativeSocket sock) noexcept
{
    (void)::close(sock);
}

[[nodiscard]] bool ConfigureUdpSocket(const NativeSocket sock) noexcept
{
    const int flags = ::fcntl(sock, F_GETFL, 0);
    if (flags < 0)
        return false;
    if (::fcntl(sock, F_SETFL, flags | O_NONBLOCK) < 0)
        return false;
    return true;
}
#endif

[[nodiscard]] sockaddr_in ToSockAddrIn(const MpIpv4Endpoint endpoint) noexcept
{
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = ::htons(endpoint.port);
    addr.sin_addr.s_addr = ::htonl(endpoint.ToHostOrderU32());
    return addr;
}

[[nodiscard]] MpIpv4Endpoint FromSockAddrIn(const sockaddr_in& addr) noexcept
{
    const std::uint32_t host_ip = ::ntohl(addr.sin_addr.s_addr);
    return MpIpv4Endpoint{
        .octets =
            {
                static_cast<std::uint8_t>((host_ip >> 24U) & 0xFFU),
                static_cast<std::uint8_t>((host_ip >> 16U) & 0xFFU),
                static_cast<std::uint8_t>((host_ip >> 8U) & 0xFFU),
                static_cast<std::uint8_t>(host_ip & 0xFFU),
            },
        .port = ::ntohs(addr.sin_port),
    };
}

[[nodiscard]] bool ParseStrictDecimalU32(const std::string_view text,
    const std::uint32_t max_value, std::uint32_t& out_value) noexcept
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
        if (value > (max_value - digit) / 10U)
            return false;
        value = value * 10U + digit;
    }
    out_value = value;
    return true;
}

void AppendDecimalU16(MpIpv4EndpointText& out, std::uint16_t value) noexcept
{
    std::array<char, 5U> digits{};
    std::size_t count = 0U;
    do
    {
        digits[count++] = static_cast<char>('0' + (value % 10U));
        value = static_cast<std::uint16_t>(value / 10U);
    } while (value > 0U && count < digits.size());

    while (count > 0U && out.length < out.chars.size())
        out.chars[out.length++] = digits[--count];
}
} // namespace

std::expected<MpIpv4Endpoint, MpUdpTransportError> MpIpv4Endpoint::ParseIpv4(
    const std::string_view dotted_ipv4, const std::uint16_t port) noexcept
{
    if (dotted_ipv4.empty() || dotted_ipv4.size() > 15U)
        return std::unexpected(MpUdpTransportError::InvalidEndpoint);

    MpIpv4Endpoint endpoint{};
    endpoint.port = port;

    std::size_t cursor = 0U;
    for (std::size_t part = 0U; part < 4U; ++part)
    {
        std::size_t end = dotted_ipv4.find('.', cursor);
        if (part < 3U)
        {
            if (end == std::string_view::npos)
                return std::unexpected(MpUdpTransportError::InvalidEndpoint);
        }
        else
        {
            if (end != std::string_view::npos)
                return std::unexpected(MpUdpTransportError::InvalidEndpoint);
            end = dotted_ipv4.size();
        }

        std::uint32_t octet = 0U;
        if (!ParseStrictDecimalU32(
                dotted_ipv4.substr(cursor, end - cursor), 255U, octet))
        {
            return std::unexpected(MpUdpTransportError::InvalidEndpoint);
        }
        endpoint.octets[part] = static_cast<std::uint8_t>(octet);
        cursor = end + 1U;
    }

    return endpoint;
}

std::expected<MpIpv4Endpoint, MpUdpTransportError>
MpIpv4Endpoint::ParseHostPort(const std::string_view host_port) noexcept
{
    const std::size_t colon = host_port.find(':');
    if (colon == std::string_view::npos ||
        host_port.find(':', colon + 1U) != std::string_view::npos)
    {
        return std::unexpected(MpUdpTransportError::InvalidEndpoint);
    }

    std::uint32_t port_u32 = 0U;
    if (!ParseStrictDecimalU32(
            host_port.substr(colon + 1U), 65535U, port_u32))
    {
        return std::unexpected(MpUdpTransportError::InvalidEndpoint);
    }

    return ParseIpv4(
        host_port.substr(0U, colon), static_cast<std::uint16_t>(port_u32));
}

MpIpv4EndpointText MpIpv4Endpoint::Format() const noexcept
{
    MpIpv4EndpointText text{};
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        if (i > 0U && text.length < text.chars.size())
            text.chars[text.length++] = '.';
        AppendDecimalU16(text, octets[i]);
    }
    if (text.length < text.chars.size())
        text.chars[text.length++] = ':';
    AppendDecimalU16(text, port);
    return text;
}

std::expected<MpUdpTransport, MpUdpTransportError> MpUdpTransport::Bind(
    const MpUdpTransportOptions& options) noexcept
{
    if (!options.IsValid())
        return std::unexpected(MpUdpTransportError::InvalidLimits);

    if (!AcquirePlatformSockets())
        return std::unexpected(MpUdpTransportError::PlatformInitFailed);

    const NativeSocket sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#if defined(_WIN32)
    if (sock == INVALID_SOCKET)
#else
    if (sock < 0)
#endif
    {
        ReleasePlatformSockets();
        return std::unexpected(MpUdpTransportError::SocketCreateFailed);
    }

    MpUdpTransport transport;
    transport.socket_handle_ = FromNativeSocket(sock);
    transport.platform_acquired_ = true;
    transport.options_ = options;

    if (!ConfigureUdpSocket(sock))
    {
        transport.Close();
        return std::unexpected(MpUdpTransportError::SocketOptionFailed);
    }

    if (options.allow_broadcast)
    {
#if defined(_WIN32)
        const BOOL broadcast_enable = TRUE;
        const int opt_result = ::setsockopt(sock, SOL_SOCKET, SO_BROADCAST,
            reinterpret_cast<const char*>(&broadcast_enable),
            static_cast<int>(sizeof(broadcast_enable)));
#else
        const int broadcast_enable = 1;
        const int opt_result = ::setsockopt(sock, SOL_SOCKET, SO_BROADCAST,
            &broadcast_enable,
            static_cast<socklen_t>(sizeof(broadcast_enable)));
#endif
        if (opt_result != 0)
        {
            transport.Close();
            return std::unexpected(MpUdpTransportError::SocketOptionFailed);
        }
    }

    const sockaddr_in bind_addr = ToSockAddrIn(options.bind_endpoint);
    if (::bind(sock, reinterpret_cast<const sockaddr*>(&bind_addr),
            static_cast<socklen_t>(sizeof(bind_addr))) != 0)
    {
        transport.Close();
        return std::unexpected(MpUdpTransportError::BindFailed);
    }

    sockaddr_in actual_addr{};
    socklen_t actual_len = static_cast<socklen_t>(sizeof(actual_addr));
    if (::getsockname(sock, reinterpret_cast<sockaddr*>(&actual_addr),
            &actual_len) != 0 ||
        actual_len < static_cast<socklen_t>(sizeof(actual_addr)) ||
        actual_addr.sin_family != AF_INET)
    {
        transport.Close();
        return std::unexpected(MpUdpTransportError::AddressQueryFailed);
    }

    transport.bound_endpoint_ = FromSockAddrIn(actual_addr);
    if (transport.bound_endpoint_.port == 0U)
    {
        transport.Close();
        return std::unexpected(MpUdpTransportError::AddressQueryFailed);
    }

    return transport;
}

MpUdpTransport::~MpUdpTransport() noexcept { Close(); }

MpUdpTransport::MpUdpTransport(MpUdpTransport&& other) noexcept
    : socket_handle_(
          std::exchange(other.socket_handle_, kInvalidSocketHandle)),
      platform_acquired_(std::exchange(other.platform_acquired_, false)),
      options_(other.options_),
      bound_endpoint_(std::exchange(other.bound_endpoint_, MpIpv4Endpoint{})),
      peers_(other.peers_),
      next_auto_peer_id_(std::exchange(other.next_auto_peer_id_, 1U)),
      stats_(other.stats_)
{
    other.ClearPeers();
    other.stats_ = MpUdpTransportStats{};
}

MpUdpTransport& MpUdpTransport::operator=(MpUdpTransport&& other) noexcept
{
    if (this == &other)
        return *this;

    Close();
    socket_handle_ = std::exchange(other.socket_handle_, kInvalidSocketHandle);
    platform_acquired_ = std::exchange(other.platform_acquired_, false);
    options_ = other.options_;
    bound_endpoint_ = std::exchange(other.bound_endpoint_, MpIpv4Endpoint{});
    peers_ = other.peers_;
    next_auto_peer_id_ = std::exchange(other.next_auto_peer_id_, 1U);
    stats_ = other.stats_;
    other.ClearPeers();
    other.stats_ = MpUdpTransportStats{};
    return *this;
}

void MpUdpTransport::Close() noexcept
{
    if (socket_handle_ != kInvalidSocketHandle)
    {
        CloseNativeSocket(ToNativeSocket(socket_handle_));
        socket_handle_ = kInvalidSocketHandle;
    }
    if (platform_acquired_)
    {
        ReleasePlatformSockets();
        platform_acquired_ = false;
    }
    bound_endpoint_ = MpIpv4Endpoint{};
}

std::expected<void, MpUdpTransportError> MpUdpTransport::RegisterPeer(
    const std::uint32_t peer_id, const MpIpv4Endpoint endpoint) noexcept
{
    if (!endpoint.IsValidSendTarget())
        return std::unexpected(MpUdpTransportError::InvalidEndpoint);

    const std::size_t limit =
        (options_.max_peers > 0U && options_.max_peers <= kMpUdpMaxPeers)
            ? options_.max_peers
            : kMpUdpMaxPeers;
    std::optional<std::size_t> free_slot;
    for (std::size_t i = 0U; i < limit; ++i)
    {
        if (peers_[i].occupied)
        {
            if (peers_[i].peer_id == peer_id || peers_[i].endpoint == endpoint)
                return std::unexpected(MpUdpTransportError::DuplicatePeer);
        }
        else if (!free_slot)
        {
            free_slot = i;
        }
    }

    if (!free_slot)
        return std::unexpected(MpUdpTransportError::PeerTableFull);

    peers_[*free_slot] = PeerEntry{
        .occupied = true,
        .peer_id = peer_id,
        .endpoint = endpoint,
    };
    return {};
}

bool MpUdpTransport::UnregisterPeer(const std::uint32_t peer_id) noexcept
{
    for (auto& entry : peers_)
    {
        if (entry.occupied && entry.peer_id == peer_id)
        {
            entry = PeerEntry{};
            return true;
        }
    }
    return false;
}

void MpUdpTransport::ClearPeers() noexcept
{
    for (auto& entry : peers_)
        entry = PeerEntry{};
}

std::optional<MpIpv4Endpoint> MpUdpTransport::FindPeerEndpoint(
    const std::uint32_t peer_id) const noexcept
{
    for (const auto& entry : peers_)
    {
        if (entry.occupied && entry.peer_id == peer_id)
            return entry.endpoint;
    }
    return std::nullopt;
}

std::optional<std::uint32_t> MpUdpTransport::FindPeerId(
    const MpIpv4Endpoint endpoint) const noexcept
{
    for (const auto& entry : peers_)
    {
        if (entry.occupied && entry.endpoint == endpoint)
            return entry.peer_id;
    }
    return std::nullopt;
}

std::size_t MpUdpTransport::PeerCount() const noexcept
{
    std::size_t count = 0U;
    for (const auto& entry : peers_)
    {
        if (entry.occupied)
            ++count;
    }
    return count;
}

std::uint32_t MpUdpTransport::FindUnusedNonHostPeerId() const noexcept
{
    std::uint32_t candidate = next_auto_peer_id_;
    for (std::size_t attempt = 0U; attempt <= kMpUdpMaxPeers + 1U; ++attempt)
    {
        if (candidate != omega::multiplayer::kMpHostPeerId &&
            !FindPeerEndpoint(candidate).has_value())
        {
            return candidate;
        }
        candidate = (candidate == std::numeric_limits<std::uint32_t>::max())
                        ? 1U
                        : (candidate + 1U);
    }
    return 1U;
}

std::uint32_t MpUdpTransport::AllocateUnusedAutoPeerId() noexcept
{
    // Never allocate kMpHostPeerId (0) for auto-registered inbound peers.
    const std::uint32_t chosen = FindUnusedNonHostPeerId();
    next_auto_peer_id_ =
        (chosen == std::numeric_limits<std::uint32_t>::max()) ? 1U
                                                              : (chosen + 1U);
    return chosen;
}

std::expected<std::uint32_t, MpUdpTransportError>
MpUdpTransport::RegisterInboundPeer(const MpIpv4Endpoint endpoint) noexcept
{
    if (!endpoint.IsValidSendTarget())
        return std::unexpected(MpUdpTransportError::InvalidEndpoint);

    if (const auto existing = FindPeerId(endpoint); existing.has_value())
        return *existing;

    if (PeerCount() >= options_.max_peers)
        return std::unexpected(MpUdpTransportError::PeerTableFull);

    const std::uint32_t assigned_id = AllocateUnusedAutoPeerId();
    const auto registered = RegisterPeer(assigned_id, endpoint);
    if (!registered)
        return std::unexpected(registered.error());
    return assigned_id;
}

std::expected<void, MpUdpTransportError> MpUdpTransport::SendTo(
    const MpIpv4Endpoint destination,
    const std::span<const std::byte> bytes) noexcept
{
    if (!IsOpen())
        return std::unexpected(MpUdpTransportError::NotBound);
    if (!destination.IsValidSendTarget())
        return std::unexpected(MpUdpTransportError::InvalidEndpoint);
    if (bytes.empty())
        return std::unexpected(MpUdpTransportError::PacketEmpty);
    if (bytes.size() > kMpUdpMaxPacketBytes)
        return std::unexpected(MpUdpTransportError::PacketTooLarge);

    const sockaddr_in dest_addr = ToSockAddrIn(destination);
    const NativeSocket sock = ToNativeSocket(socket_handle_);

#if defined(_WIN32)
    const int sent = ::sendto(sock, reinterpret_cast<const char*>(bytes.data()),
        static_cast<int>(bytes.size()), 0,
        reinterpret_cast<const sockaddr*>(&dest_addr),
        static_cast<int>(sizeof(dest_addr)));
    if (sent == SOCKET_ERROR ||
        static_cast<std::size_t>(sent) != bytes.size())
    {
        ++stats_.send_errors;
        return std::unexpected(MpUdpTransportError::SendFailed);
    }
#else
    ssize_t sent = -1;
    do
    {
        sent = ::sendto(sock, bytes.data(), bytes.size(), 0,
            reinterpret_cast<const sockaddr*>(&dest_addr),
            static_cast<socklen_t>(sizeof(dest_addr)));
    } while (sent < 0 && errno == EINTR);
    if (sent < 0 || static_cast<std::size_t>(sent) != bytes.size())
    {
        ++stats_.send_errors;
        return std::unexpected(MpUdpTransportError::SendFailed);
    }
#endif

    ++stats_.datagrams_sent;
    stats_.bytes_sent += static_cast<std::uint64_t>(bytes.size());
    return {};
}

std::expected<void, MpUdpTransportError> MpUdpTransport::SendToPeer(
    const std::uint32_t peer_id,
    const std::span<const std::byte> bytes) noexcept
{
    const auto endpoint = FindPeerEndpoint(peer_id);
    if (!endpoint)
        return std::unexpected(MpUdpTransportError::UnknownPeer);
    return SendTo(*endpoint, bytes);
}

std::expected<std::size_t, MpUdpTransportError> MpUdpTransport::SendBroadcast(
    const std::uint16_t port,
    const std::span<const std::byte> payload) noexcept
{
    if (!IsOpen())
        return std::unexpected(MpUdpTransportError::NotBound);
    if (!options_.allow_broadcast)
        return std::unexpected(MpUdpTransportError::SocketOptionFailed);
    if (port == 0U)
        return std::unexpected(MpUdpTransportError::InvalidEndpoint);
    if (payload.empty())
        return std::unexpected(MpUdpTransportError::PacketEmpty);
    if (payload.size() > kMpUdpMaxDatagramBytes)
        return std::unexpected(MpUdpTransportError::PacketTooLarge);

    const MpIpv4Endpoint broadcast_endpoint{
        .octets = {255U, 255U, 255U, 255U},
        .port = port,
    };
    const sockaddr_in dest_addr = ToSockAddrIn(broadcast_endpoint);
    const NativeSocket sock = ToNativeSocket(socket_handle_);

#if defined(_WIN32)
    const int sent = ::sendto(sock,
        reinterpret_cast<const char*>(payload.data()),
        static_cast<int>(payload.size()), 0,
        reinterpret_cast<const sockaddr*>(&dest_addr),
        static_cast<int>(sizeof(dest_addr)));
    if (sent == SOCKET_ERROR ||
        static_cast<std::size_t>(sent) != payload.size())
    {
        ++stats_.send_errors;
        return std::unexpected(MpUdpTransportError::SendFailed);
    }
#else
    ssize_t sent = -1;
    do
    {
        sent = ::sendto(sock, payload.data(), payload.size(), 0,
            reinterpret_cast<const sockaddr*>(&dest_addr),
            static_cast<socklen_t>(sizeof(dest_addr)));
    } while (sent < 0 && errno == EINTR);
    if (sent < 0 || static_cast<std::size_t>(sent) != payload.size())
    {
        ++stats_.send_errors;
        return std::unexpected(MpUdpTransportError::SendFailed);
    }
#endif

    ++stats_.datagrams_sent;
    stats_.bytes_sent += static_cast<std::uint64_t>(payload.size());
    return payload.size();
}

std::expected<std::optional<MpUdpDatagram>, MpUdpTransportError>
MpUdpTransport::TryReceive() noexcept
{
    if (!IsOpen())
        return std::unexpected(MpUdpTransportError::NotBound);

    const NativeSocket sock = ToNativeSocket(socket_handle_);
    // Allocate a kMpUdpMaxPacketBytes + 1 probe buffer on the stack so any
    // datagram exceeding kMpUdpMaxPacketBytes is detected unambiguously on both
    // Winsock2 (WSAEMSGSIZE or >1200) and POSIX (>1200).
    std::array<std::byte, kMpUdpMaxPacketBytes + 1U> scratch{};

    for (std::size_t retries = 0U; retries < kMpUdpHardMaxReceiveBatch;
         ++retries)
    {
        sockaddr_in src_addr{};
        socklen_t src_len = static_cast<socklen_t>(sizeof(src_addr));

#if defined(_WIN32)
        const int received = ::recvfrom(sock,
            reinterpret_cast<char*>(scratch.data()),
            static_cast<int>(scratch.size()), 0,
            reinterpret_cast<sockaddr*>(&src_addr), &src_len);
        if (received == SOCKET_ERROR)
        {
            const int wsa_error = ::WSAGetLastError();
            if (wsa_error == WSAEWOULDBLOCK)
                return std::optional<MpUdpDatagram>{std::nullopt};
            if (wsa_error == WSAECONNRESET)
                continue;
            if (wsa_error == WSAEMSGSIZE)
            {
                ++stats_.oversized_datagrams_rejected;
                return std::unexpected(MpUdpTransportError::PacketTooLarge);
            }
            ++stats_.receive_errors;
            return std::unexpected(MpUdpTransportError::ReceiveFailed);
        }
#else
        const ssize_t received = ::recvfrom(sock, scratch.data(),
            scratch.size(), 0, reinterpret_cast<sockaddr*>(&src_addr),
            &src_len);
        if (received < 0)
        {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return std::optional<MpUdpDatagram>{std::nullopt};
            ++stats_.receive_errors;
            return std::unexpected(MpUdpTransportError::ReceiveFailed);
        }
#endif

        if (received == 0)
        {
            ++stats_.empty_datagrams_rejected;
            return std::unexpected(MpUdpTransportError::PacketEmpty);
        }

        const auto received_size = static_cast<std::size_t>(received);
        if (received_size > kMpUdpMaxPacketBytes)
        {
            ++stats_.oversized_datagrams_rejected;
            return std::unexpected(MpUdpTransportError::PacketTooLarge);
        }

        if (src_len < static_cast<socklen_t>(sizeof(src_addr)) ||
            src_addr.sin_family != AF_INET)
        {
            ++stats_.receive_errors;
            return std::unexpected(MpUdpTransportError::ReceiveFailed);
        }

        try
        {
            MpUdpDatagram datagram{};
            datagram.sender = FromSockAddrIn(src_addr);
            datagram.bytes.resize(received_size);
            std::memcpy(datagram.bytes.data(), scratch.data(), received_size);
            ++stats_.datagrams_received;
            stats_.bytes_received += static_cast<std::uint64_t>(received_size);
            return std::optional<MpUdpDatagram>{std::move(datagram)};
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(MpUdpTransportError::AllocationFailed);
        }
    }

    return std::optional<MpUdpDatagram>{std::nullopt};
}

std::expected<bool, MpUdpTransportError> MpUdpTransport::WaitReadable(
    const std::uint32_t timeout_ms) const noexcept
{
    if (!IsOpen())
        return std::unexpected(MpUdpTransportError::NotBound);
    if (timeout_ms > kMpUdpMaxWaitTimeoutMs)
        return std::unexpected(MpUdpTransportError::InvalidLimits);

    const NativeSocket sock = ToNativeSocket(socket_handle_);

#if defined(_WIN32)
    WSAPOLLFD pfd{};
    pfd.fd = sock;
    pfd.events = POLLRDNORM;
    const int ready = ::WSAPoll(&pfd, 1UL, static_cast<INT>(timeout_ms));
    if (ready == SOCKET_ERROR || (pfd.revents & POLLNVAL) != 0)
        return std::unexpected(MpUdpTransportError::PollFailed);
    return ready > 0 && ((pfd.revents & (POLLRDNORM | POLLERR)) != 0);
#else
    pollfd pfd{};
    pfd.fd = sock;
    pfd.events = POLLIN;
    int ready = -1;
    do
    {
        ready = ::poll(&pfd, 1, static_cast<int>(timeout_ms));
    } while (ready < 0 && errno == EINTR);
    if (ready < 0 || (pfd.revents & POLLNVAL) != 0)
        return std::unexpected(MpUdpTransportError::PollFailed);
    return ready > 0 && ((pfd.revents & (POLLIN | POLLERR)) != 0);
#endif
}

std::expected<MpUdpPumpResult, MpUdpTransportError>
MpUdpTransport::PumpController(
    omega::multiplayer::MpLobbyController& controller,
    const std::uint64_t now_ms) noexcept
{
    if (!IsOpen())
        return std::unexpected(MpUdpTransportError::NotBound);

    MpUdpPumpResult result{};

    // Phase 1: Drain up to options_.max_receive_batch inbound UDP datagrams.
    std::size_t drained_events = 0U;
    for (std::size_t i = 0U; i < options_.max_receive_batch; ++i)
    {
        auto received = TryReceive();
        if (!received)
        {
            if (received.error() == MpUdpTransportError::PacketEmpty ||
                received.error() == MpUdpTransportError::PacketTooLarge)
            {
                ++drained_events;
                ++result.inbound_oversized_or_empty;
                continue;
            }
            return std::unexpected(received.error());
        }

        if (!received->has_value())
            break;

        ++drained_events;
        const MpUdpDatagram& datagram = **received;
        ++result.inbound_received;

        std::optional<std::uint32_t> peer_id = FindPeerId(datagram.sender);
        bool auto_registered = false;
        if (!peer_id)
        {
            if (!options_.auto_register_inbound_peers)
            {
                ++stats_.unknown_peer_datagrams_dropped;
                ++result.inbound_unknown_or_table_full;
                continue;
            }

            // Require a syntactically valid OOMP0001 Hello before allocating a
            // peer-table slot, so unsolicited malformed/spoofed UDP traffic
            // cannot exhaust the 16-peer table.
            const auto decoded =
                omega::multiplayer::DecodeMpPacket(datagram.bytes);
            if (!decoded)
            {
                ++stats_.malformed_unknown_datagrams_rejected;
                (void)controller.ReceiveDatagram(
                    FindUnusedNonHostPeerId(), datagram.bytes, now_ms);
                ++result.inbound_rejected;
                continue;
            }

            if (omega::multiplayer::MessageTypeOf(decoded->payload) !=
                omega::multiplayer::MpMessageType::Hello)
            {
                // Forward using an unregistered non-zero peer_id so the
                // controller rejects it cleanly without mutating peer table.
                const auto rejected = controller.ReceiveDatagram(
                    FindUnusedNonHostPeerId(), datagram.bytes, now_ms);
                if (rejected)
                    ++result.inbound_accepted;
                else
                    ++result.inbound_rejected;
                continue;
            }

            const auto assigned = RegisterInboundPeer(datagram.sender);
            if (!assigned)
            {
                ++stats_.peer_table_full_drops;
                ++result.inbound_unknown_or_table_full;
                continue;
            }
            peer_id = *assigned;
            auto_registered = true;
        }

        const auto delivered =
            controller.ReceiveDatagram(*peer_id, datagram.bytes, now_ms);
        if (delivered)
        {
            ++result.inbound_accepted;
            // Reclaim host-side peer slot immediately when a connected peer
            // sends a valid graceful Disconnect accepted by the session.
            if (options_.auto_register_inbound_peers &&
                *peer_id != omega::multiplayer::kMpHostPeerId)
            {
                const auto decoded =
                    omega::multiplayer::DecodeMpPacket(datagram.bytes);
                if (decoded &&
                    omega::multiplayer::MessageTypeOf(decoded->payload) ==
                        omega::multiplayer::MpMessageType::Disconnect)
                {
                    (void)UnregisterPeer(*peer_id);
                }
            }
        }
        else
        {
            ++result.inbound_rejected;
            if (auto_registered)
                (void)UnregisterPeer(*peer_id);
        }
    }
    if (drained_events == options_.max_receive_batch)
        result.receive_batch_limit_hit = true;

    // Phase 2: Step controller timers and transmit all outbound datagrams.
    auto outbound = controller.Step(now_ms);
    if (!outbound)
        return std::unexpected(MpUdpTransportError::ControllerStepFailed);

    for (const auto& wire : *outbound)
    {
        const auto dest = FindPeerEndpoint(wire.peer_id);
        if (!dest)
        {
            ++stats_.outbound_unknown_peer_dropped;
            ++result.outbound_dropped_unknown_peer;
            continue;
        }
        const auto sent = SendTo(*dest, wire.bytes);
        if (sent)
            ++result.outbound_sent;
        else
            ++result.outbound_send_failed;

        // Reclaim host-side peer slot after transmitting a terminal Reject or
        // Disconnect so unauthenticated rejected Hellos and evicted/shutdown
        // peers cannot exhaust the bounded peer table.
        if (wire.peer_id != omega::multiplayer::kMpHostPeerId)
        {
            const auto decoded = omega::multiplayer::DecodeMpPacket(wire.bytes);
            if (decoded)
            {
                const auto msg_type =
                    omega::multiplayer::MessageTypeOf(decoded->payload);
                if (msg_type == omega::multiplayer::MpMessageType::Reject ||
                    msg_type == omega::multiplayer::MpMessageType::Disconnect)
                {
                    (void)UnregisterPeer(wire.peer_id);
                }
            }
        }
    }

    return result;
}
} // namespace omega::multiplayer_net
