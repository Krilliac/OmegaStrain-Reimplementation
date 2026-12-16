#include "front_end.h"
#include "omega_app.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/level_ir.h"
#include "omega/content/game_data_service.h"
#include "omega/content/level_texture_store.h"
#include "omega/runtime/config_service.h"
#include "omega/runtime/content_startup.h"
#include "omega/runtime/cooked_sandbox_loader.h"
#include "omega/runtime/launch_options.h"
#include "omega/runtime/render_frame_packet.h"
#include "omega/runtime/runtime_settings.h"

#include <SDL3/SDL.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::app::detail
{
struct OmegaAppTestAccess final
{
    [[nodiscard]] static std::expected<OmegaApp, std::string> CreateSandbox(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content, const bool debug_device,
        const runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        const bool canonical_level_view = false,
        const std::optional<runtime::RenderMeshPoolConfig> mesh_config = std::nullopt,
        std::optional<runtime::CookedSandboxScene> cooked_scene = std::nullopt)
    {
        return OmegaApp::CreateWithTextureConfig(std::move(config), settings,
            std::move(content), nullptr, debug_device, {}, std::nullopt,
            presentation_mode, canonical_level_view, mesh_config, true,
            std::move(cooked_scene));
    }

    [[nodiscard]] static runtime::RenderMeshPoolSnapshot HostMeshSnapshot(
        const OmegaApp& app) noexcept
    {
        return app.host_ ? app.host_->MeshSnapshot()
                         : runtime::RenderMeshPoolSnapshot{};
    }

    [[nodiscard]] static GpuHostSnapshot HostGpuSnapshot(
        const OmegaApp& app) noexcept
    {
        return app.host_ ? app.host_->Snapshot() : GpuHostSnapshot{};
    }

    [[nodiscard]] static runtime::RenderMeshDrawList ActiveMeshDrawList(
        const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndMeshDrawList();
    }

    static void SetFrontEndMode(OmegaApp& app, const FrontEndMode mode) noexcept
    {
        app.front_end_state_.mode = mode;
    }

    static void SetNextRunElapsedOverride(
        OmegaApp& app, const std::chrono::nanoseconds elapsed) noexcept
    {
        app.next_run_elapsed_override_for_testing_ = elapsed;
    }

    [[nodiscard]] static std::expected<void, std::string> AdoptLevelContent(
        OmegaApp& app, std::unique_ptr<runtime::ContentStartupState> content)
    {
        return app.AdoptLevelContent(std::move(content));
    }

    [[nodiscard]] static std::expected<
        std::vector<runtime::RenderClearColorRgba8>, std::string>
    CaptureCurrentFrame(OmegaApp& app)
    {
        if (!app.host_)
            return std::unexpected(std::string{"GPU host is unavailable"});
        const runtime::RenderFramePacket packet{
            .rendered_frame_index = 0U,
            .completed_simulation_steps = 0U,
            .simulated_time = std::chrono::nanoseconds::zero(),
            .alive_entities = 1U,
            .clear_color = runtime::kDefaultRenderClearColor,
            .draw_list = app.CurrentFrontEndDrawList(),
            .mesh_draw_list = app.CurrentFrontEndMeshDrawList(),
        };
        return app.host_->CaptureFrameRgba8(packet);
    }

    static void ReleaseDiagnosticScene(OmegaApp& app) noexcept
    {
        app.ReleaseDiagnosticScenePresentation();
    }

    [[nodiscard]] static std::optional<runtime::RenderMeshHandle>
    FirstResidentMeshHandle(const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            app.diagnostic_scene_presentation_->mesh_count == 0U)
            return std::nullopt;
        return app.diagnostic_scene_presentation_->mesh_handles[0U];
    }

    [[nodiscard]] static std::vector<runtime::LogRecord> LogSnapshot(
        const OmegaApp& app)
    {
        return app.ring_sink_ ? app.ring_sink_->Snapshot()
                              : std::vector<runtime::LogRecord>{};
    }

    [[nodiscard]] static std::uint64_t LogDroppedCount(
        const OmegaApp& app) noexcept
    {
        return app.log_ ? app.log_->dropped_count() : 0U;
    }

    [[nodiscard]] static std::optional<asset::Matrix4x4IR> ActiveCameraWorldToView(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_)
            return std::nullopt;
        return app.diagnostic_scene_presentation_->camera.world_to_view;
    }

    [[nodiscard]] static runtime::ContentStartupStage ContentStage(
        const OmegaApp& app) noexcept
    {
        return app.content_stage_;
    }
};
} // namespace omega::app::detail

