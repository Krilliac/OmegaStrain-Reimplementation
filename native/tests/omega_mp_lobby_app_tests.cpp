#include "omega_app.h"

#include "omega/multiplayer/mp_coop_events.h"
#include "omega/multiplayer/mp_lobby_controller.h"
#include "omega/multiplayer/mp_menu.h"
#include "omega/multiplayer_net/mp_session_runner.h"
#include "omega/runtime/config_service.h"
#include "omega/runtime/content_startup.h"
#include "omega/runtime/launch_options.h"
#include "omega/runtime/runtime_settings.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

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

    static void SetDiscoveryProbeTargets(
        OmegaApp& app, std::vector<multiplayer_net::MpIpv4Endpoint> targets)
    {
        if (app.telemetry_and_panel_state_ != nullptr)
            app.telemetry_and_panel_state_->mp_discovery_probe_targets = std::move(targets);
    }

    [[nodiscard]] static std::size_t LobbyDiscoveredServerCount(const OmegaApp& app) noexcept
    {
        if (!app.telemetry_and_panel_state_ || !app.telemetry_and_panel_state_->pc_mp_lobby)
            return 0U;
        return app.telemetry_and_panel_state_->pc_mp_lobby->discovered_servers.size();
    }

    [[nodiscard]] static std::string LobbyDiscoveredServerName(
        const OmegaApp& app, const std::size_t index)
    {
        if (!app.telemetry_and_panel_state_ || !app.telemetry_and_panel_state_->pc_mp_lobby)
            return {};
        const auto& rows = app.telemetry_and_panel_state_->pc_mp_lobby->discovered_servers;
        return index < rows.size() ? rows[index].name : std::string{};
    }

    [[nodiscard]] static bool HasNonSandboxTacticalRuntime(const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_ != nullptr &&
               app.diagnostic_scene_presentation_->tactical_runtime != nullptr;
    }

    [[nodiscard]] static bool NonSandboxMpActive(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app) &&
               app.diagnostic_scene_presentation_->tactical_runtime->mp_session != nullptr &&
               app.diagnostic_scene_presentation_->tactical_runtime->mp_session->IsRunning();
    }

    [[nodiscard]] static bool NonSandboxMpIsHost(const OmegaApp& app) noexcept
    {
        return NonSandboxMpActive(app) &&
               app.diagnostic_scene_presentation_->tactical_runtime->mp_is_host;
    }

    [[nodiscard]] static std::size_t NonSandboxMpRemotePeerCount(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->mp_remote_peer_count
                   : 0U;
    }

    [[nodiscard]] static std::uint64_t NonSandboxMpCoopEventsSent(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->mp_coop_events_sent
                   : 0U;
    }

    [[nodiscard]] static std::uint64_t NonSandboxMpCoopEventsReceived(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->mp_coop_events_received
                   : 0U;
    }

    [[nodiscard]] static runtime::RenderMeshHandle SandboxRemotePeerMeshHandle(
        const OmegaApp& app, const std::size_t peer_index) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr ||
            !app.diagnostic_scene_presentation_->sandbox.has_value())
        {
            return {};
        }
        const auto& handles =
            app.diagnostic_scene_presentation_->sandbox->mp_remote_peer_mesh_handles;
        return peer_index < handles.size() ? handles[peer_index] : runtime::RenderMeshHandle{};
    }

    [[nodiscard]] static runtime::RenderMeshHandle NonSandboxPlayerActorMesh(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return {};
        return app.diagnostic_scene_presentation_->tactical_runtime->iso_actor_mesh_handle;
    }

    [[nodiscard]] static bool MatchesNonSandboxPlayerActorMesh(
        const OmegaApp& app, const runtime::RenderMeshHandle handle) noexcept
    {
        if (!handle.valid() || !HasNonSandboxTacticalRuntime(app))
            return false;
        const auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (rt.iso_actor_mesh_handle == handle)
            return true;
        for (const auto& part : rt.iso_actor_gpu.parts)
        {
            if (part.mesh == handle)
                return true;
        }
        return false;
    }

    [[nodiscard]] static asset::Float3IR NonSandboxLocalPlayerPosition(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return {};
        return app.diagnostic_scene_presentation_->tactical_runtime->session.character.position;
    }

    [[nodiscard]] static std::optional<multiplayer::SandboxActorPoseFrame>
    SandboxRemotePeerInterpolatedPose(
        const OmegaApp& app, const std::size_t peer_index) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr ||
            !app.diagnostic_scene_presentation_->sandbox.has_value())
        {
            return std::nullopt;
        }
        const auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (peer_index >= sb.mp_remote_peer_count || !sb.mp_remote_peers[peer_index].has_pose)
            return std::nullopt;
        return sb.mp_remote_peers[peer_index].interpolated_pose;
    }

    [[nodiscard]] static std::optional<multiplayer::SandboxActorPoseFrame>
    NonSandboxRemotePeerInterpolatedPose(
        const OmegaApp& app, const std::size_t peer_index) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return std::nullopt;
        const auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (rt.mp_session == nullptr)
            return std::nullopt;
        const auto peers = rt.mp_session->RemotePeerSnapshots();
        if (peer_index >= peers.size() || !peers[peer_index].has_pose)
            return std::nullopt;
        return peers[peer_index].interpolated_pose;
    }

    [[nodiscard]] static bool SetNonSandboxAimForward(
        OmegaApp& app, const std::array<float, 3U>& aim_forward) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        app.diagnostic_scene_presentation_->tactical_runtime->aim_forward = aim_forward;
        return app.RefreshDiagnosticActorDrawList(std::nullopt).has_value();
    }

    static void RefreshEnhancedHudDirect(OmegaApp& app) noexcept
    {
        app.RefreshEnhancedTacticalHud();
    }

    [[nodiscard]] static std::optional<std::uint64_t> EnhancedHudStateHash(
        const OmegaApp& app) noexcept
    {
        if (!app.enhanced_hud_active() || app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->enhanced_hud == nullptr ||
            !app.telemetry_and_panel_state_->enhanced_hud->has_hash)
        {
            return std::nullopt;
        }
        return app.telemetry_and_panel_state_->enhanced_hud->last_state_hash;
    }

    [[nodiscard]] static std::span<const std::uint8_t> EnhancedHudPixels(
        const OmegaApp& app) noexcept
    {
        if (!app.enhanced_hud_active() || app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->enhanced_hud == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->enhanced_hud->pixels;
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

void WriteU16(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint16_t value)
{
    bytes[offset + 0U] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void WriteU32(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
{
    bytes[offset + 0U] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::byte>((value >> 24U) & 0xFFU);
}

void WriteF32(std::vector<std::byte>& bytes, const std::size_t offset, const float value)
{
    WriteU32(bytes, offset, std::bit_cast<std::uint32_t>(value));
}

void WriteText(
    std::vector<std::byte>& bytes, const std::size_t offset, const std::string_view text)
{
    for (std::size_t i = 0U; i < text.size(); ++i)
        bytes[offset + i] = static_cast<std::byte>(static_cast<unsigned char>(text[i]));
}

void AppendU32(std::vector<std::byte>& bytes, const std::uint32_t value)
{
    const std::size_t off = bytes.size();
    bytes.resize(off + 4U, std::byte{0U});
    WriteU32(bytes, off, value);
}

void AppendF32(std::vector<std::byte>& bytes, const float value)
{
    AppendU32(bytes, std::bit_cast<std::uint32_t>(value));
}

void AppendText(std::vector<std::byte>& bytes, const std::string_view text)
{
    for (const char ch : text)
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
}

[[nodiscard]] bool WriteFileBytes(
    const std::filesystem::path& path, const std::span<const std::byte> bytes)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec)
        return false;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    if (!bytes.empty())
    {
        out.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }
    return out.good();
}

[[nodiscard]] bool WriteFileText(const std::filesystem::path& path, const std::string_view text)
{
    return WriteFileBytes(path, std::as_bytes(std::span<const char>{text.data(), text.size()}));
}

struct HogMember
{
    std::string name;
    std::vector<std::byte> payload;
};

[[nodiscard]] std::vector<std::byte> MakeHog(
    const std::span<const HogMember> members, const std::size_t trailing_zero_bytes = 0U)
{
    const std::size_t names_offset = 0x14U + 4U * (members.size() + 1U);
    std::size_t names_end = names_offset;
    std::size_t payload_bytes = 0U;
    for (const HogMember& member : members)
    {
        names_end += member.name.size() + 1U;
        payload_bytes += member.payload.size();
    }
    const std::size_t data_offset = (names_end + 15U) & ~std::size_t{15U};
    std::vector<std::byte> bytes(data_offset, std::byte{0U});
    WriteU32(bytes, 0x00U, 0x4052673DU);
    WriteU32(bytes, 0x04U, static_cast<std::uint32_t>(members.size()));
    WriteU32(bytes, 0x08U, 0x14U);
    WriteU32(bytes, 0x0CU, static_cast<std::uint32_t>(names_offset));
    WriteU32(bytes, 0x10U, static_cast<std::uint32_t>(data_offset));

    std::size_t name_cursor = names_offset;
    std::uint32_t payload_cursor = 0U;
    for (std::size_t i = 0U; i < members.size(); ++i)
    {
        WriteU32(bytes, 0x14U + 4U * i, payload_cursor);
        for (const char ch : members[i].name)
            bytes[name_cursor++] = static_cast<std::byte>(static_cast<unsigned char>(ch));
        ++name_cursor;
        payload_cursor += static_cast<std::uint32_t>(members[i].payload.size());
    }
    WriteU32(bytes, 0x14U + 4U * members.size(), payload_cursor);
    bytes.reserve(data_offset + payload_bytes + trailing_zero_bytes);
    for (const HogMember& member : members)
        bytes.insert(bytes.end(), member.payload.begin(), member.payload.end());
    bytes.resize(bytes.size() + trailing_zero_bytes, std::byte{0U});
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeWalkableFloorCol(
    const float half_extent, const float floor_z)
{
    std::vector<std::byte> bytes(208U, std::byte{0U});
    bytes[0U] = std::byte{'C'};
    bytes[1U] = std::byte{'O'};
    bytes[2U] = std::byte{'L'};
    bytes[3U] = std::byte{5U};
    WriteU32(bytes, 8U, 48U);
    WriteU32(bytes, 12U, 1U);
    WriteU32(bytes, 16U, 48U);
    WriteU32(bytes, 20U, 2U);
    WriteU32(bytes, 24U, 96U);
    WriteU32(bytes, 28U, 4U);
    WriteU32(bytes, 32U, 128U);
    WriteU32(bytes, 36U, 192U);
    WriteU32(bytes, 40U, 2U);
    WriteU32(bytes, 44U, 208U);
    WriteF32(bytes, 48U, -half_extent);
    WriteF32(bytes, 52U, -half_extent);
    WriteF32(bytes, 56U, floor_z);
    WriteF32(bytes, 60U, 1.0F);
    WriteF32(bytes, 64U, half_extent);
    WriteF32(bytes, 68U, half_extent);
    WriteF32(bytes, 72U, floor_z);
    WriteF32(bytes, 76U, 1.0F);
    WriteU32(bytes, 80U, 2U);
    WriteU32(bytes, 84U, 192U);
    WriteU16(bytes, 100U, 0U);
    WriteU16(bytes, 102U, 1U);
    WriteU16(bytes, 104U, 2U);
    WriteU16(bytes, 116U, 0U);
    WriteU16(bytes, 118U, 2U);
    WriteU16(bytes, 120U, 3U);
    auto write_vtx = [&](const std::size_t off, const float x, const float y) {
        WriteF32(bytes, off, x);
        WriteF32(bytes, off + 4U, y);
        WriteF32(bytes, off + 8U, floor_z);
        WriteF32(bytes, off + 12U, 1.0F);
    };
    write_vtx(128U, -half_extent, -half_extent);
    write_vtx(144U, half_extent, -half_extent);
    write_vtx(160U, half_extent, half_extent);
    write_vtx(176U, -half_extent, half_extent);
    WriteU32(bytes, 192U, 0U);
    WriteU32(bytes, 196U, 1U);
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeCellVum(
    const std::string_view tex_name,
    const float min_x, const float max_x, const float min_y, const float max_y)
{
    constexpr std::string_view kUnusedName = "UNUSED.TGA";
    const std::size_t raw_names_bytes = (kUnusedName.size() + 1U) + (tex_name.size() + 1U);
    const std::uint32_t names_end =
        static_cast<std::uint32_t>(112U + ((raw_names_bytes + 3U) & ~std::size_t{3U}));
    const std::uint32_t first_material = names_end;
    const std::uint32_t second_material = names_end + 92U;
    const std::uint32_t materials_end = names_end + 184U;
    const std::uint32_t metadata_t = materials_end;
    const std::uint32_t metadata_q = materials_end + 16U;
    const std::uint32_t metadata_p = materials_end + 32U;
    const std::uint32_t metadata_end = materials_end + 48U;
    const std::uint32_t payload_a = (metadata_end + 15U) & ~std::uint32_t{15U};
    const std::uint32_t payload_b = payload_a + 16U;

    auto append_vif_code = [](std::vector<std::byte>& out, const std::uint8_t cmd,
                              const std::uint8_t num, const std::uint16_t immediate) {
        out.push_back(static_cast<std::byte>(immediate & 0xFFU));
        out.push_back(static_cast<std::byte>((immediate >> 8U) & 0xFFU));
        out.push_back(static_cast<std::byte>(num));
        out.push_back(static_cast<std::byte>(cmd));
    };
    auto append_u16 = [](std::vector<std::byte>& out, const std::uint16_t value) {
        out.push_back(static_cast<std::byte>(value & 0xFFU));
        out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
    };
    auto pad_to = [](std::vector<std::byte>& out, const std::size_t align) {
        while ((out.size() % align) != 0U)
            out.push_back(std::byte{0U});
    };

    std::vector<std::byte> final_payload;
    AppendU32(final_payload, 0x70000000U);
    AppendU32(final_payload, 0U);
    AppendU32(final_payload, 0U);
    AppendU32(final_payload, 0U);
    append_vif_code(final_payload, 0x6CU, 2U, 0U);
    AppendF32(final_payload, min_x);
    AppendF32(final_payload, min_y);
    AppendF32(final_payload, 0.0F);
    AppendF32(final_payload, 1.0F);
    AppendF32(final_payload, max_x);
    AppendF32(final_payload, max_y);
    AppendF32(final_payload, 1.0F);
    AppendF32(final_payload, 1.0F);

    constexpr std::uint8_t kVertexCount = 4U;
    const auto dx_u16 = static_cast<std::uint16_t>((max_x - min_x) * 256.0F);
    const auto dy_u16 = static_cast<std::uint16_t>((max_y - min_y) * 256.0F);
    append_vif_code(final_payload, 0x69U, kVertexCount, 0x4000U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, dx_u16);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, dy_u16);
    append_u16(final_payload, 0U);
    append_u16(final_payload, dx_u16);
    append_u16(final_payload, dy_u16);
    append_u16(final_payload, 0U);
    pad_to(final_payload, 4U);

    append_vif_code(final_payload, 0x6AU, kVertexCount, 0x4000U);
    for (std::uint8_t i = 0U; i < kVertexCount; ++i)
    {
        final_payload.push_back(std::byte{255U});
        final_payload.push_back(std::byte{255U});
        final_payload.push_back(std::byte{255U});
    }
    pad_to(final_payload, 4U);

    append_vif_code(final_payload, 0x65U, kVertexCount, 0x4000U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 4096U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 4096U);
    append_u16(final_payload, 4096U);
    append_u16(final_payload, 4096U);
    AppendU32(final_payload, 0x4C43534DU);
    pad_to(final_payload, 16U);
    final_payload.resize(final_payload.size() + 16U, std::byte{0U});

    const std::uint32_t primary_end =
        payload_b + static_cast<std::uint32_t>(final_payload.size());
    std::vector<std::byte> bytes(primary_end + 16U, std::byte{0U});
    WriteText(bytes, 0U, "VUMS");
    WriteU32(bytes, 4U, 2U);
    WriteU32(bytes, 12U, 3U);
    WriteU32(bytes, 16U, 1U);
    WriteU32(bytes, 20U, 2U);
    WriteU32(bytes, 24U, 2U);
    WriteU32(bytes, 28U, 1U);
    WriteU32(bytes, 80U, names_end);
    WriteU32(bytes, 84U, materials_end);
    WriteU32(bytes, 88U, primary_end);
    WriteU32(bytes, 92U, payload_a);
    WriteU32(bytes, 96U, payload_b);
    WriteText(bytes, 112U, kUnusedName);
    WriteText(bytes, 112U + kUnusedName.size() + 1U, tex_name);

    auto write_mtrl = [&](const std::size_t off, const std::uint32_t name_idx) {
        constexpr std::uint32_t kInactive = 0xFFFFFFFFU;
        WriteText(bytes, off, "MTRL");
        WriteU32(bytes, off + 56U, name_idx);
        WriteU32(bytes, off + 60U, kInactive);
        WriteU32(bytes, off + 64U, kInactive);
        WriteU32(bytes, off + 68U, kInactive);
        WriteU32(bytes, off + 72U, 2U);
        WriteU32(bytes, off + 76U, kInactive);
        WriteU32(bytes, off + 80U, kInactive);
        WriteU32(bytes, off + 84U, kInactive);
        WriteU32(bytes, off + 88U, 1U);
    };
    write_mtrl(first_material, 0U);
    write_mtrl(second_material, 1U);

    WriteU32(bytes, metadata_t + 8U, metadata_q);
    WriteU32(bytes, metadata_t + 12U, 1U);
    WriteU32(bytes, metadata_q + 4U, payload_a);
    WriteU32(bytes, payload_a + 4U, payload_b + 16U);
    WriteU32(bytes, metadata_q + 12U, primary_end - 16U);
    WriteU32(bytes, metadata_p, primary_end - 12U);
    WriteU32(bytes, metadata_p + 8U, primary_end - 8U);
    WriteU32(bytes, metadata_p + 12U, primary_end - 4U);
    std::copy(final_payload.begin(), final_payload.end(),
        bytes.begin() + static_cast<std::ptrdiff_t>(payload_b));
    std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(primary_end), bytes.end(),
        std::byte{0xA5U});
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeDirect24Tdx8x8(const std::uint8_t color_bias)
{
    constexpr std::uint16_t kWidth = 8U;
    constexpr std::uint16_t kHeight = 8U;
    constexpr std::uint32_t kDescriptorBytes = 128U;
    constexpr std::uint32_t kPrimaryBase = 0x20U;
    constexpr std::uint32_t kPrimaryStart = kPrimaryBase + kDescriptorBytes;
    constexpr std::uint32_t kPayloadBytes = kWidth * kHeight * 3U;
    constexpr std::uint32_t kStride = kPrimaryStart + kPayloadBytes;

    std::vector<std::byte> bytes(64U, std::byte{0U});
    WriteU16(bytes, 0x00U, 5U);
    WriteU16(bytes, 0x04U, kWidth);
    WriteU16(bytes, 0x06U, kHeight);
    WriteU16(bytes, 0x08U, 24U);
    WriteU16(bytes, 0x0AU, 0x01U);
    WriteU16(bytes, 0x0CU, 1U);
    WriteU16(bytes, 0x0EU, 1U);
    WriteU16(bytes, 0x22U, 1U);
    WriteU16(bytes, 0x24U, 1U);
    WriteU16(bytes, 0x34U, static_cast<std::uint16_t>(kDescriptorBytes));
    WriteU32(bytes, 0x38U, kStride);

    std::vector<std::byte> block(kStride, std::byte{0U});
    WriteU32(block, 0x00U, 0x20U);
    WriteU32(block, 0x18U, kPrimaryBase);
    WriteU32(block, 0x1CU, kPrimaryBase);
    constexpr std::size_t kObject = kPrimaryBase + 0x20U;
    WriteU32(block, kObject + 0x04U, 0x01U << 24U);
    WriteU32(block, kObject + 0x20U, kWidth);
    WriteU32(block, kObject + 0x24U, kHeight);
    WriteU32(block, kObject + 0x40U, kPayloadBytes / 4U);
    for (std::uint32_t y = 0U; y < kHeight; ++y)
    {
        for (std::uint32_t x = 0U; x < kWidth; ++x)
        {
            const std::size_t off = kPrimaryStart + (y * kWidth + x) * 3U;
            block[off + 0U] = static_cast<std::byte>(
                static_cast<std::uint8_t>((200U - x * 12U + color_bias) & 0xFFU));
            block[off + 1U] = static_cast<std::byte>(
                static_cast<std::uint8_t>((64U + y * 20U + color_bias) & 0xFFU));
            block[off + 2U] = static_cast<std::byte>(
                static_cast<std::uint8_t>((40U + (x + y) * 10U) & 0xFFU));
        }
    }
    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

[[nodiscard]] bool WriteMinimalTexturedLevelRoot(const std::filesystem::path& root)
{
    if (!WriteFileText(root / "SYSTEM.CNF",
            "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n") ||
        !WriteFileText(root / "SCUS_972.64", "synthetic boot placeholder"))
    {
        return false;
    }

    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        const std::string vum_name = (i == 0U) ? "C000.VUM" : "C001.VUM";
        AppendText(pop, vum_name);
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");
    AppendText(pop, "NPC:");
    AppendU32(pop, 0U);
    AppendText(pop, "WPN:");
    AppendU32(pop, 0U);
    AppendText(pop, "NOD:");
    AppendU32(pop, 0U);
    AppendText(pop, "GEN:");
    AppendU32(pop, 0U);
    AppendText(pop, "BOX:");
    AppendU32(pop, 1U);

    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(40.0F, 0.0F);
    const std::array<HogMember, 2U> cell0_members{{
        HogMember{.name = "C000.VUM", .payload = MakeCellVum("M000.TGA", -22.0F, -18.5F, -22.0F, -18.5F)},
        HogMember{.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> cell1_members{{
        HogMember{.name = "C001.VUM", .payload = MakeCellVum("M001.TGA", -18.0F, -14.5F, -22.0F, -18.5F)},
        HogMember{.name = "F001.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> data_members{{
        HogMember{.name = "C000.HOG", .payload = MakeHog(cell0_members, 11U)},
        HogMember{.name = "C001.HOG", .payload = MakeHog(cell1_members, 11U)},
    }};
    const std::array<HogMember, 2U> tex_members{{
        HogMember{.name = "M000.TDX", .payload = MakeDirect24Tdx8x8(0U)},
        HogMember{.name = "M001.TDX", .payload = MakeDirect24Tdx8x8(64U)},
    }};
    const std::filesystem::path level_dir = root / "GAMEDATA" / "MINSK";
    return WriteFileBytes(level_dir / "DATA.POP", pop) &&
           WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
           WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
           WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({}));
}

struct ScopedTempDir final
{
    std::filesystem::path path;
    ~ScopedTempDir() noexcept
    {
        if (!path.empty())
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    }
};

void TestNonSandboxServerBrowserDiscoveryAndCoopSync()
{
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    ScopedTempDir temp_dir{
        std::filesystem::temp_directory_path() /
        ("openomega_mp_lobby_discovery_w13_" + std::to_string(stamp))};
    Check(WriteMinimalTexturedLevelRoot(temp_dir.path),
        "synthetic non-sandbox textured level writes cleanly");

    // Start an external loopback host that answers OODISC01 discovery probes and runs a lobby.
    omega::multiplayer_net::MpSessionRunner host;
    const omega::multiplayer_net::MpSessionRunnerHostConfig host_cfg{
        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
        .session_id = 42U,
        .lobby_name = "LANCOOP",
        .host_player_name = "Alpha",
        .match_seed = 9U,
        .tick_rate_hz = 60U,
        .auto_start_when_ready = false,
        .min_players_to_auto_start = 2U,
    };
    Check(host.StartHost(host_cfg, 0U).has_value(),
        "external loopback host starts cleanly for server-browser discovery");
    const std::uint16_t host_port = host.bound_endpoint().port;
    Check(host_port != 0U, "external loopback host binds non-zero ephemeral UDP port");
    if (host_port == 0U)
        return;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = temp_dir.path;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(started.has_value() && config.has_value(),
        "non-sandbox content startup succeeds for co-op discovery test");
    if (!started || !config)
    {
        host.Stop(host.current_time_ms());
        return;
    }

    const omega::runtime::RuntimeSettings settings{};
    auto created = Access::CreateSandbox(std::move(*config), settings, std::move(*started),
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        /*sandbox_3d=*/false);
    Check(created.has_value(), "non-sandbox OmegaApp creates cleanly");
    if (!created)
    {
        host.Stop(host.current_time_ms());
        return;
    }

    auto app = std::move(*created);
    Check(!app.sandbox_3d_active() && app.textured_level_scene_active() &&
              Access::HasNonSandboxTacticalRuntime(app),
        "non-sandbox app adopts mounted textured level and tactical runtime");

    Access::SetDiscoveryProbeTargets(
        app, {omega::multiplayer_net::MpIpv4Endpoint::Loopback(host_port)});
    const auto gpu_before = Access::HostGpuSnapshot(app);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "non-sandbox app enters DiagnosticPlay cleanly");

    const auto tap = [&](const SDL_Scancode code, const SDL_Keymod mod = SDL_KMOD_NONE) {
        Check(PushKey(code, true, mod) && PushKey(code, false, mod), "coop key tap queues");
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        Check(app.Run(1).has_value(), "coop frame advances cleanly");
    };
    const auto tick_app = [&]() {
        Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{20});
        return app.Run(1).has_value();
    };

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // Open lobby via Shift+F2 -> Root row 2 (ServerList) -> row 1 (RefreshServerList).
        tap(SDL_SCANCODE_F2, SDL_KMOD_LSHIFT);
        Check(app.mp_lobby_open(), "Shift+F2 opens MP lobby in non-sandbox textured level");
        tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_DOWN);

        // Step host on a short-lived thread during the synchronous OODISC01 probe window.
        std::atomic<bool> responder_ready{false};
        std::atomic<bool> stop_responder{false};
        std::thread host_responder([&]() {
            responder_ready.store(true, std::memory_order_release);
            while (!stop_responder.load(std::memory_order_relaxed))
            {
                static_cast<void>(host.Step(0.01, {}));
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }
        });
        while (!responder_ready.load(std::memory_order_acquire))
            std::this_thread::yield();
        tap(SDL_SCANCODE_RETURN); // RefreshServerList
        stop_responder.store(true, std::memory_order_relaxed);
        host_responder.join();

        Check(Access::LobbyDiscoveredServerCount(app) == 1U &&
                  Access::LobbyDiscoveredServerName(app, 0U) == "LANCOOP" &&
                  Access::LobbyStatus(app) == "FOUND 1 SERVER(S)",
            "RefreshServerList discovers loopback LANCOOP host via OODISC01");

        // Move back up to Row 0 (JoinSelectedServer) and connect.
        tap(SDL_SCANCODE_UP);
        tap(SDL_SCANCODE_RETURN);
        Check(Access::LobbyRunnerRunning(app),
            "JoinSelectedServer connects live UDP client runner to discovered host");

        bool joined = false;
        for (int i = 0; i < 60 && !joined; ++i)
        {
            Check(host.Step(0.02, {}).has_value(), "host join step succeeds");
            Check(tick_app(), "client join tick succeeds");
            const auto client_vm = Access::LobbyViewModel(app);
            if (host.ViewModel().connected_count == 2U && client_vm.has_value() &&
                client_vm->state == omega::multiplayer::MpSessionState::Lobby)
            {
                joined = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
        }
        Check(joined, "client joins discovered host lobby over loopback UDP");

        // Both peers mark ready, then host starts match -> InMatch hands off to NonSandboxTacticalRuntime.
        tap(SDL_SCANCODE_R);
        Check(host.SetReady(true, host.current_time_ms()).has_value(),
            "host SetReady(true) succeeds");

        bool ready_to_start = false;
        for (int i = 0; i < 60 && !ready_to_start; ++i)
        {
            Check(host.Step(0.02, {}).has_value(), "host ready step succeeds");
            Check(tick_app(), "client ready tick succeeds");
            if (host.ViewModel().can_start_match)
            {
                ready_to_start = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
        }
        Check(ready_to_start, "both peers ready enables RequestStartMatch on host");

        Check(host.RequestStartMatch(host.current_time_ms()).has_value(),
            "host RequestStartMatch succeeds");
        bool handed_off = false;
        for (int i = 0; i < 60 && !handed_off; ++i)
        {
            Check(host.Step(0.02, {}).has_value(), "host match-start step succeeds");
            Check(tick_app(), "client match-start tick succeeds");
            if (!app.mp_lobby_open() && Access::NonSandboxMpActive(app) &&
                host.ViewModel().state == omega::multiplayer::MpSessionState::InMatch)
            {
                handed_off = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
        }
        Check(handed_off && !Access::NonSandboxMpIsHost(app) &&
                  Access::HostGpuSnapshot(app).textures.resident_slots ==
                      gpu_before.textures.resident_slots,
            "InMatch transfers live UDP runner into NonSandboxTacticalRuntime and releases lobby texture");

        // Fire weapon (F) and capture checkpoint (F6) in non-sandbox mode, and publish a host shot.
        tap(SDL_SCANCODE_F);
        tap(SDL_SCANCODE_F6);
        Check(host.QueueLocalCoopEvent(omega::multiplayer::CoopGameplayEvent{
                      .kind = omega::multiplayer::CoopEventKind::WeaponShot,
                      .weapon_item_id = 101U,
                      .vec_a = {1.0F, 2.0F, 0.0F},
                      .vec_b = {0.0F, 1.0F, 0.0F},
                  })
                  .has_value(),
            "host queues outbound OOCOOP01 WeaponShot event");

        bool host_saw_weapon_shot = false;
        bool host_saw_checkpoint = false;
        std::uint32_t host_pose_tick = 0U;
        for (int i = 0; i < 60; ++i)
        {
            const omega::multiplayer::SandboxActorPoseFrame host_pose{
                .peer_slot = 0U,
                .tick = ++host_pose_tick,
                .pos = {2.0F, 4.0F, 0.0F},
                .yaw_radians = 0.5F,
                .anim_phase = 0.25F,
                .hp = 100.0F,
                .flags = omega::multiplayer::kSandboxPoseFlagMoving,
                .objective_mask = 0U,
            };
            Check(host.Step(0.02, host_pose).has_value(), "host InMatch sync step succeeds");
            Check(tick_app(), "non-sandbox client InMatch sync tick succeeds");
            for (const auto& ev : host.DrainReceivedCoopEvents())
            {
                if (ev.kind == omega::multiplayer::CoopEventKind::WeaponShot)
                    host_saw_weapon_shot = true;
                else if (ev.kind == omega::multiplayer::CoopEventKind::CheckpointSynced)
                    host_saw_checkpoint = true;
            }
            if (host_saw_weapon_shot && host_saw_checkpoint &&
                host.Stats().pose_packets_received > 0U &&
                Access::NonSandboxMpRemotePeerCount(app) == 1U &&
                Access::NonSandboxMpCoopEventsReceived(app) > 0U)
            {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
        }
        Check(host.Stats().pose_packets_received > 0U &&
                  Access::NonSandboxMpRemotePeerCount(app) == 1U,
            "non-sandbox InMatch exchanges bidirectional OOPOSE01 poses over UDP");
        Check(Access::NonSandboxMpCoopEventsSent(app) >= 2U &&
                  host_saw_weapon_shot && host_saw_checkpoint &&
                  Access::NonSandboxMpCoopEventsReceived(app) > 0U,
            "non-sandbox InMatch exchanges bidirectional OOCOOP01 WeaponShot and CheckpointSynced events");

        host.Stop(host.current_time_ms());
    }

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::NonSandboxMpActive(app) && Access::HostMeshSnapshot(app).resident_slots == 0U,
        "non-sandbox teardown cleanly stops live UDP session and releases all meshes");
}

[[nodiscard]] std::size_t CountRadarAnnulusAlliedCyanPixels(
    const std::span<const std::uint8_t> rgba8_pixels,
    const float min_radius,
    const float max_radius) noexcept
{
    if (rgba8_pixels.size() < 640U * 448U * 4U)
        return 0U;
    constexpr float kRadarCx = 74.0F;
    constexpr float kRadarCy = 374.0F;
    std::size_t count = 0U;
    for (std::uint32_t y = 345U; y <= 403U; ++y)
    {
        for (std::uint32_t x = 45U; x <= 103U; ++x)
        {
            const float dist =
                std::hypot(static_cast<float>(x) - kRadarCx, static_cast<float>(y) - kRadarCy);
            if (dist < min_radius || dist > max_radius)
                continue;
            const std::size_t idx = (static_cast<std::size_t>(y) * 640U + x) * 4U;
            const std::uint8_t r = rgba8_pixels[idx + 0U];
            const std::uint8_t g = rgba8_pixels[idx + 1U];
            const std::uint8_t b = rgba8_pixels[idx + 2U];
            const std::uint8_t a = rgba8_pixels[idx + 3U];
            if (g >= 175U && b >= 215U && b > r && a >= 175U)
                ++count;
        }
    }
    return count;
}

[[nodiscard]] bool WriteSkinnedTexturedCoopLevelRoot(const std::filesystem::path& root)
{
    if (!WriteFileText(root / "SYSTEM.CNF",
            "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n") ||
        !WriteFileText(root / "SCUS_972.64", "synthetic boot placeholder"))
    {
        return false;
    }

    auto push_u8 = [](std::vector<std::byte>& b, const std::uint8_t v) {
        b.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& b, const std::uint16_t v) {
        push_u8(b, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(b, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };

    std::vector<std::byte> skm_chunk;
    auto push_vif = [&](const std::uint8_t cmd, const std::uint8_t num, const std::uint16_t imm) {
        AppendU32(skm_chunk, static_cast<std::uint32_t>(imm) |
                                 (static_cast<std::uint32_t>(num) << 16U) |
                                 (static_cast<std::uint32_t>(cmd) << 24U));
    };
    push_vif(0x6CU, 1U, 117U);
    AppendF32(skm_chunk, 0.0F);
    AppendF32(skm_chunk, 1.0F);
    AppendF32(skm_chunk, -1.0F);
    AppendF32(skm_chunk, 16.0F);
    push_vif(0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
    push_u16(skm_chunk, 0U);
    push_u16(skm_chunk, 4U);
    push_u16(skm_chunk, 140U);
    push_u16(skm_chunk, 0U);
    push_u16(skm_chunk, 4U);
    push_u16(skm_chunk, 4U);
    push_u16(skm_chunk, 1U);
    push_u16(skm_chunk, 3U);
    push_vif(0x05U, 0U, 1U);
    push_vif(0x6DU, 8U, 0x4004U);
    const std::array<std::array<std::int16_t, 3U>, 4U> pts{{
        {0, 0, 0},
        {256, 0, 0},
        {0, 0, 256},
        {256, 0, 256},
    }};
    for (const auto& p : pts)
    {
        push_u16(skm_chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
        push_u16(skm_chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
        push_u16(skm_chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
        push_u16(skm_chunk, 32768U);
        push_u16(skm_chunk, 32512U);
        push_u16(skm_chunk, 32768U);
        push_u16(skm_chunk, 33024U);
        push_u16(skm_chunk, 33280U);
    }
    push_vif(0x05U, 0U, 0U);
    push_vif(0x6EU, 1U, 80U);
    push_u8(skm_chunk, 0x80U);
    push_u8(skm_chunk, 0x81U);
    push_u8(skm_chunk, 0x02U);
    push_u8(skm_chunk, 0x03U);
    push_vif(0x14U, 0U, 0U);
    while ((skm_chunk.size() % 16U) != 0U || skm_chunk.size() < 64U)
        AppendU32(skm_chunk, 0U);

    std::vector<std::byte> skm_file;
    push_u8(skm_file, 1U);
    push_u8(skm_file, 3U);
    push_u8(skm_file, static_cast<std::uint8_t>(skm_chunk.size() / 16U));
    push_u8(skm_file, 4U);
    while ((skm_file.size() % 16U) != 0U)
        push_u8(skm_file, 0U);
    skm_file.insert(skm_file.end(), skm_chunk.begin(), skm_chunk.end());

    std::vector<std::byte> skel_file;
    AppendU32(skel_file, 21U);
    AppendU32(skel_file, 0U);
    AppendU32(skel_file, 0U);
    AppendU32(skel_file, 0U);
    for (std::uint32_t i = 0U; i < 21U; ++i)
    {
        push_u8(skel_file, i == 0U ? static_cast<std::uint8_t>(0xFFU)
                                   : static_cast<std::uint8_t>(i - 1U));
        push_u8(skel_file, static_cast<std::uint8_t>(i));
        push_u8(skel_file, 0U);
        push_u8(skel_file, 0U);
        AppendU32(skel_file, 0U);
        AppendF32(skel_file, i == 20U ? 0.35F : 0.0F);
        AppendF32(skel_file, i == 20U ? 0.25F : 0.0F);
        AppendF32(skel_file, i == 0U ? 0.0F : 0.1F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
    }

    const std::string skl_txt =
        "HERO_BON\r\nPRESET0\r\nHERO_BODY\r\nHUMANOID.SKEL\r\n"
        "HERO_BODY\r\nHERO_TEX\r\nHERO_BODY\r\nHERO_TEX\r\nHERO_BODY\r\nHERO_TEX\r\n";
    std::vector<std::byte> skl_file;
    for (const char ch : skl_txt)
        skl_file.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));

    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        const std::string vum_name = (i == 0U) ? "C000.VUM" : "C001.VUM";
        AppendText(pop, vum_name);
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");
    AppendText(pop, "SND:");
    AppendU32(pop, 0U);
    AppendText(pop, "INL:");
    AppendU32(pop, 0U);
    AppendText(pop, "NPC:");
    AppendU32(pop, 0U);
    AppendText(pop, "WPN:");
    AppendU32(pop, 0U);
    AppendText(pop, "PLR:");
    AppendU32(pop, 1U);
    {
        const std::size_t plr_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 7401U);
        AppendU32(pop, 1U);
        AppendU32(pop, 0U);
        AppendText(pop, "PLAYER_START");
        pop.push_back(std::byte{0U});
        while (((pop.size() - plr_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        constexpr std::array<float, 9U> kId3{
            1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        for (const float v : kId3)
            AppendF32(pop, v);
    }
    for (const std::string_view tag :
         {"SKY:", "PNT:", "DIR:", "ENV:", "NOD:", "CAM:", "NIS:", "INV:", "BUG:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }

    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(48.0F, 0.0F);
    const std::array<HogMember, 2U> cell0_members{{
        HogMember{.name = "C000.VUM",
                  .payload = MakeCellVum("M000.TGA", -22.0F, -18.5F, -22.0F, -18.5F)},
        HogMember{.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> cell1_members{{
        HogMember{.name = "C001.VUM",
                  .payload = MakeCellVum("M001.TGA", -18.0F, -14.5F, -22.0F, -18.5F)},
        HogMember{.name = "F001.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 4U> data_members{{
        HogMember{.name = "C000.HOG", .payload = MakeHog(cell0_members, 11U)},
        HogMember{.name = "C001.HOG", .payload = MakeHog(cell1_members, 11U)},
        HogMember{.name = "HERO.SKL", .payload = skl_file},
        HogMember{.name = "HERO_BODY.SKM", .payload = skm_file},
    }};
    const std::array<HogMember, 3U> tex_members{{
        HogMember{.name = "M000.TDX", .payload = MakeDirect24Tdx8x8(0U)},
        HogMember{.name = "M001.TDX", .payload = MakeDirect24Tdx8x8(64U)},
        HogMember{.name = "HERO_TEX.TDX", .payload = MakeDirect24Tdx8x8(96U)},
    }};
    const std::array<HogMember, 1U> shared_members{{
        HogMember{.name = "HUMANOID.SKEL", .payload = skel_file},
    }};
    const std::filesystem::path level_dir = root / "GAMEDATA" / "MINSK";
    const std::filesystem::path shared_dir = root / "GAMEDATA" / "SHARED";
    return WriteFileBytes(level_dir / "DATA.POP", pop) &&
           WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
           WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
           WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({})) &&
           WriteFileBytes(shared_dir / "COMMON.HOG", MakeHog(shared_members));
}

void TestTrackDCoopPeerSmoothDrawYawAndAlliedRadarBlips()
{
    omega::runtime::RuntimeSettings enhanced_settings{};
    enhanced_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    const auto stamp_base = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());

    // 1. --3d-sandbox (mounted level without .SKL/.SKM so procedural smooth-normal peer fallback is
    //    exercised while HasMountedGeometry() activates EnhancedTacticalHudView): live lobby UDP
    //    handoff -> smooth peer mesh draw with WorldOriginAndYaw + kind == 4U allied cyan radar blip!
    {
        ScopedTempDir sb_dir{
            std::filesystem::temp_directory_path() /
            ("openomega_mp_track_d_sandbox_" + std::to_string(stamp_base))};
        Check(WriteMinimalTexturedLevelRoot(sb_dir.path),
            "Track D mounted sandbox minimal level root writes cleanly");

        omega::runtime::LaunchOptions sb_opts{};
        sb_opts.data_root = sb_dir.path;
        sb_opts.level_code = "MINSK";
        auto sb_started = omega::runtime::StartContent(sb_opts);
        auto config = omega::runtime::ParseConfigText("");
        Check(sb_started.has_value() && config.has_value(),
            "Track D sandbox co-op mounted content and config start cleanly");
        if (sb_started && config)
        {
            auto created = Access::CreateSandbox(
                std::move(*config), enhanced_settings, std::move(*sb_started));
            Check(created.has_value(), "Track D sandbox Enhanced PC app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Access::SetNextRunElapsedOverride(app, enhanced_settings.frame.simulation_step);
                Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                          .has_value() &&
                          app.enhanced_hud_active(),
                    "Track D sandbox enters DiagnosticPlay with active EnhancedTacticalHud");

                const auto tap = [&](const SDL_Scancode code) {
                    Check(PushKey(code, true) && PushKey(code, false),
                        "Track D sandbox key tap queues");
                    Access::SetNextRunElapsedOverride(
                        app, enhanced_settings.frame.simulation_step);
                    Check(app.Run(1).has_value(), "Track D sandbox frame advances");
                };
                const auto tick_app = [&]() {
                    Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{20});
                    return app.Run(1).has_value();
                };

                {
                    const ScopedWindowFocusLossDisabled focus_guard;
                    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

                    Access::RefreshEnhancedHudDirect(app);
                    const auto hash_before = Access::EnhancedHudStateHash(app);
                    const std::size_t cyan_before = CountRadarAnnulusAlliedCyanPixels(
                        Access::EnhancedHudPixels(app), 10.0F, 19.8F);

                    Check(app.OpenMpLobby() && app.mp_lobby_open(),
                        "Track D sandbox OpenMpLobby opens");
                    tap(SDL_SCANCODE_RETURN);
                    tap(SDL_SCANCODE_DOWN);
                    tap(SDL_SCANCODE_DOWN);
                    tap(SDL_SCANCODE_RETURN); // StartHost

                    const std::uint16_t host_port = Access::LobbyBoundPort(app);
                    Check(host_port != 0U, "Track D sandbox lobby binds ephemeral UDP port");
                    if (host_port != 0U)
                    {
                        omega::multiplayer_net::MpSessionRunner client;
                        const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
                            .host_endpoint =
                                omega::multiplayer_net::MpIpv4Endpoint::Loopback(host_port),
                            .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
                            .player_name = "BravoPeer",
                            .client_nonce = 3201U,
                            .auto_ready = true,
                        };
                        Check(client.StartClient(client_cfg, 0U).has_value(),
                            "Track D sandbox external UDP client starts");

                        for (int i = 0; i < 60; ++i)
                        {
                            static_cast<void>(client.Step(0.02, {}));
                            static_cast<void>(tick_app());
                            const auto vm = Access::LobbyViewModel(app);
                            if (vm && vm->connected_count == 2U)
                                break;
                            std::this_thread::sleep_for(std::chrono::milliseconds{2});
                        }
                        tap(SDL_SCANCODE_R);
                        for (int i = 0; i < 60; ++i)
                        {
                            static_cast<void>(client.Step(0.02, {}));
                            static_cast<void>(tick_app());
                            const auto vm = Access::LobbyViewModel(app);
                            if (vm && vm->can_start_match)
                                break;
                            std::this_thread::sleep_for(std::chrono::milliseconds{2});
                        }
                        tap(SDL_SCANCODE_F5);
                        for (int i = 0; i < 60; ++i)
                        {
                            static_cast<void>(client.Step(0.02, {}));
                            static_cast<void>(tick_app());
                            const auto snap = app.sandbox_3d_snapshot();
                            if (!app.mp_lobby_open() && snap && snap->mp_session_active &&
                                client.ViewModel().state ==
                                    omega::multiplayer::MpSessionState::InMatch)
                            {
                                break;
                            }
                            std::this_thread::sleep_for(std::chrono::milliseconds{2});
                        }

                        const auto sb_snap = app.sandbox_3d_snapshot();
                        Check(sb_snap.has_value() && sb_snap->mp_session_active,
                            "Track D sandbox match starts cleanly");
                        const float peer_x =
                            (sb_snap ? sb_snap->player_state.position.x : 0.0F) + 9.0F;
                        const float peer_y =
                            (sb_snap ? sb_snap->player_state.position.y : 0.0F) + 12.0F;
                        constexpr float kPeerZ = 2.0F;
                        constexpr float kPeerYaw = -0.75F;

                        std::uint32_t peer_tick = 0U;
                        for (int i = 0; i < 60; ++i)
                        {
                            const omega::multiplayer::SandboxActorPoseFrame pose{
                                .peer_slot = 1U,
                                .tick = ++peer_tick,
                                .pos = {peer_x, peer_y, kPeerZ},
                                .yaw_radians = kPeerYaw,
                                .anim_phase = 0.30F,
                                .hp = 100.0F,
                                .flags = omega::multiplayer::kSandboxPoseFlagMoving,
                                .objective_mask = 0U,
                            };
                            static_cast<void>(client.Step(0.02, pose));
                            static_cast<void>(tick_app());
                            const auto peer_mesh = Access::SandboxRemotePeerMeshHandle(app, 0U);
                            const auto interp_pose =
                                Access::SandboxRemotePeerInterpolatedPose(app, 0U);
                            if (i >= 10 && peer_mesh.valid() && interp_pose.has_value() &&
                                std::fabs(interp_pose->pos[0U] - peer_x) < 0.05F &&
                                std::fabs(interp_pose->pos[1U] - peer_y) < 0.05F)
                            {
                                break;
                            }
                            std::this_thread::sleep_for(std::chrono::milliseconds{2});
                        }
                        // Run one final synchronized tick so draw list & Enhanced HUD reflect converged pose.
                        static_cast<void>(client.Step(0.02,
                            omega::multiplayer::SandboxActorPoseFrame{
                                .peer_slot = 1U,
                                .tick = ++peer_tick,
                                .pos = {peer_x, peer_y, kPeerZ},
                                .yaw_radians = kPeerYaw,
                                .anim_phase = 0.30F,
                                .hp = 100.0F,
                                .flags = omega::multiplayer::kSandboxPoseFlagMoving,
                                .objective_mask = 0U,
                            }));
                        static_cast<void>(tick_app());
                        Access::RefreshEnhancedHudDirect(app);

                        const auto peer_mesh = Access::SandboxRemotePeerMeshHandle(app, 0U);
                        constexpr float kPi = 3.14159265358979323846F;
                        const float expected_proc_yaw = kPeerYaw + kPi;
                        bool saw_sandbox_peer_draw = false;
                        for (const auto& cmd : Access::ActiveMeshDrawList(app).commands())
                        {
                            const float yaw_align =
                                std::cos(cmd.normal_yaw_radians) * std::cos(expected_proc_yaw) +
                                std::sin(cmd.normal_yaw_radians) * std::sin(expected_proc_yaw);
                            if (peer_mesh.valid() && cmd.mesh == peer_mesh &&
                                std::fabs(cmd.world_origin.x - peer_x) < 0.35F &&
                                std::fabs(cmd.world_origin.y - peer_y) < 0.35F &&
                                std::isfinite(cmd.normal_yaw_radians) && yaw_align > 0.995F)
                            {
                                saw_sandbox_peer_draw = true;
                                break;
                            }
                        }
                        const auto hash_after = Access::EnhancedHudStateHash(app);
                        const std::size_t cyan_after = CountRadarAnnulusAlliedCyanPixels(
                            Access::EnhancedHudPixels(app), 10.0F, 19.8F);

                        Check(peer_mesh.valid() && saw_sandbox_peer_draw,
                            "Track D --3d-sandbox submits smooth-shaded remote peer mesh with populated world_origin and normal_yaw_radians");
                        Check(hash_before.has_value() && hash_after.has_value() &&
                                  *hash_before != *hash_after && cyan_after > cyan_before + 10U,
                            "Track D --3d-sandbox renders kind == 4U allied cyan diamond blip on EnhancedTacticalHud radar");

                        client.Stop(client.current_time_ms());
                    }
                }
                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Track D --3d-sandbox co-op teardown releases all GPU meshes with zero leaks");
            }
        }
    }

    // 2. Non-sandbox mounted textured level with .SKEL/.SKL/.SKM actor bundle: live lobby discovery
    //    handoff -> smooth .SKM peer draw (WorldOriginAndYaw + allied cyan tint), fixed atan2(x, y)
    //    outbound yaw replication, and EnhancedTacticalHudView kind == 4U allied cyan radar blip!
    {
        const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        ScopedTempDir temp_dir{
            std::filesystem::temp_directory_path() /
            ("openomega_mp_track_d_nonsandbox_" + std::to_string(stamp))};
        Check(WriteSkinnedTexturedCoopLevelRoot(temp_dir.path),
            "Track D non-sandbox skinned textured level root writes cleanly");

        omega::multiplayer_net::MpSessionRunner host;
        const omega::multiplayer_net::MpSessionRunnerHostConfig host_cfg{
            .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
            .session_id = 3202U,
            .lobby_name = "W32ALLY",
            .host_player_name = "HostAlpha",
            .match_seed = 17U,
            .tick_rate_hz = 60U,
            .auto_start_when_ready = false,
            .min_players_to_auto_start = 2U,
        };
        Check(host.StartHost(host_cfg, 0U).has_value(),
            "Track D non-sandbox loopback host starts cleanly");
        const std::uint16_t host_port = host.bound_endpoint().port;
        Check(host_port != 0U, "Track D non-sandbox loopback host binds ephemeral port");
        if (host_port == 0U)
            return;

        omega::runtime::LaunchOptions opts{};
        opts.data_root = temp_dir.path;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto config = omega::runtime::ParseConfigText("");
        Check(started.has_value() && config.has_value(),
            "Track D non-sandbox content startup succeeds");
        if (!started || !config)
        {
            host.Stop(host.current_time_ms());
            return;
        }

        auto created = Access::CreateSandbox(
            std::move(*config),
            enhanced_settings,
            std::move(*started),
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            /*sandbox_3d=*/false);
        Check(created.has_value(), "Track D non-sandbox Enhanced PC app creates cleanly");
        if (!created)
        {
            host.Stop(host.current_time_ms());
            return;
        }

        auto app = std::move(*created);
        Access::SetDiscoveryProbeTargets(
            app, {omega::multiplayer_net::MpIpv4Endpoint::Loopback(host_port)});
        Access::SetNextRunElapsedOverride(app, enhanced_settings.frame.simulation_step);
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value() &&
                  app.enhanced_hud_active() &&
                  Access::NonSandboxPlayerActorMesh(app).valid(),
            "Track D non-sandbox enters DiagnosticPlay with Enhanced HUD and valid .SKM actor mesh");

        const auto tap = [&](const SDL_Scancode code, const SDL_Keymod mod = SDL_KMOD_NONE) {
            Check(PushKey(code, true, mod) && PushKey(code, false, mod),
                "Track D non-sandbox key tap queues");
            Access::SetNextRunElapsedOverride(app, enhanced_settings.frame.simulation_step);
            Check(app.Run(1).has_value(), "Track D non-sandbox frame advances");
        };
        const auto tick_app = [&]() {
            Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{20});
            return app.Run(1).has_value();
        };

        {
            const ScopedWindowFocusLossDisabled focus_guard;
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

            Access::RefreshEnhancedHudDirect(app);
            const auto hash_before = Access::EnhancedHudStateHash(app);
            const std::size_t cyan_before = CountRadarAnnulusAlliedCyanPixels(
                Access::EnhancedHudPixels(app), 10.0F, 19.8F);

            // Connect through live MP Lobby ServerList discovery -> Ready -> InMatch handoff.
            tap(SDL_SCANCODE_F2, SDL_KMOD_LSHIFT);
            tap(SDL_SCANCODE_DOWN);
            tap(SDL_SCANCODE_DOWN);
            tap(SDL_SCANCODE_RETURN);
            tap(SDL_SCANCODE_DOWN);

            std::atomic<bool> responder_ready{false};
            std::atomic<bool> stop_responder{false};
            std::thread host_responder([&]() {
                responder_ready.store(true, std::memory_order_release);
                while (!stop_responder.load(std::memory_order_relaxed))
                {
                    static_cast<void>(host.Step(0.01, {}));
                    std::this_thread::sleep_for(std::chrono::milliseconds{2});
                }
            });
            while (!responder_ready.load(std::memory_order_acquire))
                std::this_thread::yield();
            tap(SDL_SCANCODE_RETURN);
            stop_responder.store(true, std::memory_order_relaxed);
            host_responder.join();

            tap(SDL_SCANCODE_UP);
            tap(SDL_SCANCODE_RETURN); // JoinSelectedServer
            for (int i = 0; i < 60; ++i)
            {
                static_cast<void>(host.Step(0.02, {}));
                static_cast<void>(tick_app());
                const auto vm = Access::LobbyViewModel(app);
                if (host.ViewModel().connected_count == 2U && vm &&
                    vm->state == omega::multiplayer::MpSessionState::Lobby)
                {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }
            tap(SDL_SCANCODE_R);
            Check(host.SetReady(true, host.current_time_ms()).has_value(),
                "Track D non-sandbox host marks ready");
            for (int i = 0; i < 60; ++i)
            {
                static_cast<void>(host.Step(0.02, {}));
                static_cast<void>(tick_app());
                if (host.ViewModel().can_start_match)
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }
            Check(host.RequestStartMatch(host.current_time_ms()).has_value(),
                "Track D non-sandbox host starts match");
            for (int i = 0; i < 60; ++i)
            {
                static_cast<void>(host.Step(0.02, {}));
                static_cast<void>(tick_app());
                if (!app.mp_lobby_open() && Access::NonSandboxMpActive(app) &&
                    host.ViewModel().state == omega::multiplayer::MpSessionState::InMatch)
                {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }

            // Aim local player along +X (1, 0, 0) -> fixed atan2(aim[0], aim[1]) replicates +pi/2!
            Check(Access::SetNonSandboxAimForward(app, {1.0F, 0.0F, 0.0F}),
                "Track D non-sandbox sets local aim_forward to +X");

            // Host publishes peer pose 15.0m radially offset (+9.0, +12.0) from local player.
            const auto local_pos = Access::NonSandboxLocalPlayerPosition(app);
            const float peer_x = local_pos.x + 9.0F;
            const float peer_y = local_pos.y + 12.0F;
            constexpr float kPeerZ = 1.6F;
            constexpr float kPeerYaw = 0.62F;
            std::uint32_t host_tick = 0U;
            for (int i = 0; i < 60; ++i)
            {
                const omega::multiplayer::SandboxActorPoseFrame host_pose{
                    .peer_slot = 0U,
                    .tick = ++host_tick,
                    .pos = {peer_x, peer_y, kPeerZ},
                    .yaw_radians = kPeerYaw,
                    .anim_phase = 0.35F,
                    .hp = 100.0F,
                    .flags = omega::multiplayer::kSandboxPoseFlagMoving,
                    .objective_mask = 0U,
                };
                static_cast<void>(host.Step(0.02, host_pose));
                static_cast<void>(tick_app());
                const auto interp_pose = Access::NonSandboxRemotePeerInterpolatedPose(app, 0U);
                if (i >= 10 && Access::NonSandboxMpRemotePeerCount(app) == 1U &&
                    interp_pose.has_value() &&
                    std::fabs(interp_pose->pos[0U] - peer_x) < 0.05F &&
                    std::fabs(interp_pose->pos[1U] - peer_y) < 0.05F &&
                    !host.RemotePeerSnapshots().empty() &&
                    host.RemotePeerSnapshots()[0U].has_pose &&
                    std::fabs(host.RemotePeerSnapshots()[0U].latest_pose.yaw_radians -
                              1.5707963F) < 0.08F)
                {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }
            static_cast<void>(host.Step(0.02,
                omega::multiplayer::SandboxActorPoseFrame{
                    .peer_slot = 0U,
                    .tick = ++host_tick,
                    .pos = {peer_x, peer_y, kPeerZ},
                    .yaw_radians = kPeerYaw,
                    .anim_phase = 0.35F,
                    .hp = 100.0F,
                    .flags = omega::multiplayer::kSandboxPoseFlagMoving,
                    .objective_mask = 0U,
                }));
            static_cast<void>(tick_app());
            Access::RefreshEnhancedHudDirect(app);

            const auto host_peers = host.RemotePeerSnapshots();
            const bool outbound_yaw_ok =
                !host_peers.empty() && host_peers[0U].has_pose &&
                std::fabs(host_peers[0U].latest_pose.yaw_radians - 1.5707963F) < 0.08F;

            bool saw_nonsandbox_peer_draw = false;
            for (const auto& cmd : Access::ActiveMeshDrawList(app).commands())
            {
                if (Access::MatchesNonSandboxPlayerActorMesh(app, cmd.mesh) &&
                    std::fabs(cmd.world_origin.x - peer_x) < 0.35F &&
                    std::fabs(cmd.world_origin.y - peer_y) < 0.35F &&
                    std::fabs(cmd.normal_yaw_radians - kPeerYaw) < 0.08F &&
                    cmd.color.red == 156U && cmd.color.green == 238U && cmd.color.blue == 255U)
                {
                    saw_nonsandbox_peer_draw = true;
                    break;
                }
            }
            const auto hash_after = Access::EnhancedHudStateHash(app);
            const std::size_t cyan_after = CountRadarAnnulusAlliedCyanPixels(
                Access::EnhancedHudPixels(app), 10.0F, 19.8F);

            Check(outbound_yaw_ok,
                "Track D non-sandbox replicates fixed atan2(aim_forward[0], aim_forward[1]) (+pi/2 for +X aim)");
            Check(Access::NonSandboxMpRemotePeerCount(app) == 1U && saw_nonsandbox_peer_draw,
                "Track D non-sandbox draws remote co-op peer via smooth .SKM iso_actor_gpu with allied cyan tint and WorldOriginAndYaw");
            Check(hash_before.has_value() && hash_after.has_value() &&
                      *hash_before != *hash_after && cyan_after > cyan_before + 10U,
                "Track D non-sandbox renders kind == 4U allied cyan diamond blip on EnhancedTacticalHud radar");

            host.Stop(host.current_time_ms());
        }

        Access::ReleaseDiagnosticScene(app);
        Check(!Access::NonSandboxMpActive(app) &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "Track D non-sandbox co-op teardown stops UDP session and releases all GPU meshes with zero leaks");
    }
}
} // namespace

int main()
{
    TestRetailRequiredRejectsMpLobby();
    TestMpLobbyMenuErrorsAndToggle();
    TestMpLobbyLoopbackHostClientReadyStartAndHandoff();
    TestNonSandboxServerBrowserDiscoveryAndCoopSync();
    TestTrackDCoopPeerSmoothDrawYawAndAlliedRadarBlips();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " omega_mp_lobby_app_tests check(s) failed\n";
        return 1;
    }
    return 0;
}
