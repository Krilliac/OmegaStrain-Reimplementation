#include "omega_app.h"

#include "omega/multiplayer/mp_lobby_controller.h"
#include "omega/multiplayer/mp_menu.h"
#include "omega/multiplayer_net/mp_session_runner.h"
#include "omega/runtime/config_service.h"
#include "omega/runtime/content_startup.h"
#include "omega/runtime/runtime_settings.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace omega::app::detail
{
struct OmegaAppTestAccess final
{
    [[nodiscard]] static std::expected<OmegaApp, std::string> CreateSandbox(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content,
        const runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        const bool sandbox_3d = true)
    {
        return OmegaApp::CreateWithTextureConfig(std::move(config), settings,
            std::move(content), nullptr, false, {}, std::nullopt,
            presentation_mode, false, std::nullopt, sandbox_3d, std::nullopt, std::nullopt,
            std::nullopt, std::nullopt, std::nullopt);
    }

    [[nodiscard]] static GpuHostSnapshot HostGpuSnapshot(const OmegaApp& app) noexcept
    {
        return app.host_ ? app.host_->Snapshot() : GpuHostSnapshot{};
    }

    [[nodiscard]] static runtime::RenderMeshPoolSnapshot HostMeshSnapshot(
        const OmegaApp& app) noexcept
    {
        return app.host_ ? app.host_->MeshSnapshot() : runtime::RenderMeshPoolSnapshot{};
    }

    [[nodiscard]] static const runtime::RenderMeshDrawList& ActiveMeshDrawList(
        const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndMeshDrawList();
    }

    static void SetNextRunElapsedOverride(
        OmegaApp& app, const std::chrono::nanoseconds elapsed) noexcept
    {
        app.next_run_elapsed_override_for_testing_ = elapsed;
    }

    static void ReleaseDiagnosticScene(OmegaApp& app) noexcept
    {
        app.ReleaseDiagnosticScenePresentation();
    }

    [[nodiscard]] static std::string LobbyStatus(const OmegaApp& app)
    {
        if (!app.telemetry_and_panel_state_ || !app.telemetry_and_panel_state_->pc_mp_lobby)
            return {};
        return app.telemetry_and_panel_state_->pc_mp_lobby->status;
    }

    [[nodiscard]] static std::span<const std::byte> LobbyPixels(const OmegaApp& app) noexcept
    {
        if (!app.telemetry_and_panel_state_ || !app.telemetry_and_panel_state_->pc_mp_lobby)
            return {};
        return app.telemetry_and_panel_state_->pc_mp_lobby->pixels;
    }

    [[nodiscard]] static bool LobbyRunnerRunning(const OmegaApp& app) noexcept
    {
        if (!app.telemetry_and_panel_state_ || !app.telemetry_and_panel_state_->pc_mp_lobby ||
            !app.telemetry_and_panel_state_->pc_mp_lobby->runner)
        {
            return false;
        }
        return app.telemetry_and_panel_state_->pc_mp_lobby->runner->IsRunning();
    }

    [[nodiscard]] static std::uint16_t LobbyBoundPort(const OmegaApp& app) noexcept
    {
        if (!app.telemetry_and_panel_state_ || !app.telemetry_and_panel_state_->pc_mp_lobby)
            return 0U;
        return app.telemetry_and_panel_state_->pc_mp_lobby->bound_port;
    }

    [[nodiscard]] static std::optional<multiplayer::MpLobbyViewModel> LobbyViewModel(
        const OmegaApp& app) noexcept
    {
        if (!LobbyRunnerRunning(app))
            return std::nullopt;
        return app.telemetry_and_panel_state_->pc_mp_lobby->runner->ViewModel();
    }
};
} // namespace omega::app::detail