namespace
{
int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

void WriteFixtureU16(std::vector<std::byte>& bytes, const std::size_t offset,
    const std::uint16_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void WriteFixtureU32(std::vector<std::byte>& bytes, const std::size_t offset,
    const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
    {
        bytes[offset + shift / 8U] =
            static_cast<std::byte>((value >> shift) & 0xFFU);
    }
}

[[nodiscard]] std::vector<std::byte> MakeFixtureDirectTdx(
    const std::uint16_t bits_per_pixel, const std::uint16_t header_format,
    const std::uint32_t transfer_code, const std::uint32_t bytes_per_pixel)
{
    constexpr std::uint16_t width = 16U;
    constexpr std::uint16_t height = 16U;
    constexpr std::uint32_t descriptor_bytes = 128U;
    constexpr std::uint32_t primary_base = 0x20U;
    constexpr std::uint32_t primary_start = primary_base + descriptor_bytes;
    const std::uint32_t payload_bytes = width * height * bytes_per_pixel;
    const std::uint32_t stride = primary_start + payload_bytes;

    std::vector<std::byte> bytes(64U, std::byte{0});
    WriteFixtureU16(bytes, 0x00U, 5U);
    WriteFixtureU16(bytes, 0x02U, 0U);
    WriteFixtureU16(bytes, 0x04U, width);
    WriteFixtureU16(bytes, 0x06U, height);
    WriteFixtureU16(bytes, 0x08U, bits_per_pixel);
    WriteFixtureU16(bytes, 0x0AU, header_format);
    WriteFixtureU16(bytes, 0x0CU, 1U);
    WriteFixtureU16(bytes, 0x0EU,
        static_cast<std::uint16_t>(payload_bytes / 256U));
    WriteFixtureU16(bytes, 0x22U, 1U);
    WriteFixtureU16(bytes, 0x24U, 1U);
    WriteFixtureU16(bytes, 0x26U, 0U);
    WriteFixtureU16(bytes, 0x34U, descriptor_bytes);
    WriteFixtureU16(bytes, 0x36U, 0U);
    WriteFixtureU32(bytes, 0x38U, stride);

    std::vector<std::byte> block(stride, std::byte{0});
    WriteFixtureU32(block, 0x18U, primary_base);
    WriteFixtureU32(block, 0x1CU, primary_base);
    WriteFixtureU32(block, 0x00U, 0x20U);
    constexpr std::size_t object = primary_base + 0x20U;
    WriteFixtureU32(block, object + 0x04U, transfer_code << 24U);
    WriteFixtureU32(block, object + 0x20U, width);
    WriteFixtureU32(block, object + 0x24U, height);
    WriteFixtureU32(block, object + 0x40U, payload_bytes / 4U);
    WriteFixtureU32(block, object + 0x54U, 0U);
    for (std::uint32_t index = 0U; index < payload_bytes; ++index)
    {
        block[primary_start + index] =
            static_cast<std::byte>(static_cast<std::uint8_t>(0x31U + index));
    }
    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeFixtureHog(
    const std::string_view member_name, const std::span<const std::byte> payload)
{
    constexpr std::size_t names_offset = 0x1CU;
    const std::size_t names_end = names_offset + member_name.size() + 1U;
    const std::size_t data_offset = (names_end + 15U) & ~std::size_t{15U};
    std::vector<std::byte> bytes(data_offset, std::byte{0});
    WriteFixtureU32(bytes, 0x00U, 0x4052673DU);
    WriteFixtureU32(bytes, 0x04U, 1U);
    WriteFixtureU32(bytes, 0x08U, 0x14U);
    WriteFixtureU32(bytes, 0x0CU, static_cast<std::uint32_t>(names_offset));
    WriteFixtureU32(bytes, 0x10U, static_cast<std::uint32_t>(data_offset));
    WriteFixtureU32(bytes, 0x14U, 0U);
    WriteFixtureU32(bytes, 0x18U, static_cast<std::uint32_t>(payload.size()));
    for (std::size_t index = 0U; index < member_name.size(); ++index)
        bytes[names_offset + index] = static_cast<std::byte>(member_name[index]);
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
}

[[nodiscard]] bool WriteFixtureBytes(
    const std::filesystem::path& path, const std::span<const std::byte> bytes)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;
    if (!bytes.empty())
    {
        output.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }
    return output.good();
}

[[nodiscard]] bool WriteFixtureText(
    const std::filesystem::path& path, const std::string_view text)
{
    return WriteFixtureBytes(path,
        std::span(reinterpret_cast<const std::byte*>(text.data()), text.size()));
}

class GeneratedSandboxContentTree final
{
public:
    GeneratedSandboxContentTree()
    {
        static std::atomic<std::uint64_t> next{0U};
        const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        root_ = std::filesystem::temp_directory_path() /
                ("omega-3d-sandbox-app-" + std::to_string(stamp) + "-" +
                    std::to_string(next.fetch_add(1U)));
        std::error_code error;
        std::filesystem::create_directories(root_ / "GAMEDATA" / "SANDBOX", error);
        const std::vector<std::byte> texture =
            MakeFixtureDirectTdx(24U, 0x01U, 0x01U, 3U);
        const std::vector<std::byte> hog = MakeFixtureHog("A_SANDBOX.TDX", texture);
        ready_ = !error &&
                 WriteFixtureText(root_ / "SYSTEM.CNF",
                     "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n") &&
                 WriteFixtureText(root_ / "SCUS_972.64", "synthetic placeholder") &&
                 WriteFixtureBytes(root_ / "GAMEDATA" / "SANDBOX" / "TEX.HOG", hog);
    }

    ~GeneratedSandboxContentTree()
    {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
    }

    GeneratedSandboxContentTree(const GeneratedSandboxContentTree&) = delete;
    GeneratedSandboxContentTree& operator=(const GeneratedSandboxContentTree&) = delete;

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }

private:
    std::filesystem::path root_;
    bool ready_ = false;
};

[[nodiscard]] std::expected<omega::runtime::ContentStartupState, std::string>
BuildWalkableSyntheticLevelContent(const GeneratedSandboxContentTree& tree,
    const float half_extent = 40.0F, const float floor_z = 0.0F)
{
    auto opened = omega::content::GameDataService::Open({.root = tree.root()});
    if (!opened)
        return std::unexpected("synthetic game-data open failed");

    omega::runtime::ContentStartupState state;
    state.game_data.emplace(std::move(*opened));
    omega::asset::LevelManifestIR manifest;
    manifest.data_hog_source = omega::asset::SourceLocator{
        .game_path = "GAMEDATA/SANDBOX/UNUSED.HOG", .hog_entries = {}};
    manifest.texture_sources = {omega::asset::SourceLocator{
        .game_path = "GAMEDATA/SANDBOX/TEX.HOG", .hog_entries = {}}};
    auto texture_store =
        omega::content::LevelTextureStore::Open(*state.game_data, manifest);
    if (!texture_store)
        return std::unexpected("synthetic texture-store open failed");
    state.level_texture_store.emplace(std::move(*texture_store));
    state.level_manifest.emplace(std::move(manifest));
    state.level_content.emplace();
    state.debug_image.emplace(omega::runtime::DebugImage{
        .width = 2U,
        .height = 2U,
        .rgba8_pixels = {
            std::byte{10U}, std::byte{16U}, std::byte{28U}, std::byte{255U},
            std::byte{10U}, std::byte{16U}, std::byte{28U}, std::byte{255U},
            std::byte{10U}, std::byte{16U}, std::byte{28U}, std::byte{255U},
            std::byte{10U}, std::byte{16U}, std::byte{28U}, std::byte{255U},
        },
    });
    state.level_content->spatial.terrain_cells.push_back(omega::asset::SpatialMeshIR{
        .vertices = {
            {.x = -half_extent, .y = -half_extent, .z = floor_z},
            {.x = half_extent, .y = -half_extent, .z = floor_z},
            {.x = half_extent, .y = half_extent, .z = floor_z},
            {.x = -half_extent, .y = half_extent, .z = floor_z},
        },
        .triangles = {
            {.vertex_indices = {0U, 1U, 2U}},
            {.vertex_indices = {0U, 2U, 3U}},
        },
    });
    return state;
}

[[nodiscard]] std::size_t CountNonClearPixels(
    const std::span<const omega::runtime::RenderClearColorRgba8> pixels) noexcept
{
    std::size_t count = 0U;
    for (const auto& pixel : pixels)
    {
        if (pixel != omega::runtime::kDefaultRenderClearColor)
            ++count;
    }
    return count;
}

[[nodiscard]] bool PushKey(const SDL_Scancode scancode, const bool down) noexcept
{
    SDL_Event event{};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.scancode = scancode;
    event.key.down = down;
    event.key.repeat = false;
    return SDL_PushEvent(&event);
}
using Access = omega::app::detail::OmegaAppTestAccess;

void TestCliFlagGating()
{
    const auto parse = [](const std::initializer_list<std::string_view> args) {
        return omega::runtime::ParseLaunchOptions(
            std::vector<std::string_view>(args));
    };
    const auto retail_rejected = parse({"--3d-sandbox"});
    Check(!retail_rejected &&
              retail_rejected.error() == "--3d-sandbox requires --developer-diagnostics",
        "CLI rejects --3d-sandbox without --developer-diagnostics");
    const auto probe_rejected =
        parse({"--developer-diagnostics", "--3d-sandbox", "--probe-only"});
    Check(!probe_rejected &&
              probe_rejected.error() == "--probe-only cannot be combined with --3d-sandbox",
        "CLI rejects --3d-sandbox combined with --probe-only");
    const auto capture_rejected = parse(
        {"--developer-diagnostics", "--3d-sandbox", "--capture-run", "--frames=1"});
    Check(!capture_rejected &&
              capture_rejected.error() == "--3d-sandbox cannot be combined with --capture-run",
        "CLI rejects --3d-sandbox combined with --capture-run");
    const auto canonical_rejected = parse(
        {"--developer-diagnostics", "--3d-sandbox", "--canonical-level-view"});
    Check(!canonical_rejected &&
              canonical_rejected.error() ==
                  "--3d-sandbox cannot be combined with --canonical-level-view",
        "CLI rejects --3d-sandbox combined with --canonical-level-view");
    const auto allowed = parse({"--developer-diagnostics", "--3d-sandbox"});
    Check(allowed && allowed->sandbox_3d && !allowed->canonical_level_view &&
              allowed->front_end_presentation_mode ==
                  omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        "CLI accepts --developer-diagnostics --3d-sandbox");
}

void TestCreateRejectsRetailRequired(const omega::runtime::RuntimeSettings& settings)
{
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "retail-gating config parses");
    if (config)
    {
        auto rejected = Access::CreateSandbox(std::move(*config), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::RetailRequired);
        Check(!rejected &&
                  rejected.error() == "3D sandbox requires developer diagnostics",
            "OmegaApp::Create rejects --3d-sandbox under RetailRequired");
    }
}

