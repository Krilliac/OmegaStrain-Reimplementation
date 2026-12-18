#include "omega/multiplayer_net/mp_udp_transport.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace
{
using namespace omega::multiplayer;
using namespace omega::multiplayer_net;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

// Minimal raw OS UDP sender used exclusively in tests to inject oversized
// (>1200 B), empty (0 B), and malformed UDP datagrams over real OS loopback.
class RawTestUdpSender final
{
public:
    RawTestUdpSender() noexcept
    {
#if defined(_WIN32)
        WSADATA wsa_data{};
        wsa_ok_ = (::WSAStartup(MAKEWORD(2, 2), &wsa_data) == 0);
        if (wsa_ok_)
            sock_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        const bool sock_created = (sock_ != INVALID_SOCKET);
#else
        sock_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        const bool sock_created = (sock_ >= 0);
#endif
        if (sock_created)
        {
            sockaddr_in bind_addr{};
            bind_addr.sin_family = AF_INET;
            bind_addr.sin_port = ::htons(0U);
            bind_addr.sin_addr.s_addr = ::htonl(0x7F000001U);
            if (::bind(sock_, reinterpret_cast<const sockaddr*>(&bind_addr),
                    static_cast<socklen_t>(sizeof(bind_addr))) == 0)
            {
                sockaddr_in actual{};
                socklen_t len = static_cast<socklen_t>(sizeof(actual));
                if (::getsockname(sock_,
                        reinterpret_cast<sockaddr*>(&actual), &len) == 0)
                {
                    local_port_ = ::ntohs(actual.sin_port);
                }
            }
        }
    }

    ~RawTestUdpSender() noexcept
    {
#if defined(_WIN32)
        if (sock_ != INVALID_SOCKET)
            (void)::closesocket(sock_);
        if (wsa_ok_)
            (void)::WSACleanup();
#else
        if (sock_ >= 0)
            (void)::close(sock_);
#endif
    }

    RawTestUdpSender(const RawTestUdpSender&) = delete;
    RawTestUdpSender& operator=(const RawTestUdpSender&) = delete;

    [[nodiscard]] bool IsValid() const noexcept
    {
#if defined(_WIN32)
        return sock_ != INVALID_SOCKET && local_port_ != 0U;
#else
        return sock_ >= 0 && local_port_ != 0U;
#endif
    }

    [[nodiscard]] std::uint16_t local_port() const noexcept
    {
        return local_port_;
    }

    [[nodiscard]] bool SendRaw(const MpIpv4Endpoint destination,
        const std::span<const std::byte> payload) const noexcept
    {
        if (!IsValid())
            return false;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = ::htons(destination.port);
        addr.sin_addr.s_addr = ::htonl(destination.ToHostOrderU32());

        const char* data_ptr =
            payload.empty() ? "" : reinterpret_cast<const char*>(payload.data());
#if defined(_WIN32)
        const int sent = ::sendto(sock_, data_ptr,
            static_cast<int>(payload.size()), 0,
            reinterpret_cast<const sockaddr*>(&addr),
            static_cast<int>(sizeof(addr)));
        return sent != SOCKET_ERROR &&
               static_cast<std::size_t>(sent) == payload.size();
#else
        const ssize_t sent = ::sendto(sock_, data_ptr, payload.size(), 0,
            reinterpret_cast<const sockaddr*>(&addr),
            static_cast<socklen_t>(sizeof(addr)));
        return sent >= 0 && static_cast<std::size_t>(sent) == payload.size();
#endif
    }

private:
#if defined(_WIN32)
    bool wsa_ok_ = false;
    SOCKET sock_ = INVALID_SOCKET;
#else
    int sock_ = -1;
#endif
    std::uint16_t local_port_ = 0U;
};

struct PeerNode final
{
    MpUdpTransport* transport = nullptr;
    MpLobbyController* controller = nullptr;
};

template <typename Predicate>
bool PumpNodesUntil(const std::span<PeerNode> nodes, std::uint64_t& now_ms,
    Predicate&& predicate, const int max_rounds = 400)
{
    for (int round = 0; round < max_rounds; ++round)
    {
        if (predicate())
            return true;

        bool any_activity = false;
        for (const auto& node : nodes)
        {
            const auto pumped =
                node.transport->PumpController(*node.controller, now_ms);
            Check(pumped.has_value(), "PumpController succeeds during pump");
            if (pumped &&
                (pumped->inbound_received > 0U ||
                    pumped->inbound_oversized_or_empty > 0U ||
                    pumped->outbound_sent > 0U))
            {
                any_activity = true;
            }
        }
        now_ms += 2U;

        if (predicate())
            return true;

        if (!any_activity)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    return predicate();
}

void TestIpv4EndpointParsingAndValidation()
{
    const auto loopback = MpIpv4Endpoint::ParseHostPort("127.0.0.1:0");
    Check(loopback.has_value(), "ParseHostPort accepts 127.0.0.1:0");
    if (loopback)
    {
        Check(*loopback == MpIpv4Endpoint::Loopback(0U),
            "parsed loopback equals MpIpv4Endpoint::Loopback(0)");
        Check(loopback->IsLoopback(), "127.0.0.1 is loopback");
        Check(loopback->IsValidBindAddress(), "127.0.0.1:0 is valid bind addr");
        Check(!loopback->IsValidSendTarget(),
            "port 0 is rejected as send target");
        Check(loopback->Format().view() == "127.0.0.1:0",
            "Format outputs canonical 127.0.0.1:0");
    }

    const auto lan = MpIpv4Endpoint::ParseHostPort("192.168.10.42:27015");
    Check(lan.has_value(), "ParseHostPort accepts LAN IPv4");
    if (lan)
    {
        Check(lan->IsPrivateLan(), "192.168.x.x is private LAN");
        Check(lan->IsValidBindAddress(), "LAN IPv4 is valid bind address");
        Check(lan->IsValidSendTarget(), "LAN IPv4 with port is valid target");
        Check(lan->Format().view() == "192.168.10.42:27015",
            "Format round-trips LAN IPv4");
    }

    const auto any_zero = MpIpv4Endpoint::Any(0U);
    Check(any_zero.IsUnspecified(), "0.0.0.0 is unspecified");
    Check(any_zero.IsValidBindAddress(), "0.0.0.0:0 is valid bind address");
    Check(!MpIpv4Endpoint::Any(7777U).IsValidSendTarget(),
        "0.0.0.0:7777 is rejected as send target");

    const auto multicast = MpIpv4Endpoint::ParseIpv4("224.0.0.1", 7777U);
    Check(multicast.has_value() && multicast->IsMulticast() &&
              !multicast->IsValidBindAddress() &&
              !multicast->IsValidSendTarget(),
        "multicast rejected for bind and send");

    const auto broadcast = MpIpv4Endpoint::ParseIpv4("255.255.255.255", 65535U);
    Check(broadcast.has_value() && broadcast->IsBroadcast() &&
              !broadcast->IsValidBindAddress() &&
              !broadcast->IsValidSendTarget() &&
              broadcast->Format().view() == "255.255.255.255:65535",
        "broadcast rejected for bind and send, Format fits 21 chars");

    const std::array<std::string_view, 12U> invalid_host_ports = {
        "",
        "127.0.0.1",
        "127.0.0.1:",
        ":7777",
        "127.0.0.1:01",
        "127.0.0.1:65536",
        "127.00.0.1:7777",
        "256.0.0.1:7777",
        "127.0.1:7777",
        "127.0.0.1.2:7777",
        "127.0.0.1:7777 ",
        "127.0.0.1:7777:8",
    };
    for (const auto bad : invalid_host_ports)
    {
        const auto parsed = MpIpv4Endpoint::ParseHostPort(bad);
        Check(!parsed.has_value() &&
                  parsed.error() == MpUdpTransportError::InvalidEndpoint,
            "ParseHostPort rejects malformed input");
    }

    Check(MpUdpTransportErrorName(MpUdpTransportError::PacketTooLarge) ==
              "PacketTooLarge",
        "ErrorName maps PacketTooLarge");
    Check(MpUdpTransportErrorName(static_cast<MpUdpTransportError>(250U)) ==
              "Unknown",
        "ErrorName returns Unknown for out-of-range enumerator");
}

void TestBindOptionsRaiiMoveAndPeerTableBounds()
{
    MpUdpTransportOptions bad_opts{};
    bad_opts.max_peers = 0U;
    auto res = MpUdpTransport::Bind(bad_opts);
    Check(!res.has_value() && res.error() == MpUdpTransportError::InvalidLimits,
        "Bind rejects max_peers == 0");

    bad_opts = MpUdpTransportOptions{};
    bad_opts.max_peers = kMpUdpMaxPeers + 1U;
    res = MpUdpTransport::Bind(bad_opts);
    Check(!res.has_value() && res.error() == MpUdpTransportError::InvalidLimits,
        "Bind rejects max_peers > 16");

    bad_opts = MpUdpTransportOptions{};
    bad_opts.max_receive_batch = 0U;
    res = MpUdpTransport::Bind(bad_opts);
    Check(!res.has_value() && res.error() == MpUdpTransportError::InvalidLimits,
        "Bind rejects max_receive_batch == 0");

    bad_opts = MpUdpTransportOptions{};
    bad_opts.bind_endpoint = MpIpv4Endpoint{{224U, 0U, 0U, 1U}, 0U};
    res = MpUdpTransport::Bind(bad_opts);
    Check(!res.has_value() && res.error() == MpUdpTransportError::InvalidLimits,
        "Bind rejects multicast bind address");

    MpUdpTransportOptions small_cap{};
    small_cap.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
    small_cap.max_peers = 2U;
    auto bound = MpUdpTransport::Bind(small_cap);
    Check(bound.has_value(), "Bind succeeds on 127.0.0.1:0");
    if (!bound)
        return;

    Check(bound->IsOpen(), "bound transport is open");
    Check(bound->bound_endpoint().IsLoopback() &&
              bound->bound_endpoint().port != 0U,
        "OS assigned non-zero loopback ephemeral port");

    const auto p1 = MpIpv4Endpoint::Loopback(41001U);
    const auto p2 = MpIpv4Endpoint::Loopback(41002U);
    const auto p3 = MpIpv4Endpoint::Loopback(41003U);
    Check(bound->RegisterPeer(1U, p1).has_value(), "RegisterPeer 1 succeeds");
    const auto dup_id = bound->RegisterPeer(1U, p2);
    Check(!dup_id.has_value() &&
              dup_id.error() == MpUdpTransportError::DuplicatePeer,
        "RegisterPeer rejects duplicate peer_id");
    const auto dup_ep = bound->RegisterPeer(2U, p1);
    Check(!dup_ep.has_value() &&
              dup_ep.error() == MpUdpTransportError::DuplicatePeer,
        "RegisterPeer rejects duplicate endpoint");
    Check(bound->RegisterPeer(2U, p2).has_value(), "RegisterPeer 2 succeeds");
    const auto full = bound->RegisterPeer(3U, p3);
    Check(!full.has_value() &&
              full.error() == MpUdpTransportError::PeerTableFull,
        "RegisterPeer rejects peer beyond max_peers cap");
    Check(bound->PeerCount() == 2U, "PeerCount reports 2");
    Check(bound->FindPeerEndpoint(1U) == p1, "FindPeerEndpoint finds peer 1");
    Check(bound->FindPeerId(p2) == 2U, "FindPeerId finds peer 2");
    Check(bound->UnregisterPeer(1U), "UnregisterPeer removes peer 1");
    Check(!bound->UnregisterPeer(1U), "UnregisterPeer second call is false");
    Check(bound->RegisterPeer(3U, p3).has_value(),
        "RegisterPeer succeeds after unregistering slot");

    // Verify SendTo boundary checks.
    const std::array<std::byte, 0U> empty_buf{};
    const auto send_empty = bound->SendTo(p2, empty_buf);
    Check(!send_empty.has_value() &&
              send_empty.error() == MpUdpTransportError::PacketEmpty,
        "SendTo rejects empty packet");

    std::vector<std::byte> too_big(kMpUdpMaxPacketBytes + 1U, std::byte{0xAB});
    const auto send_big = bound->SendTo(p2, too_big);
    Check(!send_big.has_value() &&
              send_big.error() == MpUdpTransportError::PacketTooLarge,
        "SendTo rejects >1200 byte packet");

    const std::array<std::byte, 4U> small_buf{
        std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    const auto send_unknown = bound->SendToPeer(999U, small_buf);
    Check(!send_unknown.has_value() &&
              send_unknown.error() == MpUdpTransportError::UnknownPeer,
        "SendToPeer rejects unknown peer_id");

    const auto bad_wait = bound->WaitReadable(kMpUdpMaxWaitTimeoutMs + 1U);
    Check(!bad_wait.has_value() &&
              bad_wait.error() == MpUdpTransportError::InvalidLimits,
        "WaitReadable rejects timeout above ceiling");
    const auto idle_wait = bound->WaitReadable(0U);
    Check(idle_wait.has_value() && !*idle_wait,
        "WaitReadable returns false on idle socket");

    // Verify move semantics transfer ownership cleanly.
    const MpIpv4Endpoint saved_ep = bound->bound_endpoint();
    MpUdpTransport moved(std::move(*bound));
    Check(!bound->IsOpen(), "moved-from transport is closed");
    Check(moved.IsOpen() && moved.bound_endpoint() == saved_ep,
        "moved-to transport owns socket and endpoint");
    Check(moved.PeerCount() == 2U, "moved-to transport keeps peer table");

    const auto moved_from_rx = bound->TryReceive();
    Check(!moved_from_rx.has_value() &&
              moved_from_rx.error() == MpUdpTransportError::NotBound,
        "moved-from TryReceive returns NotBound");

    moved.Close();
    Check(!moved.IsOpen(), "Close closes transport");
}

void TestOversizedEmptyAndMalformedRawUdpDatagrams()
{
    auto receiver = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = MpIpv4Endpoint::Loopback(0U),
        .max_peers = kMpUdpMaxPeers,
        .max_receive_batch = 16U,
        .auto_register_inbound_peers = true,
    });
    Check(receiver.has_value(), "receiver binds loopback");
    if (!receiver)
        return;

    RawTestUdpSender raw_sender;
    Check(raw_sender.IsValid(), "raw test UDP sender binds loopback");
    if (!raw_sender.IsValid())
        return;

    // 1. Exact 1201-byte oversized UDP datagram -> PacketTooLarge.
    {
        std::vector<std::byte> buf(kMpUdpMaxPacketBytes + 1U, std::byte{0x42});
        Check(raw_sender.SendRaw(receiver->bound_endpoint(), buf),
            "raw sender transmits 1201-byte UDP datagram");
        const auto ready = receiver->WaitReadable(500U);
        Check(ready.has_value() && *ready, "receiver wakes on 1201-byte packet");
        const auto rx = receiver->TryReceive();
        Check(!rx.has_value() &&
                  rx.error() == MpUdpTransportError::PacketTooLarge,
            "TryReceive rejects 1201-byte UDP datagram with PacketTooLarge");
    }

    // 2. 1500-byte oversized UDP datagram (triggers WSAEMSGSIZE on Windows).
    {
        std::vector<std::byte> buf(1500U, std::byte{0x55});
        Check(raw_sender.SendRaw(receiver->bound_endpoint(), buf),
            "raw sender transmits 1500-byte UDP datagram");
        const auto ready = receiver->WaitReadable(500U);
        Check(ready.has_value() && *ready, "receiver wakes on 1500-byte packet");
        const auto rx = receiver->TryReceive();
        Check(!rx.has_value() &&
                  rx.error() == MpUdpTransportError::PacketTooLarge,
            "TryReceive rejects 1500-byte UDP datagram with PacketTooLarge");
    }

    // 3. 0-byte empty UDP datagram -> PacketEmpty.
    {
        std::array<std::byte, 0U> empty{};
        Check(raw_sender.SendRaw(receiver->bound_endpoint(), empty),
            "raw sender transmits 0-byte UDP datagram");
        const auto ready = receiver->WaitReadable(500U);
        Check(ready.has_value() && *ready, "receiver wakes on 0-byte packet");
        const auto rx = receiver->TryReceive();
        Check(!rx.has_value() &&
                  rx.error() == MpUdpTransportError::PacketEmpty,
            "TryReceive rejects 0-byte UDP datagram with PacketEmpty");
    }

    // 4. Exact 1200-byte ceiling UDP datagram -> accepted cleanly.
    {
        std::vector<std::byte> max_buf(kMpUdpMaxPacketBytes, std::byte{0x7A});
        max_buf.front() = std::byte{0x11};
        max_buf.back() = std::byte{0xEE};
        Check(raw_sender.SendRaw(receiver->bound_endpoint(), max_buf),
            "raw sender transmits exact 1200-byte UDP datagram");
        const auto ready = receiver->WaitReadable(500U);
        Check(ready.has_value() && *ready, "receiver wakes on 1200-byte packet");
        const auto rx = receiver->TryReceive();
        Check(rx.has_value() && rx->has_value() &&
                  (*rx)->bytes.size() == kMpUdpMaxPacketBytes &&
                  (*rx)->bytes.front() == std::byte{0x11} &&
                  (*rx)->bytes.back() == std::byte{0xEE} &&
                  (*rx)->sender.port == raw_sender.local_port(),
            "TryReceive accepts exact 1200-byte datagram with intact payload");
    }

    Check(receiver->stats().oversized_datagrams_rejected == 2U,
        "oversized_datagrams_rejected == 2");
    Check(receiver->stats().empty_datagrams_rejected == 1U,
        "empty_datagrams_rejected == 1");

    // 5. Malformed & non-Hello spoofed packets do NOT pollute Host peer table.
    MpLobbyController host_ctrl;
    Check(host_ctrl.HostLobby(777U, "GuardRoom", "GuardHost", 1000U).has_value(),
        "HostLobby succeeds for malformed-datagram test");

    const std::array<std::byte, 16U> garbage{
        std::byte{'B'}, std::byte{'A'}, std::byte{'D'}, std::byte{'_'},
        std::byte{'D'}, std::byte{'A'}, std::byte{'T'}, std::byte{'A'},
        std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4},
        std::byte{5}, std::byte{6}, std::byte{7}, std::byte{8},
    };
    Check(raw_sender.SendRaw(receiver->bound_endpoint(), garbage),
        "raw sender sends malformed garbage to Host");

    const auto spoofed_ready = EncodeMpPacket(MpPacket{
        .sequence = 1U,
        .payload = MpSetReadyMessage{
            .session_id = 777U,
            .slot_index = 1U,
            .ready = true,
        },
    });
    Check(spoofed_ready.has_value(), "EncodeMpPacket builds spoofed SetReady");
    if (spoofed_ready)
    {
        Check(raw_sender.SendRaw(receiver->bound_endpoint(), *spoofed_ready),
            "raw sender sends spoofed SetReady from unknown endpoint");
    }

    // Wait briefly until both packets arrive and pump Host.
    std::uint64_t now_ms = 1005U;
    std::array<PeerNode, 1U> host_only{{{&*receiver, &host_ctrl}}};
    const bool both_rejected = PumpNodesUntil(host_only, now_ms, [&]() {
        return host_ctrl.ViewModel().stats.packets_rejected >= 2U;
    });
    Check(both_rejected, "Host rejected both malformed and spoofed packets");
    Check(host_ctrl.ViewModel().stats.packets_corrupted >= 1U,
        "Host counted corrupted/malformed datagram");
    Check(receiver->stats().malformed_unknown_datagrams_rejected == 1U,
        "Transport counted malformed unknown datagram");
    Check(receiver->PeerCount() == 0U,
        "Rogue malformed/non-Hello senders did NOT consume peer table slots");

    // 6. Strict client transport (auto_register_inbound_peers = false) drops
    // unsolicited datagrams from unregistered endpoints.
    auto strict_client = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = MpIpv4Endpoint::Loopback(0U),
        .max_peers = 4U,
        .max_receive_batch = 16U,
        .auto_register_inbound_peers = false,
    });
    Check(strict_client.has_value(), "strict client binds loopback");
    if (strict_client)
    {
        MpLobbyController client_ctrl;
        Check(client_ctrl.JoinDirect("StrictOne", 42U, 1000U).has_value(),
            "strict client JoinDirect succeeds");
        Check(raw_sender.SendRaw(strict_client->bound_endpoint(), garbage),
            "rogue sender transmits datagram to strict client");
        const auto ready = strict_client->WaitReadable(500U);
        Check(ready.has_value() && *ready,
            "strict client sees unsolicited packet");
        const auto pump = strict_client->PumpController(client_ctrl, 1010U);
        Check(pump.has_value() && pump->inbound_unknown_or_table_full == 1U,
            "strict client drops unknown-endpoint packet before controller");
        Check(strict_client->stats().unknown_peer_datagrams_dropped == 1U,
            "unknown_peer_datagrams_dropped == 1");
        Check(client_ctrl.ViewModel().stats.packets_rejected == 0U,
            "strict client controller never touched unsolicited packet");
    }
}