namespace
{
using Access = omega::app::detail::OmegaAppTestAccess;

int g_failures = 0;

void Check(const bool condition, const std::string_view label)
{
    if (!condition)
    {
        ++g_failures;
        std::cerr << "FAILED: " << label << '\n';
    }
}

[[nodiscard]] bool PushKey(const SDL_Scancode scancode, const bool down,
    const SDL_Keymod mod = SDL_KMOD_NONE) noexcept
{
    SDL_Event event{};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.scancode = scancode;
    event.key.mod = mod;
    event.key.down = down;
    event.key.repeat = false;
    return SDL_PushEvent(&event);
}

class ScopedWindowFocusLossDisabled final
{
public:
    ScopedWindowFocusLossDisabled() noexcept
        : prior_(SDL_EventEnabled(SDL_EVENT_WINDOW_FOCUS_LOST))
    {
        SDL_SetEventEnabled(SDL_EVENT_WINDOW_FOCUS_LOST, false);
    }
    ScopedWindowFocusLossDisabled(const ScopedWindowFocusLossDisabled&) = delete;
    ScopedWindowFocusLossDisabled& operator=(const ScopedWindowFocusLossDisabled&) = delete;
    ~ScopedWindowFocusLossDisabled() noexcept
    {
        SDL_SetEventEnabled(SDL_EVENT_WINDOW_FOCUS_LOST, prior_);
    }

private:
    bool prior_ = true;
};

void TestRetailRequiredRejectsMpLobby()
{
    const omega::runtime::RuntimeSettings settings{};
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "RetailRequired lobby test config parses");
    if (!config)
        return;

    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{},
        omega::runtime::FrontEndPresentationMode::RetailRequired,
        /*sandbox_3d=*/false);
    Check(created.has_value(), "RetailRequired OmegaApp creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto gpu_before = Access::HostGpuSnapshot(app);
    Check(!app.mp_lobby_open() && !app.OpenMpLobby() && !app.mp_lobby_open() &&
              Access::HostGpuSnapshot(app).textures.resident_slots ==
                  gpu_before.textures.resident_slots,
        "RetailRequired fails closed on OpenMpLobby with zero GPU allocations");
    Access::ReleaseDiagnosticScene(app);
}

void TestMpLobbyMenuErrorsAndToggle()
{
    omega::runtime::RuntimeSettings settings{};
    settings.accessibility.high_contrast_hud = true;
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "lobby menu test config parses");
    if (!config)
        return;

    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{});
    Check(created.has_value(), "sandbox app boots for MP lobby menu test");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto gpu_before = Access::HostGpuSnapshot(app);
    Check(!app.mp_lobby_open(), "MP lobby starts closed with zero startup GPU overhead");

    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "sandbox enters DiagnosticPlay cleanly");

    const auto tap = [&](const SDL_Scancode code, const SDL_Keymod mod = SDL_KMOD_NONE) {
        Check(PushKey(code, true, mod) && PushKey(code, false, mod), "lobby key tap queues");
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        Check(app.Run(1).has_value(), "lobby frame advances cleanly");
    };

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // Shift+F2 opens lobby modal, uploads exactly 1 texture, suppresses 3D scene,
        // and respects high_contrast_hud (opaque black background at pixel 0).
        tap(SDL_SCANCODE_F2, SDL_KMOD_LSHIFT);
        const auto pixels = Access::LobbyPixels(app);
        Check(app.mp_lobby_open() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots ==
                      gpu_before.textures.resident_slots + 1U &&
                  Access::ActiveMeshDrawList(app).commands().empty() &&
                  pixels.size() >= 4U && pixels[0U] == std::byte{0U} &&
                  pixels[1U] == std::byte{0U} && pixels[2U] == std::byte{0U} &&
                  pixels[3U] == std::byte{255U},
            "Shift+F2 opens high-contrast MP lobby, allocates 1 texture, and suppresses 3D draws");

        // Navigate Root -> ServerList (row 2) -> RefreshServerList (row 1) -> fail closed.
        tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_RETURN);
        Check(Access::LobbyStatus(app) == "NO LAN SERVERS FOUND" &&
                  !Access::LobbyRunnerRunning(app),
            "ServerList RefreshServerList fails closed with NO LAN SERVERS FOUND");

        // Back to Root -> DirectConnect (row 1) -> edit invalid target -> Connect -> fail closed.
        tap(SDL_SCANCODE_ESCAPE);
        tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_RETURN); // enter edit on row 0
        tap(SDL_SCANCODE_B);
        tap(SDL_SCANCODE_A);
        tap(SDL_SCANCODE_D);
        tap(SDL_SCANCODE_RETURN); // exit edit
        tap(SDL_SCANCODE_DOWN);   // select Connect (row 1)
        tap(SDL_SCANCODE_RETURN); // emit Connect with "bad"
        Check(Access::LobbyStatus(app) == "INVALID TARGET (USE HOST:PORT)" &&
                  !Access::LobbyRunnerRunning(app),
            "DirectConnect rejects malformed target fail-closed without starting runner");

        // Shift+F2 closes lobby modal and releases its single GPU texture.
        tap(SDL_SCANCODE_F2, SDL_KMOD_LSHIFT);
        Check(!app.mp_lobby_open() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots ==
                      gpu_before.textures.resident_slots,
            "Shift+F2 closes MP lobby and releases panel texture with zero leaks");
    }

    Access::ReleaseDiagnosticScene(app);
}