void TestCreateRejectsCanonicalOverlap(const omega::runtime::RuntimeSettings& settings)
{
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "mutual-exclusion config parses");
    if (config)
    {
        auto rejected = Access::CreateSandbox(std::move(*config), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, true);
        Check(!rejected &&
                  rejected.error() ==
                      "3D sandbox cannot be combined with canonical level viewer",
            "OmegaApp::Create rejects combining --3d-sandbox and --canonical-level-view");
    }
}

void TestSyntheticSandboxLifecycle(const omega::runtime::RuntimeSettings& settings)
{
    // 3. Live 3D sandbox lifecycle over synthetic walkable arena:
    //    startup -> menu isolation -> DiagnosticPlay -> locomotion + trigger -> objective 1
    //    -> NPC detection & fire -> player hitscan neutralization -> objective 2 & Succeeded
    //    -> camera Follow <-> FreeFly switch & fly movement -> offscreen frame readback
    //    -> zero-resident teardown.
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "synthetic sandbox config parses");
    if (config)
    {
            auto created = Access::CreateSandbox(std::move(*config), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(),
                "DeveloperDiagnostics creates live project-authored 3D sandbox");
            if (created)
            {
                auto app = std::move(*created);
                Check(app.sandbox_3d_active(), "3D sandbox reports active");
                Check(!app.canonical_level_viewer_active(),
                    "canonical level viewer stays inactive during 3D sandbox");
                Check(!app.RunWithCapture(1),
                    "RunWithCapture fails closed when 3D sandbox is enabled");

                const auto snap0 = app.sandbox_3d_snapshot();
                const auto gpu0 = Access::HostMeshSnapshot(app);
                const auto gpu_host0 = Access::HostGpuSnapshot(app);
                const auto handle0 = Access::FirstResidentMeshHandle(app);
                Check(snap0.has_value() &&
                          snap0->camera_mode == omega::app::Sandbox3DCameraMode::ThirdPersonFollow &&
                          !snap0->uses_loaded_level_geometry &&
                          !snap0->uses_cooked_package_geometry &&
                          snap0->environment_textured &&
                          snap0->input_profile_conflict_free &&
                          snap0->active_loadout_slot == omega::gameplay::LoadoutSlot::Primary &&
                          snap0->active_weapon_item_id == 101U &&
                          snap0->active_magazine_ammo == 6U &&
                          snap0->active_reserve_ammo == 18U &&
                          snap0->level_mesh_count == 2U &&
                          snap0->collision_triangle_count >= 2U &&
                          snap0->player_state.grounded &&
                          snap0->npc_count == 1U &&
                          snap0->alive_npc_count == 1U &&
                          snap0->alerted_or_chasing_npc_count == 0U &&
                          snap0->total_triggers == 1U &&
                          snap0->fired_triggers == 0U &&
                          snap0->mission_outcome == omega::gameplay::MissionOutcome::InProgress &&
                          gpu0.resident_slots == 5U &&
                          gpu0.reserved_slots == 0U &&
                          gpu0.resident_uvs > 0U &&
                          handle0.has_value() && handle0->valid(),
                    "initial synthetic 3D sandbox starts grounded in ThirdPersonFollow with textured UV meshes, Primary loadout, and conflict-free input profile");

                // Menu isolation: menus emit no 3D meshes and 'C' in Title does not toggle camera.
                for (const auto mode : {
                         omega::app::FrontEndMode::Title,
                         omega::app::FrontEndMode::Profiles,
                         omega::app::FrontEndMode::Characters,
                         omega::app::FrontEndMode::BriefingRoom,
                     })
                {
                    Access::SetFrontEndMode(app, mode);
                    Check(Access::ActiveMeshDrawList(app).empty(),
                        "menu modes never emit 3D sandbox mesh draw commands");
                }
                Access::SetFrontEndMode(app, omega::app::FrontEndMode::Title);
                Check(PushKey(SDL_SCANCODE_C, true), "Title camera toggle keydown enqueues");
                auto title_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_C, false), "Title camera toggle keyup enqueues");
                Check(title_run.has_value() &&
                          app.sandbox_3d_snapshot()->camera_mode ==
                              omega::app::Sandbox3DCameraMode::ThirdPersonFollow,
                    "sandbox hotkeys in Title leave camera mode untouched");

                // Enter DiagnosticPlay and capture baseline offscreen frame.
                auto play_run = app.Run(1, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                Check(play_run.has_value() &&
                          app.front_end_state().mode ==
                              omega::app::FrontEndMode::DiagnosticPlay,
                    "ProjectDiagnosticPlay enters DiagnosticPlay in 3D sandbox");
                const auto initial_draw_list = Access::ActiveMeshDrawList(app);
                Check(initial_draw_list.size() == 5U &&
                          initial_draw_list.commands()[0U].texture.valid() &&
                          initial_draw_list.commands()[1U].texture.valid() &&
                          !initial_draw_list.commands()[2U].texture.valid(),
                    "initial 3D sandbox binds valid albedo texture on UV environment meshes and flat color on dynamic diagnostic meshes");

                auto frame_follow = Access::CaptureCurrentFrame(app);
                Check(frame_follow && !frame_follow->empty() &&
                          CountNonClearPixels(*frame_follow) > 0U,
                    "offscreen capture of 3D sandbox renders non-empty geometry");

                // Reject non-finite/non-positive dt fail-closed.
                Check(!app.StepSandbox3D({}, 0.0F) &&
                          !app.StepSandbox3D({}, -0.1F) &&
                          !app.StepSandbox3D({}, std::numeric_limits<float>::quiet_NaN()),
                    "StepSandbox3D rejects non-positive and non-finite dt fail-closed");

                // Huge finite dt must clamp desired audio mix frames in double BEFORE
                // casting to size_t (no [conv.fpint] UB) and keep character state finite.
                {
                    const auto before_huge = app.sandbox_3d_snapshot();
                    const auto huge_step = app.StepSandbox3D({}, 1e30F);
                    const auto after_huge = app.sandbox_3d_snapshot();
                    Check(huge_step.has_value() && before_huge && after_huge &&
                              after_huge->audio_mixed_frames > before_huge->audio_mixed_frames &&
                              after_huge->audio_mixed_frames - before_huge->audio_mixed_frames <=
                                  1024U &&
                              std::isfinite(after_huge->player_state.position.x) &&
                              std::isfinite(after_huge->player_state.position.y) &&
                              std::isfinite(after_huge->player_state.position.z),
                        "StepSandbox3D clamps huge finite dt (1e30F) in double without UB and preserves finite state");
                }

                // Step locomotion forward into the trigger volume (y=10) -> completes objective 1.
                constexpr float kDt = 1.0F / 60.0F;
                const float start_y = snap0->player_state.position.y;
                for (int i = 0; i < 30; ++i)
                {
                    auto stepped = app.StepSandbox3D({.move_forward = 1.0F}, kDt);
                    Check(stepped.has_value(), "sandbox locomotion step succeeds");
                    if (!stepped)
                        break;
                }
                const auto after_move = app.sandbox_3d_snapshot();
                Check(after_move &&
                          after_move->player_state.position.y > start_y + 8.0F &&
                          after_move->player_state.grounded &&
                          after_move->fired_triggers == 1U &&
                          after_move->objectives.status[0U] ==
                              omega::gameplay::ObjectiveStatus::Complete &&
                          after_move->objectives.status[1U] ==
                              omega::gameplay::ObjectiveStatus::Active &&
                          after_move->mission_outcome ==
                              omega::gameplay::MissionOutcome::InProgress &&
                          Access::ActiveMeshDrawList(app).size() == 4U,
                    "walking into the world trigger keeps player grounded, fires trigger, completes objective 1, and removes trigger beacon");

                // Step idle while within NPC vision cone/range -> NPC detects, escalates, and fires.
                for (int i = 0; i < 60; ++i)
                {
                    auto stepped = app.StepSandbox3D({}, kDt);
                    if (!stepped)
                    {
                        Check(false, "sandbox NPC engagement step succeeds");
                        break;
                    }
                }
                const auto after_npc = app.sandbox_3d_snapshot();
                Check(after_npc &&
                          after_npc->alerted_or_chasing_npc_count == 1U &&
                          after_npc->npc_shots_fired >= 1U &&
                          after_npc->player_health.hitpoints < 100.0F,
                    "sandbox NPC detects player, escalates to Alerted/Chasing, and lands weapon fire");

                // Hold player fire -> hitscan neutralizes NPC -> completes objective 2 & mission Succeeded.
                for (int i = 0; i < 45; ++i)
                {
                    auto stepped = app.StepSandbox3D({.fire_held = true}, kDt);
                    if (!stepped)
                    {
                        Check(false, "sandbox player combat step succeeds");
                        break;
                    }
                }
                const auto after_combat = app.sandbox_3d_snapshot();
                Check(after_combat &&
                          after_combat->player_shots_fired >= 2U &&
                          after_combat->player_hits_landed >= 2U &&
                          after_combat->alive_npc_count == 0U &&
                          after_combat->active_magazine_ammo < 6U &&
                          after_combat->audio_voices_triggered >= 4U &&
                          after_combat->audio_mixed_frames > 0U &&
                          after_combat->audio_nonzero_samples > 0U &&
                          after_combat->objectives.status[1U] ==
                              omega::gameplay::ObjectiveStatus::Complete &&
                          after_combat->mission_outcome ==
                              omega::gameplay::MissionOutcome::Succeeded,
                    "player hitscan neutralizes NPC, consumes magazine ammo, mixes non-silent AudioMixer cues, completes objective 2, and transitions mission to Succeeded");

                // Drain remaining Primary magazine rounds and verify empty-mag shot blocking,
                // then reload via 'R' hotkey and swap to Sidearm via '2' hotkey.
                for (int i = 0; i < 120; ++i)
                {
                    auto stepped = app.StepSandbox3D({.fire_held = true}, kDt);
                    if (!stepped)
                    {
                        Check(false, "sandbox empty-mag drain step succeeds");
                        break;
                    }
                }
                const auto after_empty = app.sandbox_3d_snapshot();
                Check(after_empty &&
                          after_empty->active_magazine_ammo == 0U &&
                          after_empty->player_shots_fired == 6U &&
                          after_empty->blocked_empty_shots >= 1U,
                    "InventoryLoadout blocks shots cleanly once the 6-round Primary magazine is empty");

                Check(PushKey(SDL_SCANCODE_R, true), "reload hotkey keydown enqueues");
                Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
                auto reload_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_R, false), "reload hotkey keyup enqueues");
                const auto after_reload = app.sandbox_3d_snapshot();
                Check(reload_run.has_value() && after_reload &&
                          after_reload->active_magazine_ammo == 6U &&
                          after_reload->active_reserve_ammo == 12U &&
                          after_reload->reload_count == 1U,
                    "pressing 'R' reloads Primary weapon from reserve ammo via InventoryLoadout");

                Check(PushKey(SDL_SCANCODE_2, true), "sidearm select keydown enqueues");
                Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
                auto sidearm_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_2, false), "sidearm select keyup enqueues");
                const auto after_sidearm = app.sandbox_3d_snapshot();
                Check(sidearm_run.has_value() && after_sidearm &&
                          after_sidearm->active_loadout_slot ==
                              omega::gameplay::LoadoutSlot::Sidearm &&
                          after_sidearm->active_weapon_item_id == 102U &&
                          after_sidearm->active_magazine_ammo == 4U,
                    "pressing '2' swaps active loadout slot to Sidearm (item 102, 4 rounds)");

                // Verify DefaultInputBindingProfile Tab binding also toggles camera mode.
                Check(PushKey(SDL_SCANCODE_TAB, true), "profile Tab camera toggle keydown enqueues");
                Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
                auto tab_to_freefly = app.Run(1);
                Check(PushKey(SDL_SCANCODE_TAB, false), "profile Tab camera toggle keyup enqueues");
                Check(tab_to_freefly.has_value() &&
                          app.sandbox_3d_snapshot()->camera_mode ==
                              omega::app::Sandbox3DCameraMode::FreeFly,
                    "DefaultInputBindingProfile Tab binding toggles ThirdPersonFollow -> FreeFly");
                Check(PushKey(SDL_SCANCODE_TAB, true), "profile Tab camera restore keydown enqueues");
                Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
                auto tab_to_follow = app.Run(1);
                Check(PushKey(SDL_SCANCODE_TAB, false), "profile Tab camera restore keyup enqueues");
                Check(tab_to_follow.has_value() &&
                          app.sandbox_3d_snapshot()->camera_mode ==
                              omega::app::Sandbox3DCameraMode::ThirdPersonFollow,
                    "DefaultInputBindingProfile Tab binding restores ThirdPersonFollow");

                // Verify zero GPU mesh re-uploads across the entire simulation loop.
                const auto gpu_mid = Access::HostMeshSnapshot(app);
                Check(gpu_mid.resident_slots == 5U &&
                          gpu_mid.reserved_slots == 0U &&
                          Access::FirstResidentMeshHandle(app) == handle0,
                    "simulation stepping and combat cause zero GPU mesh re-uploads");

                // Verify LogService::WouldWrite(Debug) skipped Debug writes before LogService::Write:
                // dropped_count() stays 0 (non-vacuous: calling Debug() directly below Info floor
                // would increment dropped_count() on every step).
                bool saw_debug_sandbox_trace = false;
                for (const auto& record : Access::LogSnapshot(app))
                {
                    if (record.severity == omega::runtime::LogSeverity::Debug &&
                        (record.category == "sandbox_player" ||
                            record.category == "sandbox_npc"))
                    {
                        saw_debug_sandbox_trace = true;
                        break;
                    }
                }
                Check(!saw_debug_sandbox_trace &&
                          Access::LogDroppedCount(app) == 0U,
                    "default Info log floor skips per-step Debug calls via WouldWrite preflight (0 dropped records)");

                // Camera switch Follow -> FreeFly via interactive hotkey 'C' + Run(1):
                // verify Z-up horizon/up-vector continuity across the toggle (zero 90-deg roll)
                // and verify Z-up FreeFly movement axes (camera_vertical moves +Z, strafe stays in XY).
                const auto view_before_toggle = Access::ActiveCameraWorldToView(app);
                auto frame_before_freefly = Access::CaptureCurrentFrame(app);
                Check(PushKey(SDL_SCANCODE_C, true), "DiagnosticPlay camera toggle keydown enqueues");
                Access::SetNextRunElapsedOverride(
                    app, std::chrono::milliseconds(17));
                auto toggle_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_C, false), "DiagnosticPlay camera toggle keyup enqueues");
                const auto after_toggle = app.sandbox_3d_snapshot();
                const auto view_after_toggle = Access::ActiveCameraWorldToView(app);
                bool view_continuous = view_before_toggle.has_value() &&
                    view_after_toggle.has_value();
                if (view_continuous)
                {
                    for (std::size_t i = 0U; i < 16U; ++i)
                    {
                        if (std::fabs(view_before_toggle->row_major[i] -
                                      view_after_toggle->row_major[i]) > 1e-4F)
                        {
                            view_continuous = false;
                            break;
                        }
                    }
                }
                Check(toggle_run.has_value() && after_toggle &&
                          after_toggle->camera_mode ==
                              omega::app::Sandbox3DCameraMode::FreeFly &&
                          view_continuous,
                    "pressing 'C' in DiagnosticPlay switches Follow -> FreeFly with continuous Z-up horizon/up basis");

                const omega::asset::Float3IR player_pos_before_fly =
                    after_toggle ? after_toggle->player_state.position
                                 : omega::asset::Float3IR{};
                const omega::runtime::FreeFlyPose pose_before_vertical =
                    after_toggle ? after_toggle->free_fly_pose
                                 : omega::runtime::FreeFlyPose{};

                // Pure vertical ascent must move along world +Z (not +Y) and leave X/Y unchanged.
                for (int i = 0; i < 10; ++i)
                {
                    auto ascended = app.StepSandbox3D({.camera_vertical = 1.0F}, kDt);
                    if (!ascended)
                    {
                        Check(false, "FreeFly Z-up vertical step succeeds");
                        break;
                    }
                }
                const auto after_vertical = app.sandbox_3d_snapshot();
                Check(after_vertical &&
                          std::fabs(after_vertical->free_fly_pose.position.x -
                                    pose_before_vertical.position.x) < 1e-4F &&
                          std::fabs(after_vertical->free_fly_pose.position.y -
                                    pose_before_vertical.position.y) < 1e-4F &&
                          after_vertical->free_fly_pose.position.z >
                              pose_before_vertical.position.z + 2.0F,
                    "FreeFly positive camera_vertical increases world Z while leaving X and Y unchanged");

                // Pure strafe must stay in the XY horizon plane (delta Z == 0).
                const omega::runtime::FreeFlyPose pose_before_strafe =
                    after_vertical ? after_vertical->free_fly_pose
                                   : omega::runtime::FreeFlyPose{};
                for (int i = 0; i < 10; ++i)
                {
                    auto strafed = app.StepSandbox3D({.move_strafe = 1.0F}, kDt);
                    if (!strafed)
                    {
                        Check(false, "FreeFly XY horizon strafe step succeeds");
                        break;
                    }
                }
                const auto after_strafe = app.sandbox_3d_snapshot();
                const float strafe_xy_dist = after_strafe
                    ? std::hypot(
                          after_strafe->free_fly_pose.position.x -
                              pose_before_strafe.position.x,
                          after_strafe->free_fly_pose.position.y -
                              pose_before_strafe.position.y)
                    : 0.0F;
                Check(after_strafe &&
                          strafe_xy_dist > 2.0F &&
                          std::fabs(after_strafe->free_fly_pose.position.z -
                                    pose_before_strafe.position.z) < 1e-4F,
                    "FreeFly strafe moves horizontally in the XY plane without drifting Z");

                for (int i = 0; i < 10; ++i)
                {
                    auto flew = app.StepSandbox3D(
                        {.move_forward = 1.0F, .yaw_delta = 0.05F}, kDt);
                    if (!flew)
                    {
                        Check(false, "FreeFly camera movement step succeeds");
                        break;
                    }
                }
                const auto after_fly = app.sandbox_3d_snapshot();
                const float dx_player = after_fly
                    ? std::fabs(after_fly->player_state.position.x - player_pos_before_fly.x)
                    : 999.0F;
                const float dy_player = after_fly
                    ? std::fabs(after_fly->player_state.position.y - player_pos_before_fly.y)
                    : 999.0F;
                Check(after_fly &&
                          after_fly->camera_mode == omega::app::Sandbox3DCameraMode::FreeFly &&
                          after_fly->free_fly_pose != pose_before_vertical &&
                          dx_player < 1e-4F && dy_player < 1e-4F,
                    "FreeFly advances camera pose without moving player horizontally");

                auto frame_freefly = Access::CaptureCurrentFrame(app);
                Check(frame_freefly && !frame_freefly->empty() &&
                          CountNonClearPixels(*frame_freefly) > 0U &&
                          frame_before_freefly && *frame_freefly != *frame_before_freefly,
                    "offscreen capture in FreeFly renders non-empty geometry distinct from Follow camera");

                // Toggle back to ThirdPersonFollow.
                auto back_to_follow = app.ToggleSandbox3DCameraMode();
                Check(back_to_follow &&
                          *back_to_follow == omega::app::Sandbox3DCameraMode::ThirdPersonFollow &&
                          app.sandbox_3d_snapshot()->camera_mode ==
                              omega::app::Sandbox3DCameraMode::ThirdPersonFollow,
                    "ToggleSandbox3DCameraMode returns to ThirdPersonFollow");

                // Teardown leaves zero resident GPU meshes and releases the sandbox checker texture.
                Access::ReleaseDiagnosticScene(app);
                const auto gpu_teardown = Access::HostMeshSnapshot(app);
                const auto gpu_host_teardown = Access::HostGpuSnapshot(app);
                Check(gpu_teardown.resident_slots == 0U &&
                          gpu_teardown.reserved_slots == 0U &&
                          gpu_host_teardown.textures.resident_slots + 1U ==
                              gpu_host0.textures.resident_slots &&
                          !app.sandbox_3d_active(),
                    "teardown releases every 3D sandbox mesh and its checker texture with zero resident leaks");
            }
        }
}