void TestFullHostAndTwoClientsLifecycleOverRealLoopbackUdp()
{
    auto host_net = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = MpIpv4Endpoint::Loopback(0U),
        .max_peers = kMpUdpMaxPeers,
        .max_receive_batch = 64U,
        .auto_register_inbound_peers = true,
    });
    auto client1_net = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = MpIpv4Endpoint::Loopback(0U),
        .max_peers = 4U,
        .max_receive_batch = 64U,
        .auto_register_inbound_peers = false,
    });
    auto client2_net = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = MpIpv4Endpoint::Loopback(0U),
        .max_peers = 4U,
        .max_receive_batch = 64U,
        .auto_register_inbound_peers = false,
    });

    Check(host_net.has_value() && client1_net.has_value() &&
              client2_net.has_value(),
        "Host and 2 Clients bind real OS 127.0.0.1:0 UDP sockets");
    if (!host_net || !client1_net || !client2_net)
        return;

    const MpIpv4Endpoint host_ep = host_net->bound_endpoint();
    const MpIpv4Endpoint c1_ep = client1_net->bound_endpoint();
    const MpIpv4Endpoint c2_ep = client2_net->bound_endpoint();
    Check(host_ep.port != 0U && c1_ep.port != 0U && c2_ep.port != 0U &&
              host_ep.port != c1_ep.port && host_ep.port != c2_ep.port &&
              c1_ep.port != c2_ep.port,
        "Host and 2 Clients received 3 distinct OS ephemeral ports");

    Check(client1_net->RegisterPeer(kMpHostPeerId, host_ep).has_value(),
        "Client 1 registers Host as kMpHostPeerId");
    Check(client2_net->RegisterPeer(kMpHostPeerId, host_ep).has_value(),
        "Client 2 registers Host as kMpHostPeerId");

    MpLobbyController host_ctrl;
    MpLobbyController client1_ctrl;
    MpLobbyController client2_ctrl;
    std::uint64_t now_ms = 10000U;

    Check(host_ctrl.HostLobby(0x55AA1234U, "Loopback Squad", "AlphaHost", now_ms)
              .has_value(),
        "HostLobby succeeds");
    Check(client1_ctrl.JoinDirect("BravoTwo", 0x1001U, now_ms).has_value(),
        "Client 1 JoinDirect succeeds");
    Check(client2_ctrl.JoinDirect("CharlieThree", 0x2002U, now_ms).has_value(),
        "Client 2 JoinDirect succeeds");

    std::array<PeerNode, 3U> nodes{{
        {&*host_net, &host_ctrl},
        {&*client1_net, &client1_ctrl},
        {&*client2_net, &client2_ctrl},
    }};

    // 1. Handshake over real OS UDP loopback until all 3 see 3-player Lobby.
    const bool joined = PumpNodesUntil(nodes, now_ms, [&]() {
        const auto hv = host_ctrl.ViewModel();
        const auto c1v = client1_ctrl.ViewModel();
        const auto c2v = client2_ctrl.ViewModel();
        return hv.state == MpSessionState::Lobby && hv.connected_count == 3U &&
               c1v.state == MpSessionState::Lobby && c1v.connected_count == 3U &&
               c2v.state == MpSessionState::Lobby && c2v.connected_count == 3U;
    });
    Check(joined, "Host and 2 Clients complete UDP Welcome + LobbySnapshot");
    Check(host_net->PeerCount() == 2U,
        "Host auto-registered exactly 2 UDP client peers");
    Check(host_net->FindPeerId(c1_ep).has_value() &&
              host_net->FindPeerId(c2_ep).has_value(),
        "Host peer table maps both client loopback endpoints");
    Check(client1_ctrl.ViewModel().session_id == 0x55AA1234U &&
              client2_ctrl.ViewModel().session_id == 0x55AA1234U,
        "Both clients adopted Host session_id");

    // 2. Inject mid-lobby oversized + malformed UDP datagrams from a rogue raw
    // socket and verify the active 3-player lobby survives untouched.
    {
        RawTestUdpSender rogue;
        Check(rogue.IsValid(), "mid-lobby rogue raw UDP sender valid");
        std::vector<std::byte> oversized(1350U, std::byte{0xCC});
        const std::array<std::byte, 12U> corrupted{
            std::byte{'O'}, std::byte{'O'}, std::byte{'M'}, std::byte{'P'},
            std::byte{'0'}, std::byte{'0'}, std::byte{'0'}, std::byte{'1'},
            std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF},
        };
        Check(rogue.SendRaw(host_ep, oversized),
            "rogue sends 1350-byte UDP datagram mid-lobby");
        Check(rogue.SendRaw(host_ep, corrupted),
            "rogue sends truncated/corrupted OOMP0001 datagram mid-lobby");

        const bool handled = PumpNodesUntil(nodes, now_ms, [&]() {
            return host_net->stats().oversized_datagrams_rejected >= 1U &&
                   host_net->stats().malformed_unknown_datagrams_rejected >= 1U;
        });
        Check(handled, "Host rejected mid-lobby oversized and corrupted packets");
        Check(host_net->PeerCount() == 2U,
            "Mid-lobby rogue sender did NOT alter Host peer table");
        Check(host_ctrl.ViewModel().connected_count == 3U,
            "Mid-lobby rogue packets did NOT disrupt 3-player lobby");
    }

    // 3. All 3 players mark Ready over live UDP.
    Check(host_ctrl.SetReady(true, now_ms).has_value(), "Host SetReady(true)");
    Check(client1_ctrl.SetReady(true, now_ms).has_value(),
        "Client 1 SetReady(true)");
    Check(client2_ctrl.SetReady(true, now_ms).has_value(),
        "Client 2 SetReady(true)");

    const bool all_ready = PumpNodesUntil(nodes, now_ms, [&]() {
        const auto hv = host_ctrl.ViewModel();
        const auto c1v = client1_ctrl.ViewModel();
        const auto c2v = client2_ctrl.ViewModel();
        auto count_ready = [](const MpLobbyViewModel& vm) {
            int n = 0;
            for (const auto& slot : vm.slots)
            {
                if (slot.occupied && slot.ready)
                    ++n;
            }
            return n;
        };
        return hv.can_start_match && count_ready(hv) == 3 &&
               count_ready(c1v) == 3 && count_ready(c2v) == 3;
    });
    Check(all_ready, "All 3 peers converge on Ready state over real UDP");

    // 4. Host starts match over live UDP.
    Check(host_ctrl.StartMatch(0xDEADBEEFU, 60U, now_ms).has_value(),
        "Host StartMatch succeeds");
    const bool in_match = PumpNodesUntil(nodes, now_ms, [&]() {
        const auto hv = host_ctrl.ViewModel();
        const auto c1v = client1_ctrl.ViewModel();
        const auto c2v = client2_ctrl.ViewModel();
        return hv.state == MpSessionState::InMatch &&
               hv.phase == MpLobbyPhase::InMatch &&
               c1v.state == MpSessionState::InMatch &&
               c1v.match_seed == 0xDEADBEEFU && c1v.tick_rate_hz == 60U &&
               c2v.state == MpSessionState::InMatch &&
               c2v.match_seed == 0xDEADBEEFU && c2v.tick_rate_hz == 60U;
    });
    Check(in_match, "All 3 peers enter InMatch with seed and tick rate");

    // 5. All 3 players submit input ticks and verify full relay over real UDP.
    Check(host_ctrl
              .SubmitInput(
                  MpLocalInputFrame{
                      .sim_tick = 1U,
                      .action_bits = 0x0005U,
                      .move_x_q12 = 1024,
                      .move_y_q12 = 0,
                      .aim_yaw_q12 = 256,
                      .aim_pitch_q12 = -64,
                  },
                  now_ms)
              .has_value(),
        "Host SubmitInput tick 1 succeeds");
    Check(client1_ctrl
              .SubmitInput(
                  MpLocalInputFrame{
                      .sim_tick = 1U,
                      .action_bits = 0x000AU,
                      .move_x_q12 = -512,
                      .move_y_q12 = -2048,
                      .aim_yaw_q12 = 768,
                      .aim_pitch_q12 = 128,
                  },
                  now_ms)
              .has_value(),
        "Client 1 SubmitInput tick 1 succeeds");
    Check(client2_ctrl
              .SubmitInput(
                  MpLocalInputFrame{
                      .sim_tick = 1U,
                      .action_bits = 0x0011U,
                      .move_x_q12 = 2048,
                      .move_y_q12 = 512,
                      .aim_yaw_q12 = -1024,
                      .aim_pitch_q12 = 0,
                  },
                  now_ms)
              .has_value(),
        "Client 2 SubmitInput tick 1 succeeds");

    std::vector<MpInputTickMessage> host_inputs;
    std::vector<MpInputTickMessage> c1_inputs;
    std::vector<MpInputTickMessage> c2_inputs;
    const bool inputs_relayed = PumpNodesUntil(nodes, now_ms, [&]() {
        auto append_inputs = [](MpLobbyController& ctrl,
                                 std::vector<MpInputTickMessage>& out) {
            auto drained = ctrl.DrainReceivedInputs();
            out.insert(out.end(), drained.begin(), drained.end());
        };
        append_inputs(host_ctrl, host_inputs);
        append_inputs(client1_ctrl, c1_inputs);
        append_inputs(client2_ctrl, c2_inputs);
        return host_inputs.size() >= 2U && c1_inputs.size() >= 2U &&
               c2_inputs.size() >= 2U;
    });
    Check(inputs_relayed,
        "Host and both Clients received relayed InputTick datagrams over UDP");

    const std::uint8_t c1_slot = client1_ctrl.ViewModel().local_slot;
    const std::uint8_t c2_slot = client2_ctrl.ViewModel().local_slot;
    auto has_input = [](const std::vector<MpInputTickMessage>& list,
                         const std::uint8_t slot,
                         const std::uint16_t action_bits) {
        return std::any_of(list.begin(), list.end(),
            [&](const MpInputTickMessage& msg) {
                return msg.slot_index == slot && msg.sim_tick == 1U &&
                       msg.action_bits == action_bits;
            });
    };
    Check(has_input(host_inputs, c1_slot, 0x000AU) &&
              has_input(host_inputs, c2_slot, 0x0011U),
        "Host received exact InputTicks from Client 1 and Client 2");
    Check(has_input(c1_inputs, 0U, 0x0005U) &&
              has_input(c1_inputs, c2_slot, 0x0011U),
        "Client 1 received exact InputTicks from Host and Client 2");
    Check(has_input(c2_inputs, 0U, 0x0005U) &&
              has_input(c2_inputs, c1_slot, 0x000AU),
        "Client 2 received exact InputTicks from Host and Client 1");

    // 6. Client 2 leaves cleanly -> Host and Client 1 observe 2 players.
    Check(client2_ctrl.LeaveLobby(now_ms).has_value(),
        "Client 2 LeaveLobby succeeds");
    const bool c2_left = PumpNodesUntil(nodes, now_ms, [&]() {
        return host_ctrl.ViewModel().connected_count == 2U &&
               client1_ctrl.ViewModel().connected_count == 2U &&
               client2_ctrl.ViewModel().state == MpSessionState::Disconnected;
    });
    Check(c2_left,
        "Client 2 graceful LeaveLobby propagated to Host and Client 1");
    Check(host_net->PeerCount() == 1U,
        "Host reclaimed peer-table slot after Client 2 graceful Disconnect");

    // 7. Host shuts down cleanly -> Client 1 receives HostShutdown.
    Check(host_ctrl.LeaveLobby(now_ms).has_value(), "Host LeaveLobby succeeds");
    const bool host_shutdown = PumpNodesUntil(nodes, now_ms, [&]() {
        const auto c1v = client1_ctrl.ViewModel();
        return host_ctrl.ViewModel().state == MpSessionState::Disconnected &&
               c1v.state == MpSessionState::Disconnected &&
               c1v.last_disconnect_reason == MpDisconnectReason::HostShutdown;
    });
    Check(host_shutdown,
        "Host shutdown delivered HostShutdown to Client 1 over UDP");
    Check(host_net->PeerCount() == 0U,
        "Host reclaimed remaining peer-table slot after HostShutdown");

    // 8. Non-vacuous transport byte/datagram counters.
    Check(host_net->stats().datagrams_sent > 0U &&
              host_net->stats().bytes_sent > 0U &&
              host_net->stats().datagrams_received > 0U &&
              host_net->stats().bytes_received > 0U &&
              host_net->stats().send_errors == 0U &&
              host_net->stats().receive_errors == 0U,
        "Host transport recorded real UDP traffic with zero OS I/O errors");
    Check(client1_net->stats().datagrams_sent > 0U &&
              client1_net->stats().datagrams_received > 0U &&
              client1_net->stats().send_errors == 0U &&
              client1_net->stats().receive_errors == 0U,
        "Client 1 transport recorded real UDP traffic with zero OS I/O errors");
    Check(client2_net->stats().datagrams_sent > 0U &&
              client2_net->stats().datagrams_received > 0U &&
              client2_net->stats().send_errors == 0U &&
              client2_net->stats().receive_errors == 0U,
        "Client 2 transport recorded real UDP traffic with zero OS I/O errors");
}

