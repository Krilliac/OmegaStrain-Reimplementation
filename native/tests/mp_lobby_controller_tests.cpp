#include "omega/multiplayer/mp_lobby_controller.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
using namespace omega::multiplayer;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

// Deterministic in-memory virtual packet bus with configurable packet drop,
// duplication, single-bit corruption, and out-of-order pair reversal.
class SimulatedPacketBus final
{
public:
    struct Envelope final
    {
        bool to_host = false;
        std::uint32_t client_peer_id = 0U;
        std::vector<std::byte> bytes{};
    };

    void BindHost(MpLobbyController* const host) noexcept { host_ = host; }

    void BindClient(
        const std::uint32_t peer_id, MpLobbyController* const client)
    {
        clients_.push_back(ClientEndpoint{
            .peer_id = peer_id,
            .controller = client,
            .silenced = false,
        });
    }

    void SetClientSilenced(const std::uint32_t peer_id, const bool silenced)
    {
        for (auto& endpoint : clients_)
        {
            if (endpoint.peer_id == peer_id)
                endpoint.silenced = silenced;
        }
    }

    // Fault injection knobs (consumed deterministically on matching packets).
    void DropNextToHost(const std::size_t count) noexcept
    {
        drop_next_to_host_ = count;
    }
    void DuplicateNextToHost(const std::size_t count) noexcept
    {
        duplicate_next_to_host_ = count;
    }
    void CorruptNextToHostBit(const std::size_t count) noexcept
    {
        corrupt_next_to_host_ = count;
    }
    void ReverseNextToHostPair() noexcept { reverse_next_to_host_pair_ = true; }

    [[nodiscard]] std::size_t bus_dropped_count() const noexcept
    {
        return bus_dropped_count_;
    }

    void Pump(const std::uint64_t now_ms)
    {
        std::vector<Envelope> batch;

        // 1. Step host and enqueue host -> client datagrams.
        if (host_ != nullptr)
        {
            auto host_out = host_->Step(now_ms);
            Check(host_out.has_value(), "host controller Step succeeds");
            if (host_out)
            {
                for (auto& datagram : *host_out)
                {
                    batch.push_back(Envelope{
                        .to_host = false,
                        .client_peer_id = datagram.peer_id,
                        .bytes = std::move(datagram.bytes),
                    });
                }
            }
        }

        // 2. Step every client and enqueue client -> host datagrams.
        std::vector<Envelope> to_host_batch;
        for (auto& endpoint : clients_)
        {
            if (endpoint.controller == nullptr)
                continue;
            auto client_out = endpoint.controller->Step(now_ms);
            Check(client_out.has_value(), "client controller Step succeeds");
            if (!client_out || endpoint.silenced)
                continue;
            for (auto& datagram : *client_out)
            {
                to_host_batch.push_back(Envelope{
                    .to_host = true,
                    .client_peer_id = endpoint.peer_id,
                    .bytes = std::move(datagram.bytes),
                });
            }
        }

        if (reverse_next_to_host_pair_ && to_host_batch.size() >= 2U)
        {
            std::swap(to_host_batch[0U], to_host_batch[1U]);
            reverse_next_to_host_pair_ = false;
        }

        for (auto& env : to_host_batch)
        {
            if (drop_next_to_host_ > 0U)
            {
                --drop_next_to_host_;
                ++bus_dropped_count_;
                continue;
            }
            if (corrupt_next_to_host_ > 0U && !env.bytes.empty())
            {
                --corrupt_next_to_host_;
                Envelope corrupted = env;
                corrupted.bytes.back() ^= std::byte{0x01U};
                batch.push_back(std::move(corrupted));
                // Also deliver the valid original next so tests can observe
                // clean rejection without halting subsequent progress.
                batch.push_back(std::move(env));
                continue;
            }
            if (duplicate_next_to_host_ > 0U)
            {
                --duplicate_next_to_host_;
                Envelope copy = env;
                batch.push_back(std::move(env));
                batch.push_back(std::move(copy));
                continue;
            }
            batch.push_back(std::move(env));
        }

        // 3. Deliver every envelope.
        for (const auto& env : batch)
        {
            if (env.to_host)
            {
                if (host_ != nullptr)
                {
                    (void)host_->ReceiveDatagram(
                        env.client_peer_id, env.bytes, now_ms);
                }
            }
            else
            {
                for (auto& endpoint : clients_)
                {
                    if (endpoint.peer_id == env.client_peer_id &&
                        endpoint.controller != nullptr && !endpoint.silenced)
                    {
                        (void)endpoint.controller->ReceiveDatagram(
                            kMpHostPeerId, env.bytes, now_ms);
                    }
                }
            }
        }
    }

private:
    struct ClientEndpoint final
    {
        std::uint32_t peer_id = 0U;
        MpLobbyController* controller = nullptr;
        bool silenced = false;
    };