void TestLoadedLevelAndAdopt(const omega::runtime::RuntimeSettings& settings)
{
    // 4. Loaded walkable LevelSpatialIR adoption + re-entrant AdoptLevelContent swap.
    GeneratedSandboxContentTree tree;
    Check(tree.ready(), "synthetic level content tree initializes for 3D sandbox");
    if (tree.ready())
    {
            auto level_content = BuildWalkableSyntheticLevelContent(tree, 40.0F, 0.0F);
            auto config = omega::runtime::ParseConfigText("");
            Check(level_content && config, "loaded-level 3D sandbox fixture prepares");
            if (level_content && config)
            {
                auto created = Access::CreateSandbox(std::move(*config), settings,
                    std::move(*level_content), false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
                Check(created.has_value(),
                    "3D sandbox starts over loaded LevelSpatialIR geometry");
                if (created)
                {
                    auto app = std::move(*created);
                    const auto snap = app.sandbox_3d_snapshot();
                    const auto gpu = Access::HostMeshSnapshot(app);
                    Check(snap && snap->uses_loaded_level_geometry &&
                              snap->level_mesh_count == 1U &&
                              snap->collision_triangle_count == 2U &&
                              snap->player_state.grounded &&
                              gpu.resident_slots == 4U &&
                              gpu.reserved_slots == 0U,
                        "loaded-level 3D sandbox adopts canonical spatial geometry and grounds player (4 resident meshes)");

                    auto play_run = app.Run(1, -1,
                        omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                    auto frame_loaded = Access::CaptureCurrentFrame(app);
                    Check(play_run.has_value() && frame_loaded &&
                              !frame_loaded->empty() &&
                              CountNonClearPixels(*frame_loaded) > 0U,
                        "offscreen capture of loaded-level 3D sandbox renders non-empty geometry");

                    // Failed re-adoption with inconsistent content leaves prior content, stage,
                    // active sandbox presentation, and GPU residency completely intact.
                    {
                        auto broken = std::make_unique<omega::runtime::ContentStartupState>();
                        broken->level_content.emplace(); // missing game_data -> inconsistent-ownership
                        const auto handle_before_fail = Access::FirstResidentMeshHandle(app);
                        auto rejected_adopt =
                            Access::AdoptLevelContent(app, std::move(broken));
                        const auto snap_after_fail = app.sandbox_3d_snapshot();
                        const auto gpu_after_fail = Access::HostMeshSnapshot(app);
                        Check(!rejected_adopt.has_value() &&
                                  app.sandbox_3d_active() &&
                                  Access::ContentStage(app) ==
                                      omega::runtime::ContentStartupStage::LevelContent &&
                                  snap_after_fail &&
                                  snap_after_fail->uses_loaded_level_geometry &&
                                  gpu_after_fail.resident_slots == 4U &&
                                  gpu_after_fail.reserved_slots == 0U &&
                                  Access::FirstResidentMeshHandle(app) == handle_before_fail,
                            "failed AdoptLevelContent leaves prior content_stage, presentation, and GPU handles untouched");
                    }

                    // Re-adopt a second level through AdoptLevelContent without leaking prior GPU handles.
                    auto second_level = BuildWalkableSyntheticLevelContent(tree, 30.0F, 4.0F);
                    Check(second_level.has_value(), "second synthetic level prepares");
                    if (second_level)
                    {
                        auto readopted = Access::AdoptLevelContent(app,
                            std::make_unique<omega::runtime::ContentStartupState>(
                                std::move(*second_level)));
                        const auto snap2 = app.sandbox_3d_snapshot();
                        const auto gpu2 = Access::HostMeshSnapshot(app);
                        Check(readopted.has_value() && snap2 &&
                                  snap2->uses_loaded_level_geometry &&
                                  snap2->player_state.grounded &&
                                  std::fabs(snap2->player_state.position.z - 6.0F) < 0.25F &&
                                  gpu2.resident_slots == 4U &&
                                  gpu2.reserved_slots == 0U,
                            "re-entrant AdoptLevelContent swaps level geometry, re-grounds at new floor z=4, and leaks 0 GPU slots");
                    }

                    Access::ReleaseDiagnosticScene(app);
                    const auto gpu_clean = Access::HostMeshSnapshot(app);
                    Check(gpu_clean.resident_slots == 0U &&
                              gpu_clean.reserved_slots == 0U,
                        "loaded-level 3D sandbox teardown leaves 0 resident meshes");
                }
            }
        }
}

void TestTightPoolRollback(const omega::runtime::RuntimeSettings& settings)
{
    // 5. Tight mesh pool upload failure rolls back cleanly without leaks.
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "tight-pool rollback config parses");
    if (config)
    {
        const omega::runtime::RenderMeshPoolConfig tight_pool{.slot_capacity = 3U};
        auto rejected = Access::CreateSandbox(std::move(*config), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            false, tight_pool);
        Check(!rejected.has_value(),
            "3D sandbox fails closed when mesh pool capacity cannot hold all required meshes");
    }
}

void TestCookedPackageBoot(const omega::runtime::RuntimeSettings& settings)
{
    // 6. M9 retail-free --cooked-package (OOCOOK01) boot: write synthetic OOCOOK01 package
    //    containing a walkable SpatialMeshIR + MonoPcm16IR cue clip, verify corrupt-file
    //    rejection, load via LoadCookedSandboxSceneFromFile, boot --3d-sandbox with ZERO
    //    retail content, verify textured UV draw, AudioMixer active voice + non-silent mix,
    //    offscreen GPU readback, and zero-resident mesh & texture teardown.
    const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const std::filesystem::path cooked_dir =
            std::filesystem::temp_directory_path() /
            ("omega-cooked-sandbox-test-" + std::to_string(stamp));
        std::error_code dir_error;
        std::filesystem::create_directories(cooked_dir, dir_error);
        const std::filesystem::path cooked_path = cooked_dir / "sandbox_arena.oocook";
        const std::filesystem::path corrupt_path = cooked_dir / "corrupt.oocook";

        omega::asset::CookedAssetPackage package{};
        package.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "levels/synthetic_arena",
            .payload = omega::asset::SpatialMeshIR{
                .vertices = {
                    {.x = -40.0F, .y = -40.0F, .z = 2.0F},
                    {.x = 40.0F, .y = -40.0F, .z = 2.0F},
                    {.x = 40.0F, .y = 40.0F, .z = 2.0F},
                    {.x = -40.0F, .y = 40.0F, .z = 2.0F},
                },
                .triangles = {
                    {.vertex_indices = {0U, 1U, 2U}},
                    {.vertex_indices = {0U, 2U, 3U}},
                },
            },
        });
        omega::asset::MonoPcm16IR cooked_clip;
        cooked_clip.sample_rate_hz = 48000U;
        cooked_clip.samples.assign(4800U, static_cast<std::int16_t>(9000));
        package.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "audio/fire_cue",
            .payload = std::move(cooked_clip),
        });

        const auto written = omega::asset::WriteCookedPackageAtomic(cooked_path, package);
        Check(!dir_error && written.has_value(),
            "synthetic OOCOOK01 package writes atomically");

        // Verify 1-bit corruption fails closed via LoadCookedSandboxSceneFromFile.
        {
            auto serialized = omega::asset::SerializeCookedPackage(package);
            Check(serialized.has_value() && serialized->size() > 64U,
                "synthetic OOCOOK01 serializes for corruption check");
            if (serialized && serialized->size() > 64U)
            {
                (*serialized)[serialized->size() - 1U] ^= std::byte{0x01U};
                Check(WriteFixtureBytes(corrupt_path, *serialized),
                    "corrupted OOCOOK01 fixture writes");
                auto bad_load =
                    omega::runtime::LoadCookedSandboxSceneFromFile(corrupt_path);
                Check(!bad_load.has_value(),
                    "LoadCookedSandboxSceneFromFile rejects corrupted OOCOOK01 fail-closed");
            }
        }

        if (written)
        {
            auto loaded_scene =
                omega::runtime::LoadCookedSandboxSceneFromFile(cooked_path);
            Check(loaded_scene.has_value() &&
                      loaded_scene->spatial_chunk_count == 1U &&
                      loaded_scene->audio_chunk_count == 1U &&
                      loaded_scene->total_package_chunks == 2U,
                "LoadCookedSandboxSceneFromFile extracts spatial mesh and audio clip cleanly");
            auto config = omega::runtime::ParseConfigText("");
            if (loaded_scene && config)
            {
                auto created = Access::CreateSandbox(std::move(*config), settings,
                    omega::runtime::ContentStartupState{}, false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    false, std::nullopt, std::move(*loaded_scene));
                Check(created.has_value(),
                    "retail-free --3d-sandbox boots from OOCOOK01 cooked package");
                if (created)
                {
                    auto app = std::move(*created);
                    const auto snap = app.sandbox_3d_snapshot();
                    const auto gpu = Access::HostMeshSnapshot(app);
                    const auto gpu_host_before = Access::HostGpuSnapshot(app);
                    Check(snap && snap->uses_cooked_package_geometry &&
                              snap->uses_loaded_level_geometry &&
                              snap->uses_cooked_audio_clip &&
                              snap->environment_textured &&
                              snap->level_mesh_count == 1U &&
                              snap->collision_triangle_count == 2U &&
                              snap->player_state.grounded &&
                              std::fabs(snap->player_state.position.z - 4.0F) < 0.25F &&
                              gpu.resident_slots == 4U &&
                              gpu.resident_uvs > 0U,
                        "cooked-package 3D sandbox grounds on cooked floor z=2, binds checker texture + UVs, and loads cooked audio clip");

                    auto play_run = app.Run(1, -1,
                        omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                    auto frame_cooked = Access::CaptureCurrentFrame(app);
                    Check(play_run.has_value() && frame_cooked &&
                              !frame_cooked->empty() &&
                              CountNonClearPixels(*frame_cooked) > 0U &&
                              Access::ActiveMeshDrawList(app).commands()[0U].texture.valid(),
                        "cooked-package 3D sandbox renders non-empty textured offscreen frame");

                    // Fire once to trigger cooked audio clip voice and mix non-silent samples.
                    auto shot_step = app.StepSandbox3D({.fire_held = true}, 1.0F / 60.0F);
                    const auto after_shot = app.sandbox_3d_snapshot();
                    Check(shot_step.has_value() && after_shot &&
                              after_shot->player_shots_fired == 1U &&
                              after_shot->audio_voices_triggered == 1U &&
                              after_shot->audio_active_voices >= 1U &&
                              after_shot->audio_mixed_frames > 0U &&
                              after_shot->audio_nonzero_samples > 0U,
                        "firing in cooked-package 3D sandbox plays active AudioMixer voice and mixes non-silent samples");

                    Access::ReleaseDiagnosticScene(app);
                    const auto gpu_clean = Access::HostMeshSnapshot(app);
                    const auto gpu_host_clean = Access::HostGpuSnapshot(app);
                    Check(gpu_clean.resident_slots == 0U &&
                              gpu_clean.reserved_slots == 0U &&
                              gpu_host_clean.textures.resident_slots + 1U ==
                                  gpu_host_before.textures.resident_slots,
                        "cooked-package 3D sandbox teardown leaves 0 resident meshes and releases checker texture");
                }
            }
        }

        std::error_code rm_error;
        std::filesystem::remove_all(cooked_dir, rm_error);
}