void TestClosedPeerPortDoesNotPoisonHostReceive()
{
    auto host = MpUdpTransport::Bind();
    auto ephemeral = MpUdpTransport::Bind();
    auto healthy = MpUdpTransport::Bind();
    Check(host.has_value() && ephemeral.has_value() && healthy.has_value(),
        "sockets bind for closed-peer resilience test");
    if (!host || !ephemeral || !healthy)
        return;

    const MpIpv4Endpoint dead_ep = ephemeral->bound_endpoint();
    ephemeral->Close();

    // Sending to a closed loopback port triggers ICMP Port Unreachable on
    // Windows (WSAECONNRESET unless SIO_UDP_CONNRESET is disabled / ignored).
    const std::array<std::byte, 4U> probe{
        std::byte{0xDE}, std::byte{0xAD}, std::byte{0xBE}, std::byte{0xEF}};
    Check(host->SendTo(dead_ep, probe).has_value(),
        "Host sends probe to closed loopback port");

    const std::array<std::byte, 5U> alive{
        std::byte{'H'}, std::byte{'E'}, std::byte{'L'}, std::byte{'L'},
        std::byte{'O'}};
    Check(healthy->SendTo(host->bound_endpoint(), alive).has_value(),
        "Healthy peer sends valid datagram to Host");

    bool got_healthy = false;
    for (int i = 0; i < 100 && !got_healthy; ++i)
    {
        const auto rx = host->TryReceive();
        Check(rx.has_value(),
            "Host TryReceive does not fail with WSAECONNRESET");
        if (rx && rx->has_value())
        {
            Check((*rx)->sender == healthy->bound_endpoint() &&
                      (*rx)->bytes.size() == alive.size(),
                "Host received intact datagram from healthy peer");
            got_healthy = true;
        }
        else
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    Check(got_healthy, "Host recovered and received healthy datagram");
    Check(host->stats().receive_errors == 0U,
        "Closed peer did not increment Host receive_errors");
}

void TestRejectedHellosCannotExhaustHostPeerTable()
{
    auto host_net = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = MpIpv4Endpoint::Loopback(0U),
        .max_peers = kMpUdpMaxPeers,
        .max_receive_batch = 64U,
        .auto_register_inbound_peers = true,
    });
    Check(host_net.has_value(), "DoS regression Host binds loopback");
    if (!host_net)
        return;

    MpLobbyController host_ctrl;
    std::uint64_t now_ms = 20000U;
    Check(host_ctrl.HostLobby(0x7777U, "HardenedLobby", "HostAlpha", now_ms)
              .has_value(),
        "DoS regression HostLobby succeeds");

    const MpIpv4Endpoint host_ep = host_net->bound_endpoint();
    std::array<PeerNode, 1U> host_only{{{&*host_net, &host_ctrl}}};

    // Wave A: 20 out-of-window sequence Hellos (seq = 2000 > max_sequence_jump
    // 1024) from 20 distinct ephemeral OS UDP ports.
    const auto oow_name = MpSanitizedName::From("SeqFlooder");
    Check(oow_name.has_value(), "SeqFlooder name valid");
    if (!oow_name)
        return;
    const auto oow_hello = EncodeMpPacket(MpPacket{
        .sequence = 2000U,
        .payload = MpHelloMessage{
            .player_name = *oow_name,
            .client_nonce = 0xAA01U,
        },
    });
    Check(oow_hello.has_value(), "EncodeMpPacket builds out-of-window Hello");
    if (!oow_hello)
        return;

    const std::uint64_t initial_rejected =
        host_ctrl.ViewModel().stats.packets_rejected;
    for (int i = 0; i < 20; ++i)
    {
        RawTestUdpSender attacker;
        Check(attacker.IsValid(), "Wave A attacker socket valid");
        Check(attacker.SendRaw(host_ep, *oow_hello),
            "Wave A attacker sends out-of-window Hello");
        const std::uint64_t expected_rejected =
            initial_rejected + static_cast<std::uint64_t>(i + 1);
        const bool rejected = PumpNodesUntil(host_only, now_ms, [&]() {
            return host_ctrl.ViewModel().stats.packets_rejected >=
                   expected_rejected;
        });
        Check(rejected, "Host rejected out-of-window Hello");
    }
    Check(host_net->PeerCount() == 0U,
        "20 out-of-window Hellos leaked 0 peer-table slots");

    // Wave B: 20 DuplicateName Hellos (valid seq=1) from 20 distinct ephemeral
    // UDP ports -> Host must deliver Reject AND immediately reclaim every slot.
    const auto dup_name = MpSanitizedName::From("HostAlpha");
    Check(dup_name.has_value(), "HostAlpha name valid");
    if (!dup_name)
        return;
    const auto dup_hello = EncodeMpPacket(MpPacket{
        .sequence = 1U,
        .payload = MpHelloMessage{
            .player_name = *dup_name,
            .client_nonce = 0xBB01U,
        },
    });
    Check(dup_hello.has_value(), "EncodeMpPacket builds DuplicateName Hello");
    if (!dup_hello)
        return;

    for (int i = 0; i < 20; ++i)
    {
        auto attacker = MpUdpTransport::Bind();
        Check(attacker.has_value(), "Wave B attacker binds loopback");
        if (!attacker)
            return;
        Check(attacker->SendTo(host_ep, *dup_hello).has_value(),
            "Wave B attacker sends DuplicateName Hello");
        const std::uint64_t prev_sent = host_net->stats().datagrams_sent;
        const bool sent_reject = PumpNodesUntil(host_only, now_ms, [&]() {
            return host_net->stats().datagrams_sent > prev_sent;
        });
        Check(sent_reject, "Host sent Reject for DuplicateName Hello");
        Check(host_net->PeerCount() == 0U,
            "Host reclaimed peer-table slot right after DuplicateName Reject");

        if (i == 0 || i == 19)
        {
            const auto ready = attacker->WaitReadable(500U);
            Check(ready.has_value() && *ready,
                "Wave B attacker received Reject datagram");
            const auto rx = attacker->TryReceive();
            Check(rx.has_value() && rx->has_value(),
                "Wave B attacker TryReceive succeeded");
            if (rx && rx->has_value())
            {
                const auto decoded = DecodeMpPacket((*rx)->bytes);
                Check(decoded.has_value() &&
                          MessageTypeOf(decoded->payload) ==
                              MpMessageType::Reject &&
                          std::get<MpRejectMessage>(decoded->payload).reason ==
                              MpRejectReason::DuplicateName,
                    "Wave B attacker decoded exact Reject(DuplicateName)");
            }
        }
    }

    // Wave C: Fill all 3 client squad slots -> send 20 LobbyFull Hellos from
    // distinct ephemeral ports -> 1 client leaves -> legitimate client joins!
    auto c1_net = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = MpIpv4Endpoint::Loopback(0U),
        .max_peers = 4U,
        .max_receive_batch = 64U,
        .auto_register_inbound_peers = false,
    });
    auto c2_net = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = MpIpv4Endpoint::Loopback(0U),
        .max_peers = 4U,
        .max_receive_batch = 64U,
        .auto_register_inbound_peers = false,
    });
    auto c3_net = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = MpIpv4Endpoint::Loopback(0U),
        .max_peers = 4U,
        .max_receive_batch = 64U,
        .auto_register_inbound_peers = false,
    });
    Check(c1_net.has_value() && c2_net.has_value() && c3_net.has_value(),
        "3 squad clients bind loopback");
    if (!c1_net || !c2_net || !c3_net)
        return;

    Check(c1_net->RegisterPeer(kMpHostPeerId, host_ep).has_value() &&
              c2_net->RegisterPeer(kMpHostPeerId, host_ep).has_value() &&
              c3_net->RegisterPeer(kMpHostPeerId, host_ep).has_value(),
        "3 squad clients register Host endpoint");

    MpLobbyController c1_ctrl;
    MpLobbyController c2_ctrl;
    MpLobbyController c3_ctrl;
    Check(c1_ctrl.JoinDirect("SquadOne", 0x3001U, now_ms).has_value() &&
              c2_ctrl.JoinDirect("SquadTwo", 0x3002U, now_ms).has_value() &&
              c3_ctrl.JoinDirect("SquadThree", 0x3003U, now_ms).has_value(),
        "3 squad clients call JoinDirect");

    std::array<PeerNode, 4U> squad_nodes{{
        {&*host_net, &host_ctrl},
        {&*c1_net, &c1_ctrl},
        {&*c2_net, &c2_ctrl},
        {&*c3_net, &c3_ctrl},
    }};
    const bool squad_full = PumpNodesUntil(squad_nodes, now_ms, [&]() {
        return host_ctrl.ViewModel().connected_count == 4U &&
               c1_ctrl.ViewModel().state == MpSessionState::Lobby &&
               c2_ctrl.ViewModel().state == MpSessionState::Lobby &&
               c3_ctrl.ViewModel().state == MpSessionState::Lobby;
    });
    Check(squad_full, "4-player squad filled over real UDP");
    Check(host_net->PeerCount() == 3U, "Host holds exactly 3 active peers");

    const auto overflow_name = MpSanitizedName::From("ExtraPeer");
    Check(overflow_name.has_value(), "ExtraPeer name valid");
    if (!overflow_name)
        return;
    const auto full_hello = EncodeMpPacket(MpPacket{
        .sequence = 1U,
        .payload = MpHelloMessage{
            .player_name = *overflow_name,
            .client_nonce = 0xCC01U,
        },
    });
    Check(full_hello.has_value(), "EncodeMpPacket builds LobbyFull Hello");
    if (!full_hello)
        return;

    for (int i = 0; i < 20; ++i)
    {
        auto extra = MpUdpTransport::Bind();
        Check(extra.has_value(), "Wave C extra sender binds loopback");
        if (!extra)
            return;
        Check(extra->SendTo(host_ep, *full_hello).has_value(),
            "Wave C extra sends Hello to full lobby");
        const std::uint64_t prev_sent = host_net->stats().datagrams_sent;
        const bool sent_reject = PumpNodesUntil(host_only, now_ms, [&]() {
            return host_net->stats().datagrams_sent > prev_sent;
        });
        Check(sent_reject, "Host sent Reject(LobbyFull)");
        Check(host_net->PeerCount() == 3U,
            "LobbyFull Reject reclaimed peer-table slot immediately");

        if (i == 0)
        {
            const auto ready = extra->WaitReadable(500U);
            Check(ready.has_value() && *ready,
                "Wave C extra received LobbyFull Reject");
            const auto rx = extra->TryReceive();
            if (rx && rx->has_value())
            {
                const auto decoded = DecodeMpPacket((*rx)->bytes);
                Check(decoded.has_value() &&
                          MessageTypeOf(decoded->payload) ==
                              MpMessageType::Reject &&
                          std::get<MpRejectMessage>(decoded->payload).reason ==
                              MpRejectReason::LobbyFull,
                    "Wave C extra decoded exact Reject(LobbyFull)");
            }
            else
            {
                Check(false, "Wave C extra failed to receive LobbyFull Reject");
            }
        }
    }

    // Slot 3 leaves cleanly -> slot reclaimed -> legitimate client joins!
    Check(c3_ctrl.LeaveLobby(now_ms).has_value(), "SquadThree leaves lobby");
    const bool c3_left = PumpNodesUntil(squad_nodes, now_ms, [&]() {
        return host_ctrl.ViewModel().connected_count == 3U &&
               host_net->PeerCount() == 2U;
    });
    Check(c3_left, "Host evicted SquadThree and reclaimed its UDP peer slot");

    auto legit_net = MpUdpTransport::Bind(MpUdpTransportOptions{
        .bind_endpoint = MpIpv4Endpoint::Loopback(0U),
        .max_peers = 4U,
        .max_receive_batch = 64U,
        .auto_register_inbound_peers = false,
    });
    Check(legit_net.has_value(), "LegitSurvivor binds loopback");
    if (!legit_net)
        return;
    Check(legit_net->RegisterPeer(kMpHostPeerId, host_ep).has_value(),
        "LegitSurvivor registers Host endpoint");

    MpLobbyController legit_ctrl;
    Check(legit_ctrl.JoinDirect("LegitSurvivor", 0x4004U, now_ms).has_value(),
        "LegitSurvivor calls JoinDirect");

    std::array<PeerNode, 4U> post_attack_nodes{{
        {&*host_net, &host_ctrl},
        {&*c1_net, &c1_ctrl},
        {&*c2_net, &c2_ctrl},
        {&*legit_net, &legit_ctrl},
    }};
    const bool legit_joined = PumpNodesUntil(post_attack_nodes, now_ms, [&]() {
        const auto lv = legit_ctrl.ViewModel();
        return lv.state == MpSessionState::Lobby &&
               lv.connected_count == 4U &&
               lv.session_id == 0x7777U &&
               host_ctrl.ViewModel().connected_count == 4U;
    });
    Check(legit_joined,
        "LegitSurvivor joins cleanly after 60 rejected Hellos from distinct ports");
    Check(host_net->PeerCount() == 3U,
        "Host peer table holds exactly the 3 active admitted clients");
    Check(host_net->stats().peer_table_full_drops == 0U,
        "Zero PeerTableFull drops occurred during sequential rejected-Hello flood");
}