    MpLobbyController* host_ = nullptr;
    std::vector<ClientEndpoint> clients_{};
    std::size_t drop_next_to_host_ = 0U;
    std::size_t duplicate_next_to_host_ = 0U;
    std::size_t corrupt_next_to_host_ = 0U;
    bool reverse_next_to_host_pair_ = false;
    std::size_t bus_dropped_count_ = 0U;
};

void TypeText(MpMenuState& menu, const std::string_view text)
{
    for (const char ch : text)
        menu = StepMpMenu(menu, MpMenuInput{.text_char = ch}).state;
}

void TestMenuActionBridgeAndInvalidInputs()
{
    // Drive real mp_menu.h reducer to produce MpMenuActionType::StartHost.
    MpMenuState host_menu{};
    // Root row 0 is HostGame -> enter HostGame screen.
    host_menu = StepMpMenu(host_menu, MpMenuInput{.primary = true}).state;
    Check(host_menu.screen == MpScreen::HostGame, "entered HostGame screen");
    // Row 1 is server_name text field.
    host_menu = StepMpMenu(host_menu, MpMenuInput{.down = true}).state;
    host_menu = StepMpMenu(host_menu, MpMenuInput{.primary = true}).state;
    TypeText(host_menu, "CoopSquad");
    host_menu = StepMpMenu(host_menu, MpMenuInput{.primary = true}).state;
    // Row 2 is StartHost action.
    host_menu = StepMpMenu(host_menu, MpMenuInput{.down = true}).state;
    const MpMenuStep start_host_step =
        StepMpMenu(host_menu, MpMenuInput{.primary = true});
    Check(start_host_step.action.type == MpMenuActionType::StartHost,
        "menu emitted StartHost action");

    MpLobbyController host_ctrl;
    // Receiving while inactive increments packets_dropped cleanly.
    const std::array<std::byte, 4U> junk{};
    const auto inactive_rx = host_ctrl.ReceiveDatagram(101U, junk, 100U);
    Check(!inactive_rx && inactive_rx.error() == MpSessionError::InvalidState,
        "inactive controller rejects incoming datagram");
    Check(host_ctrl.ViewModel().stats.packets_dropped == 1U,
        "inactive datagram increments packets_dropped");

    const auto applied_host = host_ctrl.ApplyMenuAction(
        start_host_step.action, "Leader", 0x42424242U, 100U);
    Check(applied_host.has_value() && *applied_host,
        "ApplyMenuAction consumed StartHost");
    const auto host_vm = host_ctrl.ViewModel();
    Check(host_vm.active && host_vm.role == MpSessionRole::Host &&
              host_vm.state == MpSessionState::Lobby &&
              host_vm.lobby_name.view() == "CoopSquad" &&
              host_vm.connected_count == 1U && !host_vm.can_start_match,
        "Host ViewModel reflects menu-driven lobby creation");

    // Drive mp_menu.h DirectConnect -> MpMenuActionType::Connect.
    MpMenuState client_menu{};
    client_menu = StepMpMenu(client_menu, MpMenuInput{.down = true}).state;
    client_menu = StepMpMenu(client_menu, MpMenuInput{.primary = true}).state;
    Check(client_menu.screen == MpScreen::DirectConnect,
        "entered DirectConnect screen");
    client_menu = StepMpMenu(client_menu, MpMenuInput{.primary = true}).state;
    TypeText(client_menu, "127.0.0.1:7777");
    client_menu = StepMpMenu(client_menu, MpMenuInput{.primary = true}).state;
    client_menu = StepMpMenu(client_menu, MpMenuInput{.down = true}).state;
    const MpMenuStep connect_step =
        StepMpMenu(client_menu, MpMenuInput{.primary = true});
    Check(connect_step.action.type == MpMenuActionType::Connect,
        "menu emitted Connect action");

    MpLobbyController client_ctrl;
    const auto applied_connect =
        client_ctrl.ApplyMenuAction(connect_step.action, "Scout", 777U, 100U);
    Check(applied_connect.has_value() && *applied_connect,
        "ApplyMenuAction consumed Connect");
    Check(client_ctrl.connection_target() == "127.0.0.1:7777",
        "controller recorded sanitized connection target");
    Check(client_ctrl.ViewModel().state == MpSessionState::Connecting,
        "client controller entered Connecting state");

    // Non-session menu intents return false cleanly without error.
    const auto noop = client_ctrl.ApplyMenuAction(
        MpMenuAction{.type = MpMenuActionType::RefreshServerList}, "Scout", 1U,
        100U);
    Check(noop.has_value() && !*noop,
        "RefreshServerList returns false cleanly");

    // Empty connection target fails closed.
    MpLobbyController bad_client;
    const auto empty_target = bad_client.ApplyMenuAction(
        MpMenuAction{.type = MpMenuActionType::Connect}, "Scout", 1U, 100U);
    Check(!empty_target && empty_target.error() == MpSessionError::InvalidName,
        "Connect with empty target fails closed");
}