void TestCookedOversizedAudioFallback(const omega::runtime::RuntimeSettings& settings)
{
    // 7a. Regression coverage for Wave 4 review BLOCKING #2:
    //     Valid OOCOOK01 package with an oversized 1,000,000-sample audio clip boots
    //     cleanly and falls back to the procedural fire cue instead of aborting boot.
    const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const std::filesystem::path cooked_dir =
            std::filesystem::temp_directory_path() /
            ("omega-cooked-sandbox-oversized-audio-" + std::to_string(stamp));
        std::error_code dir_error;
        std::filesystem::create_directories(cooked_dir, dir_error);
        const std::filesystem::path oversized_path =
            cooked_dir / "oversized_audio.oocook";

        omega::asset::CookedAssetPackage package{};
        package.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "levels/oversized_audio_arena",
            .payload = omega::asset::SpatialMeshIR{
                .vertices = {
                    {.x = -40.0F, .y = -40.0F, .z = 0.0F},
                    {.x = 40.0F, .y = -40.0F, .z = 0.0F},
                    {.x = 40.0F, .y = 40.0F, .z = 0.0F},
                    {.x = -40.0F, .y = 40.0F, .z = 0.0F},
                },
                .triangles = {
                    {.vertex_indices = {0U, 1U, 2U}},
                    {.vertex_indices = {0U, 2U, 3U}},
                },
            },
        });
        omega::asset::MonoPcm16IR oversized_clip;
        oversized_clip.sample_rate_hz = 48000U;
        oversized_clip.samples.assign(1'000'000U, static_cast<std::int16_t>(4000));
        package.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "audio/oversized_fire_cue",
            .payload = std::move(oversized_clip),
        });

        const auto written =
            omega::asset::WriteCookedPackageAtomic(oversized_path, package);
        Check(!dir_error && written.has_value(),
            "oversized-audio OOCOOK01 package writes atomically");
        if (written)
        {
            auto loaded_scene =
                omega::runtime::LoadCookedSandboxSceneFromFile(oversized_path);
            auto config = omega::runtime::ParseConfigText("");
            Check(loaded_scene.has_value() && config.has_value(),
                "oversized-audio OOCOOK01 loads via LoadCookedSandboxSceneFromFile");
            if (loaded_scene && config)
            {
                auto created = Access::CreateSandbox(std::move(*config), settings,
                    omega::runtime::ContentStartupState{}, false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    false, std::nullopt, std::move(*loaded_scene));
                Check(created.has_value(),
                    "oversized 1,000,000-sample cooked audio clip falls back cleanly instead of aborting boot");
                if (created)
                {
                    auto app = std::move(*created);
                    const auto snap = app.sandbox_3d_snapshot();
                    const auto shot = app.StepSandbox3D({.fire_held = true}, 1.0F / 60.0F);
                    const auto after_shot = app.sandbox_3d_snapshot();
                    Check(snap && snap->uses_cooked_package_geometry &&
                              !snap->uses_cooked_audio_clip &&
                              shot.has_value() && after_shot &&
                              after_shot->audio_voices_triggered == 1U &&
                              after_shot->audio_nonzero_samples > 0U,
                        "oversized cooked audio fallback keeps cooked geometry and plays procedural fire cue cleanly");
                    Access::ReleaseDiagnosticScene(app);
                    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
                        "oversized-audio cooked sandbox tears down with 0 resident meshes");
                }
            }
        }
        std::error_code rm_error;
        std::filesystem::remove_all(cooked_dir, rm_error);
}