void TestOptInBroadcastGating()
{
    // IsValidSendTarget must continue rejecting 255.255.255.255 even with
    // opt-in SendBroadcast added.
    const MpIpv4Endpoint broadcast_ep{
        .octets = {255U, 255U, 255U, 255U},
        .port = 27960U,
    };
    Check(broadcast_ep.IsBroadcast() && !broadcast_ep.IsValidSendTarget(),
        "IsValidSendTarget continues rejecting 255.255.255.255");

    // Unbound transport rejects SendBroadcast with NotBound.
    const std::array<std::byte, 4U> payload{
        std::byte{'P'}, std::byte{'I'}, std::byte{'N'}, std::byte{'G'}};
    MpUdpTransport unbound;
    Check(unbound.SendBroadcast(27960U, payload).error() ==
              MpUdpTransportError::NotBound,
        "SendBroadcast fails closed on unbound transport");

    // Default-bound transport (allow_broadcast == false) rejects SendBroadcast.
    auto no_bcast = MpUdpTransport::Bind();
    Check(no_bcast.has_value() && !no_bcast->options().allow_broadcast,
        "default Bind leaves allow_broadcast false");
    if (no_bcast)
    {
        Check(no_bcast->SendBroadcast(27960U, payload).error() ==
                  MpUdpTransportError::SocketOptionFailed,
            "SendBroadcast fails closed when allow_broadcast is false");
        Check(no_bcast->SendTo(broadcast_ep, payload).error() ==
                  MpUdpTransportError::InvalidEndpoint,
            "SendTo still rejects broadcast endpoint");
    }

    // Opt-in allow_broadcast == true binds cleanly and validates port & size bounds.
    MpUdpTransportOptions bcast_opts{};
    bcast_opts.bind_endpoint = MpIpv4Endpoint::Loopback(0U);
    bcast_opts.allow_broadcast = true;
    auto with_bcast = MpUdpTransport::Bind(bcast_opts);
    Check(with_bcast.has_value() && with_bcast->options().allow_broadcast,
        "Bind with allow_broadcast=true succeeds");
    if (with_bcast)
    {
        Check(with_bcast->SendBroadcast(0U, payload).error() ==
                  MpUdpTransportError::InvalidEndpoint,
            "SendBroadcast rejects port == 0");
        Check(with_bcast->SendBroadcast(27960U, {}).error() ==
                  MpUdpTransportError::PacketEmpty,
            "SendBroadcast rejects empty payload");
        std::vector<std::byte> too_big(kMpUdpMaxDatagramBytes + 1U, std::byte{0x41});
        Check(with_bcast->SendBroadcast(27960U, too_big).error() ==
                  MpUdpTransportError::PacketTooLarge,
            "SendBroadcast rejects payload > kMpUdpMaxDatagramBytes");
    }
}
} // namespace

int main()
{
    TestIpv4EndpointParsingAndValidation();
    TestBindOptionsRaiiMoveAndPeerTableBounds();
    TestOversizedEmptyAndMalformedRawUdpDatagrams();
    TestFullHostAndTwoClientsLifecycleOverRealLoopbackUdp();
    TestClosedPeerPortDoesNotPoisonHostReceive();
    TestRejectedHellosCannotExhaustHostPeerTable();
    TestOptInBroadcastGating();

    if (g_failures != 0)
    {
        std::cerr << "omega_mp_udp_transport_tests: " << g_failures
                  << " failure(s)\n";
        return 1;
    }
    std::cout << "omega_mp_udp_transport_tests: ALL PASS\n";
    return 0;
}