void TestFourPlayerLifecycleOverFaultyPacketBus()
{
    MpSessionLimits limits{};
    limits.heartbeat_interval_ms = 500U;
    limits.heartbeat_timeout_ms = 2000U;

    MpLobbyController host(limits);
    MpLobbyController c1(limits);
    MpLobbyController c2(limits);
    MpLobbyController c3(limits);

    SimulatedPacketBus bus;
    bus.BindHost(&host);
    bus.BindClient(101U, &c1);
    bus.BindClient(102U, &c2);
    bus.BindClient(103U, &c3);

    std::uint64_t now = 1000U;
    Check(host.HostLobby(0x9001U, "SquadAlpha", "HostOne", now).has_value(),
        "HostLobby succeeds");

    // 3 clients join; inject 1-bit corruption on client 1's first Hello (the
    // bus sends corrupted copy + valid copy) and verify clean rejection + join.
    Check(c1.JoinDirect("Bravo", 11U, now).has_value(), "c1 JoinDirect");
    Check(c2.JoinDirect("Charlie", 22U, now).has_value(), "c2 JoinDirect");
    Check(c3.JoinDirect("Delta", 33U, now).has_value(), "c3 JoinDirect");

    bus.CorruptNextToHostBit(1U);
    bus.Pump(now); // Client Hellos (+1 corrupted copy) -> Host
    bus.Pump(now); // Host Welcomes + LobbySnapshots -> Clients

    auto host_vm = host.ViewModel();
    Check(host_vm.connected_count == 4U, "all 4 players connected over bus");
    Check(host_vm.stats.packets_corrupted == 1U &&
              host_vm.stats.packets_rejected == 1U,
        "corrupted 1-bit packet incremented corrupted & rejected counters");
    Check(c1.ViewModel().state == MpSessionState::Lobby &&
              c2.ViewModel().state == MpSessionState::Lobby &&
              c3.ViewModel().state == MpSessionState::Lobby,
        "all 3 clients reached Lobby despite injected corruption");
    Check(!host_vm.can_start_match,
        "can_start_match is false before all players ready");

    // Ready sync with injected duplicate delivery on c1's SetReady.
    now += 100U;
    Check(host.SetReady(true, now).has_value(), "host ready");
    Check(c1.SetReady(true, now).has_value(), "c1 ready");
    Check(c2.SetReady(true, now).has_value(), "c2 ready");
    bus.DuplicateNextToHost(1U);
    bus.Pump(now);
    bus.Pump(now);

    host_vm = host.ViewModel();
    Check(!host_vm.can_start_match,
        "can_start_match stays false while c3 is still unready");
    Check(host_vm.stats.packets_duplicate_or_reordered == 1U,
        "duplicate SetReady packet rejected and counted");

    // c3 readies up -> can_start_match transitions true.
    now += 50U;
    Check(c3.SetReady(true, now).has_value(), "c3 ready");
    bus.Pump(now);
    bus.Pump(now);
    host_vm = host.ViewModel();
    Check(host_vm.can_start_match,
        "can_start_match transitions true once all 4 players are ready");

    // Host starts match -> all 4 transition to InMatch.
    now += 50U;
    Check(host.StartMatch(0xBEEF1234U, 60U, now).has_value(),
        "host StartMatch succeeds");
    bus.Pump(now);
    Check(host.ViewModel().state == MpSessionState::InMatch &&
              !host.ViewModel().can_start_match,
        "host enters InMatch and clears can_start_match");
    Check(c1.ViewModel().state == MpSessionState::InMatch &&
              c2.ViewModel().state == MpSessionState::InMatch &&
              c3.ViewModel().state == MpSessionState::InMatch &&
              c1.ViewModel().match_seed == 0xBEEF1234U,
        "all 3 clients enter InMatch with matching seed");

    // Lockstep InputTick exchange + out-of-order reversal fault injection:
    // c1 queues ticks 1 and 2, bus reverses delivery order (tick 2 arrives
    // first and succeeds, then late tick 1 is rejected as stale/reordered).
    now += 16U;
    Check(c1.SubmitInput(
                  MpLocalInputFrame{
                      .sim_tick = 1U, .action_bits = 1U, .move_x_q12 = 100},
                  now)
              .has_value(),
        "c1 submits sim_tick 1");
    Check(c1.SubmitInput(
                  MpLocalInputFrame{
                      .sim_tick = 2U, .action_bits = 2U, .move_x_q12 = 200},
                  now)
              .has_value(),
        "c1 submits sim_tick 2");
    bus.ReverseNextToHostPair();
    bus.Pump(now); // Reversed ticks arrive at host
    bus.Pump(now); // Relayed tick 2 arrives at c2 and c3

    const auto host_inputs = host.DrainReceivedInputs();
    Check(host_inputs.size() == 1U && host_inputs[0U].sim_tick == 2U,
        "host accepted newer sim_tick 2 and rejected out-of-order sim_tick 1");
    Check(host.ViewModel().stats.packets_duplicate_or_reordered == 2U,
        "out-of-order InputTick incremented duplicate/reordered counter");
    Check(c2.DrainReceivedInputs().size() == 1U &&
              c3.DrainReceivedInputs().size() == 1U &&
              c1.DrainReceivedInputs().empty(),
        "c2 and c3 received relayed sim_tick 2 without echoing to c1");

    // Dropped packet fault injection: drop c2's tick 1 on the bus; c2's tick 2
    // still arrives cleanly within the monotonic sequence window.
    now += 16U;
    Check(c2.SubmitInput(MpLocalInputFrame{.sim_tick = 1U}, now).has_value(),
        "c2 submits tick 1 (to be dropped by bus)");
    bus.DropNextToHost(1U);
    bus.Pump(now);
    Check(bus.bus_dropped_count() == 1U && host.DrainReceivedInputs().empty(),
        "simulated bus drop discarded packet cleanly");

    now += 16U;
    Check(c2.SubmitInput(MpLocalInputFrame{.sim_tick = 2U}, now).has_value(),
        "c2 submits tick 2 after dropped tick 1");
    bus.Pump(now);
    bus.Pump(now);
    const auto after_drop_inputs = host.DrainReceivedInputs();
    Check(after_drop_inputs.size() == 1U &&
              after_drop_inputs[0U].slot_index == 2U &&
              after_drop_inputs[0U].sim_tick == 2U,
        "subsequent packet after a dropped packet succeeds within window");
    (void)c1.DrainReceivedInputs();
    (void)c3.DrainReceivedInputs();

    // Silence c3 (simulated network partition) while c1 & c2 heartbeat ->
    // host evicts c3 on timeout and c3 detects host timeout locally.
    bus.SetClientSilenced(103U, true);
    for (int i = 0; i < 4; ++i)
    {
        now += 600U;
        bus.Pump(now);
        bus.Pump(now);
    }
    host_vm = host.ViewModel();
    Check(host_vm.stats.peers_timed_out == 1U &&
              host_vm.connected_count == 3U && !host_vm.slots[3U].occupied,
        "host evicted silent client c3 and updated ViewModel");
    Check(c1.ViewModel().connected_count == 3U &&
              c2.ViewModel().connected_count == 3U,
        "surviving clients reflect 3-player ViewModel");
    Check(c3.ViewModel().state == MpSessionState::Disconnected &&
              c3.ViewModel().last_disconnect_reason ==
                  MpDisconnectReason::HeartbeatTimeout,
        "partitioned c3 disconnected with HeartbeatTimeout");

    // Clean disconnect: c2 leaves lobby, then host shuts down.
    now += 100U;
    Check(c2.LeaveLobby(now).has_value(), "c2 LeaveLobby");
    bus.Pump(now);
    bus.Pump(now);
    Check(host.ViewModel().connected_count == 2U &&
              c1.ViewModel().connected_count == 2U,
        "c2 departure propagated to host and c1");

    now += 100U;
    Check(host.LeaveLobby(now).has_value(), "host LeaveLobby");
    bus.Pump(now);
    Check(!host.ViewModel().active && !c1.ViewModel().active &&
              c1.ViewModel().last_disconnect_reason ==
                  MpDisconnectReason::HostShutdown,
        "host shutdown cleanly disconnected c1");
    Check(host.ViewModel().stats.packets_sent > 0U &&
              host.ViewModel().stats.packets_received > 0U,
        "host stats recorded non-zero sent and received packets");
}