void TestCookedEmptySceneRejected(const omega::runtime::RuntimeSettings& settings)
{
    // 7b. Regression coverage for Wave 4 review IMPORTANT #3 (empty scene).
    auto config_empty = omega::runtime::ParseConfigText("");
    Check(config_empty.has_value(), "empty cooked-scene config parses");
    if (config_empty)
    {
        auto rejected_empty = Access::CreateSandbox(std::move(*config_empty), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            false, std::nullopt, omega::runtime::CookedSandboxScene{});
        Check(!rejected_empty.has_value() &&
                  rejected_empty.error() ==
                      "3D sandbox cooked package produced no renderable geometry",
            "empty CookedSandboxScene fails closed instead of falling back to synthetic arena");
    }
}

void TestCookedZeroMeshSceneRejected(const omega::runtime::RuntimeSettings& settings)
{
    // 7c. Regression coverage for Wave 4 review IMPORTANT #3 (0-mesh scene).
    auto config_zero_mesh = omega::runtime::ParseConfigText("");
    Check(config_zero_mesh.has_value(), "zero-mesh cooked-scene config parses");
    if (config_zero_mesh)
    {
        omega::runtime::CookedSandboxScene zero_mesh_scene{};
        zero_mesh_scene.spatial.terrain_cells.push_back(omega::asset::SpatialMeshIR{});
        auto rejected_zero = Access::CreateSandbox(std::move(*config_zero_mesh), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            false, std::nullopt, std::move(zero_mesh_scene));
        Check(!rejected_zero.has_value() &&
                  rejected_zero.error() ==
                      "3D sandbox cooked package produced no renderable geometry",
            "0-mesh CookedSandboxScene fails closed instead of falling back to synthetic arena");
    }
}
} // namespace

int main()
{
    TestCliFlagGating();

    auto base_config = omega::runtime::ParseConfigText("");
    Check(base_config.has_value(), "empty runtime configuration parses");
    if (!base_config)
        return 1;
    auto resolved_settings = omega::runtime::ResolveRuntimeSettings(*base_config);
    Check(resolved_settings.has_value(), "runtime settings resolve");
    if (!resolved_settings)
        return 1;
    const omega::runtime::RuntimeSettings settings = *resolved_settings;

    TestCreateRejectsRetailRequired(settings);
    TestCreateRejectsCanonicalOverlap(settings);
    TestSyntheticSandboxLifecycle(settings);
    TestLoadedLevelAndAdopt(settings);
    TestTightPoolRollback(settings);
    TestCookedPackageBoot(settings);
    TestCookedOversizedAudioFallback(settings);
    TestCookedEmptySceneRejected(settings);
    TestCookedZeroMeshSceneRejected(settings);

    if (failures != 0)
    {
        std::cerr << failures << " omega_3d_sandbox_app_tests check(s) failed\n";
        return 1;
    }
    std::cout << "omega_3d_sandbox_app_tests: all checks passed\n";
    return 0;
}