void TestMpLobbyLoopbackHostClientReadyStartAndHandoff()
{
    const omega::runtime::RuntimeSettings settings{};
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "loopback lobby test config parses");
    if (!config)
        return;

    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{});
    Check(created.has_value(), "sandbox app boots for loopback UDP lobby test");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto gpu_before = Access::HostGpuSnapshot(app);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "sandbox enters DiagnosticPlay for loopback lobby");

    const auto tap = [&](const SDL_Scancode code, const SDL_Keymod mod = SDL_KMOD_NONE) {
        Check(PushKey(code, true, mod) && PushKey(code, false, mod), "loopback key tap queues");
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        Check(app.Run(1).has_value(), "loopback frame advances cleanly");
    };

    const auto tick_app = [&]() {
        Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{20});
        return app.Run(1).has_value();
    };

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        Check(app.OpenMpLobby() && app.mp_lobby_open(), "OpenMpLobby opens lobby cleanly");

        // Root row 0 (HostGame) -> row 2 (StartHost) -> binds ephemeral loopback UDP port.
        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_RETURN);

        const std::uint16_t host_port = Access::LobbyBoundPort(app);
        Check(Access::LobbyRunnerRunning(app) && host_port != 0U,
            "HostGame StartHost starts live loopback UDP MpSessionRunner on ephemeral port");
        if (host_port == 0U)
        {
            app.CloseMpLobby(true);
            Access::ReleaseDiagnosticScene(app);
            return;
        }

        // External client connects over real loopback UDP with manual ready control.
        omega::multiplayer_net::MpSessionRunner client;
        const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
            .host_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(host_port),
            .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
            .player_name = "Bravo",
            .client_nonce = 77U,
            .auto_ready = false,
        };
        Check(client.StartClient(client_cfg, 0U).has_value(),
            "external loopback client starts cleanly");

        bool joined = false;
        for (int i = 0; i < 60 && !joined; ++i)
        {
            Check(client.Step(0.02, {}).has_value(), "client join step succeeds");
            Check(tick_app(), "host lobby join frame succeeds");
            const auto host_vm = Access::LobbyViewModel(app);
            const auto client_vm = client.ViewModel();
            if (host_vm && host_vm->connected_count == 2U &&
                client_vm.state == omega::multiplayer::MpSessionState::Lobby)
            {
                joined = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
        }
        const auto vm_joined = Access::LobbyViewModel(app);
        Check(joined && vm_joined.has_value() && !vm_joined->can_start_match,
            "client joins host lobby over loopback UDP and can_start_match stays false until ready");

        // Toggle Ready on host (R key) and client (SetReady) -> can_start_match becomes true.
        tap(SDL_SCANCODE_R);
        Check(client.SetReady(true, client.current_time_ms()).has_value(),
            "client SetReady(true) succeeds");

        bool ready_to_start = false;
        for (int i = 0; i < 60 && !ready_to_start; ++i)
        {
            Check(client.Step(0.02, {}).has_value(), "client ready step succeeds");
            Check(tick_app(), "host ready frame succeeds");
            const auto host_vm = Access::LobbyViewModel(app);
            if (host_vm && host_vm->can_start_match)
            {
                ready_to_start = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
        }
        Check(ready_to_start,
            "both host and client marking ready enables can_start_match in live lobby");

        // Host presses F5 (StartMatch) -> transitions to InMatch, hands runner to sandbox,
        // closes lobby modal cleanly without stopping the live session.
        tap(SDL_SCANCODE_F5);
        bool in_match = false;
        for (int i = 0; i < 60 && !in_match; ++i)
        {
            Check(client.Step(0.02, {}).has_value(), "client start step succeeds");
            Check(tick_app(), "host start frame succeeds");
            const auto snap = app.sandbox_3d_snapshot();
            if (!app.mp_lobby_open() && snap.has_value() && snap->mp_session_active &&
                client.ViewModel().state == omega::multiplayer::MpSessionState::InMatch)
            {
                in_match = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
        }
        const auto snap_in_match = app.sandbox_3d_snapshot();
        Check(in_match && !app.mp_lobby_open() && snap_in_match.has_value() &&
                  snap_in_match->mp_session_active && snap_in_match->mp_is_host &&
                  snap_in_match->mp_bound_port == host_port &&
                  Access::HostGpuSnapshot(app).textures.resident_slots ==
                      gpu_before.textures.resident_slots,
            "RequestStartMatch transitions both peers to InMatch, hands runner to sandbox, and releases lobby texture");

        client.Stop(client.current_time_ms());
    }

    Access::ReleaseDiagnosticScene(app);
    Check(!app.mp_lobby_open() && Access::HostMeshSnapshot(app).resident_slots == 0U,
        "teardown cleanly stops transferred session and releases all meshes");
}
} // namespace

int main()
{
    TestRetailRequiredRejectsMpLobby();
    TestMpLobbyMenuErrorsAndToggle();
    TestMpLobbyLoopbackHostClientReadyStartAndHandoff();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " omega_mp_lobby_app_tests check(s) failed\n";
        return 1;
    }
    return 0;
}