void TestReceivePrecedenceAndCleanSessionReentry()
{
    MpLobbyController ctrl;
    Check(ctrl.HostLobby(10U, "RoomOne", "HostOne", 500U).has_value(),
        "initial HostLobby succeeds");

    // 1. ClockRegression takes precedence over ProtocolError on malformed bytes.
    const std::array<std::byte, 4U> junk{};
    const auto clock_err = ctrl.ReceiveDatagram(101U, junk, 499U);
    Check(!clock_err && clock_err.error() == MpSessionError::ClockRegression,
        "ClockRegression takes precedence over ProtocolError on malformed bytes");
    Check(ctrl.ViewModel().stats.packets_corrupted == 0U &&
              ctrl.ViewModel().stats.packets_rejected == 1U,
        "ClockRegression is not misclassified as packets_corrupted");

    // 2. Disconnected state takes precedence over ProtocolError on malformed bytes.
    Check(ctrl.LeaveLobby(500U).has_value(), "LeaveLobby disconnects host");
    const auto disc_err = ctrl.ReceiveDatagram(101U, junk, 500U);
    Check(!disc_err && disc_err.error() == MpSessionError::InvalidState,
        "Disconnected state takes precedence over ProtocolError");
    Check(ctrl.ViewModel().stats.packets_corrupted == 0U &&
              ctrl.ViewModel().stats.packets_rejected == 2U,
        "Disconnected rejection is not misclassified as packets_corrupted");

    // 3. Re-entering JoinDirect clears prior stats and connection_target_.
    MpMenuState client_menu{};
    client_menu = StepMpMenu(client_menu, MpMenuInput{.down = true}).state;
    client_menu = StepMpMenu(client_menu, MpMenuInput{.primary = true}).state;
    client_menu = StepMpMenu(client_menu, MpMenuInput{.primary = true}).state;
    TypeText(client_menu, "127.0.0.1:9999");
    client_menu = StepMpMenu(client_menu, MpMenuInput{.primary = true}).state;
    client_menu = StepMpMenu(client_menu, MpMenuInput{.down = true}).state;
    const MpMenuStep connect_step =
        StepMpMenu(client_menu, MpMenuInput{.primary = true});
    Check(ctrl.ApplyMenuAction(connect_step.action, "PlayerA", 1U, 600U)
              .has_value(),
        "ApplyMenuAction Connect succeeds after prior session");
    Check(ctrl.connection_target() == "127.0.0.1:9999",
        "connection_target populated by Connect");
    Check(ctrl.ViewModel().stats == MpLobbyStats{},
        "re-entering session resets prior stats counters cleanly");

    Check(ctrl.JoinDirect("PlayerB", 2U, 700U).has_value(),
        "direct JoinDirect succeeds");
    Check(ctrl.connection_target().empty(),
        "JoinDirect clears stale connection_target_");
}
} // namespace

int main()
{
    TestMenuActionBridgeAndInvalidInputs();
    TestFourPlayerLifecycleOverFaultyPacketBus();
    TestReceivePrecedenceAndCleanSessionReentry();

    if (g_failures != 0)
    {
        std::cerr << "omega_mp_lobby_controller_tests: " << g_failures
                  << " failure(s)\n";
        return 1;
    }
    std::cout << "omega_mp_lobby_controller_tests: all checks passed\n";
    return 0;
}
