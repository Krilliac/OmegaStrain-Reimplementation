#include "front_end.h"
#include "omega_app.h"

#include "omega/asset/level_ir.h"
#include "omega/content/game_data_service.h"
#include "omega/content/level_texture_store.h"
#include "omega/runtime/canonical_level_viewer.h"
#include "omega/runtime/config_service.h"
#include "omega/runtime/content_startup.h"
#include "omega/runtime/render_frame_packet.h"
#include "omega/runtime/runtime_settings.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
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
    [[nodiscard]] static std::expected<OmegaApp, std::string> CreateCanonicalViewer(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content, const bool debug_device,
        const runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        const std::optional<runtime::RenderMeshPoolConfig> mesh_config = std::nullopt)
    {
        return OmegaApp::CreateWithTextureConfig(std::move(config), settings,
            std::move(content), nullptr, debug_device, {}, std::nullopt,
            presentation_mode, true, mesh_config);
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

    [[nodiscard]] static runtime::RenderTextureHandle CanonicalViewerSurfaceTexture(
        const OmegaApp& app) noexcept
    {
        return app.canonical_viewer_surface_texture_;
    }

    [[nodiscard]] static runtime::RenderTextureHandle CanonicalViewerHudTexture(
        const OmegaApp& app) noexcept
    {
        return app.canonical_viewer_hud_texture_;
    }

    [[nodiscard]] static runtime::RenderTextureHandle DiagnosticActorMarkerTexture(
        const OmegaApp& app) noexcept
    {
        return app.diagnostic_actor_marker_texture_;
    }

    [[nodiscard]] static std::uint64_t CanonicalViewerHudUpdateCount(
        const OmegaApp& app) noexcept
    {
        return app.canonical_viewer_hud_update_count_;
    }

    [[nodiscard]] static std::string_view CanonicalViewerHudLastText(
        const OmegaApp& app) noexcept
    {
        return app.telemetry_and_panel_state_
            ? std::string_view{
                  app.telemetry_and_panel_state_->canonical_viewer_hud_last_text}
            : std::string_view{};
    }

    static void RefreshCanonicalViewerHud(OmegaApp& app) noexcept
    {
        app.RefreshCanonicalLevelViewerHud();
    }

    [[nodiscard]] static const runtime::RenderMeshDrawList& ActiveMeshDrawList(
        const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndMeshDrawList();
    }

    [[nodiscard]] static const runtime::RenderDrawList& ActiveOverlayDrawList(
        const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndDrawList();
    }

    static void SetFrontEndMode(OmegaApp& app, const FrontEndMode mode) noexcept
    {
        app.front_end_state_.mode = mode;
    }

    [[nodiscard]] static std::expected<
        std::vector<runtime::RenderClearColorRgba8>, std::string>
    CaptureCurrentFrame(OmegaApp& app)
    {
        if (!app.host_)
            return std::unexpected(std::string{"GPU host is unavailable"});
        auto packet = std::make_unique<runtime::RenderFramePacket>();
        packet->rendered_frame_index = 0U;
        packet->completed_simulation_steps = 0U;
        packet->simulated_time = std::chrono::nanoseconds::zero();
        packet->alive_entities = 1U;
        packet->clear_color = runtime::kDefaultRenderClearColor;
        packet->draw_list = app.CurrentFrontEndDrawList();
        packet->mesh_draw_list = app.CurrentFrontEndMeshDrawList();
        return app.host_->CaptureFrameRgba8(*packet);
    }

    static void ReleaseDiagnosticScene(OmegaApp& app) noexcept
    {
        app.ReleaseDiagnosticScenePresentation();
    }

    [[nodiscard]] static std::optional<runtime::RenderMeshHandle>
    FirstResidentEnvironmentMeshHandle(const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            app.diagnostic_scene_presentation_->mesh_count == 0U)
            return std::nullopt;
        return app.diagnostic_scene_presentation_->mesh_handles[0U];
    }

    [[nodiscard]] static bool HasRasterMode(
        const OmegaApp& app, const runtime::RenderMeshRasterMode expected) noexcept
    {
        if (!app.diagnostic_scene_presentation_)
            return false;
        const auto commands =
            app.diagnostic_scene_presentation_->environment_draw_list.commands();
        if (commands.empty())
            return false;
        for (const auto& cmd : commands)
        {
            if (cmd.raster_mode != expected)
                return false;
        }
        return true;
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
            static_cast<std::byte>(static_cast<std::uint8_t>(0x21U + index));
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

class GeneratedCanonicalViewerTree final
{
public:
    GeneratedCanonicalViewerTree()
    {
        static std::atomic<std::uint64_t> next{0U};
        const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        root_ = std::filesystem::temp_directory_path() /
                ("omega-canonical-viewer-app-" + std::to_string(stamp) + "-" +
                    std::to_string(next.fetch_add(1U)));
        std::error_code error;
        std::filesystem::create_directories(root_ / "GAMEDATA" / "TEST", error);
        const std::vector<std::byte> texture =
            MakeFixtureDirectTdx(24U, 0x01U, 0x01U, 3U);
        const std::vector<std::byte> hog = MakeFixtureHog("A_READY.TDX", texture);
        ready_ = !error &&
                 WriteFixtureText(root_ / "SYSTEM.CNF",
                     "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n") &&
                 WriteFixtureText(root_ / "SCUS_972.64", "synthetic placeholder") &&
                 WriteFixtureBytes(root_ / "GAMEDATA" / "TEST" / "TEX.HOG", hog);
    }

    ~GeneratedCanonicalViewerTree()
    {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
    }

    GeneratedCanonicalViewerTree(const GeneratedCanonicalViewerTree&) = delete;
    GeneratedCanonicalViewerTree& operator=(const GeneratedCanonicalViewerTree&) = delete;

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }

private:
    std::filesystem::path root_;
    bool ready_ = false;
};

[[nodiscard]] std::expected<omega::runtime::ContentStartupState, std::string>
BuildPagedCanonicalLevelContent(const GeneratedCanonicalViewerTree& tree)
{
    auto opened = omega::content::GameDataService::Open({.root = tree.root()});
    if (!opened)
        return std::unexpected("synthetic game-data open failed");

    omega::runtime::ContentStartupState state;
    state.game_data.emplace(std::move(*opened));
    omega::asset::LevelManifestIR manifest;
    manifest.data_hog_source = omega::asset::SourceLocator{
        .game_path = "GAMEDATA/TEST/UNUSED.HOG", .hog_entries = {}};
    manifest.texture_sources = {omega::asset::SourceLocator{
        .game_path = "GAMEDATA/TEST/TEX.HOG", .hog_entries = {}}};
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
            std::byte{8U}, std::byte{12U}, std::byte{24U}, std::byte{255U},
            std::byte{8U}, std::byte{12U}, std::byte{24U}, std::byte{255U},
            std::byte{8U}, std::byte{12U}, std::byte{24U}, std::byte{255U},
            std::byte{8U}, std::byte{12U}, std::byte{24U}, std::byte{255U},
        },
    });

    // 65 renderable cells + 2 empty interleaved cells = 67 source cells -> 2 pages (63 + 2).
    // Page 0 cells occupy the left/lower region; page 1 cells form two large distinct quads
    // on the right/upper region so page switches and camera orbits alter offscreen pixels cleanly.
    auto& cells = state.level_content->spatial.terrain_cells;
    cells.reserve(67U);
    std::uint32_t renderable_created = 0U;
    for (std::uint32_t ordinal = 0U; ordinal < 67U; ++ordinal)
    {
        if (ordinal == 5U || ordinal == 64U)
        {
            cells.push_back(omega::asset::SpatialMeshIR{});
            continue;
        }
        if (renderable_created < 63U)
        {
            const float row = static_cast<float>(renderable_created / 9U);
            const float col = static_cast<float>(renderable_created % 9U);
            const float x0 = -100.0F + col * 10.0F;
            const float y0 = -100.0F + row * 12.0F;
            const float z0 = -20.0F + row * 4.0F;
            cells.push_back(omega::asset::SpatialMeshIR{
                .vertices = {
                    {.x = x0, .y = y0, .z = z0},
                    {.x = x0 + 8.0F, .y = y0, .z = z0},
                    {.x = x0 + 8.0F, .y = y0 + 10.0F, .z = z0 + 6.0F},
                    {.x = x0, .y = y0 + 10.0F, .z = z0 + 6.0F},
                },
                .triangles = {
                    {.vertex_indices = {0U, 1U, 2U}},
                    {.vertex_indices = {0U, 2U, 3U}},
                },
            });
        }
        else
        {
            const float idx = static_cast<float>(renderable_created - 63U);
            const float x0 = 20.0F + idx * 40.0F;
            const float y0 = 20.0F;
            const float z0 = 25.0F + idx * 15.0F;
            cells.push_back(omega::asset::SpatialMeshIR{
                .vertices = {
                    {.x = x0, .y = y0, .z = z0},
                    {.x = x0 + 35.0F, .y = y0, .z = z0},
                    {.x = x0 + 35.0F, .y = y0 + 70.0F, .z = z0 + 20.0F},
                    {.x = x0, .y = y0 + 70.0F, .z = z0 + 20.0F},
                },
                .triangles = {
                    {.vertex_indices = {0U, 1U, 2U}},
                    {.vertex_indices = {0U, 2U, 3U}},
                },
            });
        }
        ++renderable_created;
    }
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

[[nodiscard]] std::uint32_t MeasureHudTextWidthPx(
    const std::string_view text) noexcept
{
    std::uint32_t width = 4U;
    for (const char ch : text)
        width += (ch == ' ') ? 4U : 6U;
    return width;
}
} // namespace

int main()
{
    using Access = omega::app::detail::OmegaAppTestAccess;

    GeneratedCanonicalViewerTree tree;
    Check(tree.ready(), "synthetic canonical viewer content tree initializes");
    if (!tree.ready())
        return 1;

    auto base_config = omega::runtime::ParseConfigText("");
    Check(base_config.has_value(), "empty runtime configuration parses");
    if (!base_config)
        return 1;
    auto resolved_settings = omega::runtime::ResolveRuntimeSettings(*base_config);
    Check(resolved_settings.has_value(), "runtime settings resolve");
    if (!resolved_settings)
        return 1;
    const omega::runtime::RuntimeSettings settings = *resolved_settings;

    // 1. RetailRequired isolation: canonical level viewer MUST fail closed under RetailRequired.
    {
        auto content = BuildPagedCanonicalLevelContent(tree);
        auto config = omega::runtime::ParseConfigText("");
        Check(content && config, "retail-isolation fixture prepares");
        if (content && config)
        {
            auto rejected = Access::CreateCanonicalViewer(
                std::move(*config), settings, std::move(*content), false,
                omega::runtime::FrontEndPresentationMode::RetailRequired);
            Check(!rejected &&
                      rejected.error() ==
                          "canonical level viewer requires developer diagnostics",
                  "RetailRequired rejects canonical level viewer fail-closed");
        }
    }

    // 2. Main >63-cell (65 renderable + 2 empty = 67 -> 2 pages: 63+2) lifecycle:
    //    page switching 0->1->0, MeshSnapshot residency, camera orbit/zoom/wireframe/reset,
    //    deterministic offscreen readback, menu isolation, keyboard controls, and clean teardown.
    {
        auto content = BuildPagedCanonicalLevelContent(tree);
        auto config = omega::runtime::ParseConfigText("");
        Check(content && config, "67-cell canonical viewer fixture prepares");
        if (content && config)
        {
            auto created_app = Access::CreateCanonicalViewer(
                std::move(*config), settings, std::move(*content), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created_app.has_value(),
                  "DeveloperDiagnostics creates canonical level viewer app for 67-cell level");
            if (created_app)
            {
                auto app = std::move(*created_app);
                Check(app.canonical_level_viewer_active(),
                      "canonical level viewer reports active");

                // Defense-in-depth: RunWithCapture fails closed.
                Check(!app.RunWithCapture(1),
                      "RunWithCapture fails closed when canonical level viewer is enabled");

                const auto accounting0 = app.canonical_level_viewer_accounting();
                Check(accounting0 &&
                          accounting0->total_source_cells == 67U &&
                          accounting0->renderable_cells == 65U &&
                          accounting0->non_renderable_cells == 2U &&
                          accounting0->page_count == 2U &&
                          accounting0->active_page_index == 0U &&
                          accounting0->active_page_mesh_count == 63U,
                      "initial page 0 accounting reports 67 total = 65 renderable + 2 empty across 2 pages (63 + 2)");

                const auto snap0 = Access::HostMeshSnapshot(app);
                const auto gpu_host0 = Access::HostGpuSnapshot(app);
                Check(snap0.resident_slots == 64U && snap0.reserved_slots == 0U &&
                          snap0.resident_uvs == 378U &&
                          Access::CanonicalViewerSurfaceTexture(app).valid() &&
                          Access::CanonicalViewerHudTexture(app).valid(),
                      "page 0 holds exact 64 resident meshes (63 box-projected UV cells = 378 UVs + 1 actor) plus shaded surface and HUD textures");

                // Menu isolation across Title, AgentCreation, Profiles, Characters, BriefingRoom.
                for (const auto mode : {
                         omega::app::FrontEndMode::Title,
                         omega::app::FrontEndMode::AgentCreation,
                         omega::app::FrontEndMode::Profiles,
                         omega::app::FrontEndMode::Characters,
                         omega::app::FrontEndMode::BriefingRoom,
                     })
                {
                    Access::SetFrontEndMode(app, mode);
                    Check(Access::ActiveMeshDrawList(app).empty(),
                          "menu modes never emit canonical level mesh draw commands");
                }

                // Keyboard isolation in Title: pushing ']' and 'V' in Title must not mutate viewer.
                Access::SetFrontEndMode(app, omega::app::FrontEndMode::Title);
                Check(PushKey(SDL_SCANCODE_RIGHTBRACKET, true) &&
                          PushKey(SDL_SCANCODE_V, true),
                      "Title keyboard isolation events enqueue");
                auto title_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_RIGHTBRACKET, false) &&
                          PushKey(SDL_SCANCODE_V, false),
                      "Title keyboard isolation key-ups enqueue");
                Check(title_run.has_value() &&
                          app.canonical_level_viewer_accounting()->active_page_index == 0U &&
                          app.canonical_level_viewer_camera_control()->raster_mode ==
                              omega::runtime::RenderMeshRasterMode::Fill,
                      "viewer hotkeys in Title leave active page and raster mode untouched");

                // Enter DiagnosticPlay and verify deterministic offscreen CaptureFrameRgba8.
                auto play_run = app.Run(1, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                Check(play_run.has_value() &&
                          app.front_end_state().mode ==
                              omega::app::FrontEndMode::DiagnosticPlay,
                      "ProjectDiagnosticPlay enters DiagnosticPlay mode");
                const auto& page0_mesh_list = Access::ActiveMeshDrawList(app);
                const auto& page0_overlay = Access::ActiveOverlayDrawList(app);
                Check(page0_mesh_list.size() == 64U &&
                          page0_mesh_list.commands()[0U].texture ==
                              Access::CanonicalViewerSurfaceTexture(app),
                      "DiagnosticPlay emits all 64 mesh commands for page 0 with shaded architectural surface texture in Fill mode");
                Check(page0_overlay.size() == 1U &&
                          page0_overlay.commands()[0U].texture ==
                              Access::CanonicalViewerHudTexture(app) &&
                          page0_overlay.commands()[0U].texture !=
                              Access::DiagnosticActorMarkerTexture(app),
                      "canonical level viewer overlays only its project-authored 2D HUD banner and suppresses legacy magenta 2D markers");

                auto frame_page0 = Access::CaptureCurrentFrame(app);
                Check(frame_page0 && !frame_page0->empty() &&
                          CountNonClearPixels(*frame_page0) > 0U,
                      "offscreen capture of page 0 renders non-empty canonical geometry");

                // Switch page 0 -> 1.
                auto to_page1 = app.SelectCanonicalLevelPage(1U);
                Check(to_page1.has_value(), "SelectCanonicalLevelPage(1) succeeds");
                const auto accounting1 = app.canonical_level_viewer_accounting();
                const auto snap1 = Access::HostMeshSnapshot(app);
                const auto gpu_host1 = Access::HostGpuSnapshot(app);
                Check(accounting1 && accounting1->active_page_index == 1U &&
                          accounting1->active_page_mesh_count == 2U &&
                          snap1.resident_slots == 3U && snap1.reserved_slots == 0U &&
                          snap1.resident_uvs == 12U &&
                          gpu_host1.textures.resident_slots ==
                              gpu_host0.textures.resident_slots &&
                          Access::CanonicalViewerHudUpdateCount(app) == 1U &&
                          Access::ActiveMeshDrawList(app).size() == 3U,
                      "page 1 holds exact 3 resident meshes (2 box-projected cells = 12 UVs + 1 actor), updates HUD in-place, and leaks 0 textures");

                auto frame_page1 = Access::CaptureCurrentFrame(app);
                Check(frame_page1 && !frame_page1->empty() &&
                          CountNonClearPixels(*frame_page1) > 0U &&
                          frame_page0 && *frame_page1 != *frame_page0,
                      "offscreen capture of page 1 is non-empty and differs from page 0");

                // Out-of-range page selection fails closed and preserves page 1.
                Check(!app.SelectCanonicalLevelPage(2U) &&
                          app.canonical_level_viewer_accounting()->active_page_index == 1U &&
                          Access::HostMeshSnapshot(app).resident_slots == 3U,
                      "out-of-range SelectCanonicalLevelPage fails closed preserving page 1");

                // Step +1 wraps page 1 -> 0.
                auto wrapped = app.StepCanonicalLevelPage(1);
                const auto snap_back0 = Access::HostMeshSnapshot(app);
                Check(wrapped && *wrapped == 0U &&
                          app.canonical_level_viewer_accounting()->active_page_index == 0U &&
                          snap_back0.resident_slots == 64U &&
                          snap_back0.reserved_slots == 0U,
                      "StepCanonicalLevelPage(+1) wraps 1->0 and restores 64 resident meshes");

                // Capture fresh page-0 baseline after 0->1->0 wrap-back and record first mesh
                // handle to prove orbit/zoom updates draw transforms without re-uploading meshes.
                auto frame_after_wrap0 = Access::CaptureCurrentFrame(app);
                const auto handle_before_orbit =
                    Access::FirstResidentEnvironmentMeshHandle(app);
                Check(frame_after_wrap0 && !frame_after_wrap0->empty() &&
                          handle_before_orbit.has_value() && handle_before_orbit->valid(),
                      "fresh page-0 baseline captured after wrap-back with valid mesh handle");

                // Camera orbit + zoom + wireframe updates: allocation-free, zero re-uploads,
                // visible change in offscreen CaptureFrameRgba8.
                auto orbited = app.ApplyCanonicalLevelViewerCameraDelta(
                    omega::runtime::CanonicalLevelViewerCameraDelta{
                        .yaw_delta_radians = 0.85F,
                        .pitch_delta_radians = 0.45F,
                        .zoom_factor = 1.4F,
                    });
                const auto snap_after_orbit = Access::HostMeshSnapshot(app);
                Check(orbited.has_value() &&
                          snap_after_orbit.resident_slots == 64U &&
                          snap_after_orbit.reserved_slots == 0U &&
                          Access::FirstResidentEnvironmentMeshHandle(app) == handle_before_orbit,
                      "camera orbit/zoom updates draw list without re-uploading meshes");

                auto frame_orbited = Access::CaptureCurrentFrame(app);
                Check(frame_orbited && !frame_orbited->empty() &&
                          CountNonClearPixels(*frame_orbited) > 0U &&
                          frame_after_wrap0 && *frame_orbited != *frame_after_wrap0,
                      "offscreen capture after camera orbit/zoom differs from fresh page-0 framing");

                // Toggle wireframe raster mode: clears surface texture for clean wireframe
                // and updates the 2D HUD banner in-place (WIRE OFF -> WIRE ON).
                const std::uint64_t hud_updates_before_wire =
                    Access::CanonicalViewerHudUpdateCount(app);
                auto wire = app.ApplyCanonicalLevelViewerCameraDelta(
                    {.toggle_raster_mode = true});
                Check(wire.has_value() &&
                          app.canonical_level_viewer_camera_control()->raster_mode ==
                              omega::runtime::RenderMeshRasterMode::Wireframe &&
                          Access::HasRasterMode(
                              app, omega::runtime::RenderMeshRasterMode::Wireframe) &&
                          !Access::ActiveMeshDrawList(app).commands()[0U].texture.valid() &&
                          Access::CanonicalViewerHudUpdateCount(app) ==
                              hud_updates_before_wire + 1U,
                      "wireframe toggle updates camera control, clears surface texture, and refreshes HUD banner in-place");
                auto frame_wire = Access::CaptureCurrentFrame(app);
                Check(frame_wire && !frame_wire->empty(),
                      "offscreen capture succeeds in wireframe raster mode");

                // Invalid camera delta fails closed preserving wireframe & orbit state.
                const auto control_before_bad = app.canonical_level_viewer_camera_control();
                Check(!app.ApplyCanonicalLevelViewerCameraDelta(
                          {.zoom_factor = -1.0F}) &&
                          app.canonical_level_viewer_camera_control() == control_before_bad,
                      "invalid camera delta fails closed without mutating viewer control");

                // Reset camera back to identity Fill.
                auto reset = app.ApplyCanonicalLevelViewerCameraDelta({.reset = true});
                Check(reset.has_value() &&
                          app.canonical_level_viewer_camera_control() ==
                              omega::runtime::CanonicalLevelViewerCameraControl{} &&
                          Access::HasRasterMode(
                              app, omega::runtime::RenderMeshRasterMode::Fill),
                      "camera reset restores identity Fill control");

                // Interactive DiagnosticPlay keyboard controls: ']' steps page 0->1, 'V' toggles wireframe.
                Check(PushKey(SDL_SCANCODE_RIGHTBRACKET, true) &&
                          PushKey(SDL_SCANCODE_V, true),
                      "DiagnosticPlay viewer hotkeys enqueue");
                auto hotkeys_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_RIGHTBRACKET, false) &&
                          PushKey(SDL_SCANCODE_V, false),
                      "DiagnosticPlay viewer hotkey releases enqueue");
                Check(hotkeys_run.has_value() &&
                          app.canonical_level_viewer_accounting()->active_page_index == 1U &&
                          app.canonical_level_viewer_camera_control()->raster_mode ==
                              omega::runtime::RenderMeshRasterMode::Wireframe &&
                          Access::HostMeshSnapshot(app).resident_slots == 3U &&
                          Access::ActiveOverlayDrawList(app).size() == 1U &&
                          Access::ActiveOverlayDrawList(app).commands()[0U].texture ==
                              Access::CanonicalViewerHudTexture(app),
                      "DiagnosticPlay hotkeys switch page and toggle wireframe live with project HUD banner and zero legacy magenta overlay");

                // Clean teardown check: releasing presentation leaves 0 resident meshes
                // and releases both canonical viewer surface + HUD textures.
                Access::ReleaseDiagnosticScene(app);
                const auto snap_teardown = Access::HostMeshSnapshot(app);
                const auto gpu_host_teardown = Access::HostGpuSnapshot(app);
                Check(snap_teardown.resident_slots == 0U &&
                          snap_teardown.reserved_slots == 0U &&
                          gpu_host_teardown.textures.resident_slots + 2U ==
                              gpu_host0.textures.resident_slots,
                      "teardown releases every canonical level mesh plus both surface and HUD textures with 0 resident leaks");
            }
        }
    }

    // 3. Transactional rollback on GPU upload failure during page switch:
    //    slot_capacity = 65 holds page 0 (64 slots), leaving only 1 free slot for page 1 (needs 3).
    //    Upload of page 1 fails after 1 mesh; rollback frees that 1 mesh and keeps page 0 intact!
    {
        auto content = BuildPagedCanonicalLevelContent(tree);
        auto config = omega::runtime::ParseConfigText("");
        Check(content && config, "transactional rollback fixture prepares");
        if (content && config)
        {
            const omega::runtime::RenderMeshPoolConfig tight_mesh_pool{
                .slot_capacity = 65U,
            };
            auto created_app = Access::CreateCanonicalViewer(
                std::move(*config), settings, std::move(*content), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                tight_mesh_pool);
            Check(created_app.has_value(),
                  "tight-pool canonical viewer starts on page 0 (64/65 slots)");
            if (created_app)
            {
                auto app = std::move(*created_app);
                const auto handle_before = Access::FirstResidentEnvironmentMeshHandle(app);
                const auto snap_before = Access::HostMeshSnapshot(app);
                Check(handle_before && handle_before->valid() &&
                          snap_before.resident_slots == 64U &&
                          snap_before.free_slots == 1U,
                      "page 0 occupies 64/65 slots before attempted page 1 switch");

                auto failed_switch = app.SelectCanonicalLevelPage(1U);
                const auto snap_after = Access::HostMeshSnapshot(app);
                const auto handle_after = Access::FirstResidentEnvironmentMeshHandle(app);
                Check(!failed_switch &&
                          app.canonical_level_viewer_accounting()->active_page_index == 0U &&
                          snap_after.resident_slots == 64U &&
                          snap_after.reserved_slots == 0U &&
                          snap_after.free_slots == 1U &&
                          handle_after == handle_before,
                      "failed page switch rolls back partial uploads and keeps page 0 intact with zero leaks");

                Access::ReleaseDiagnosticScene(app);
                const auto snap_clean = Access::HostMeshSnapshot(app);
                Check(snap_clean.resident_slots == 0U &&
                          snap_clean.reserved_slots == 0U &&
                          snap_clean.free_slots == 65U,
                      "tight-pool teardown returns all 65 slots to free");
            }
        }
    }

    // 4. Canonical level viewer without loaded level content fails closed instead of silently no-oping.
    {
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "no-level canonical viewer config parses");
        if (config)
        {
            auto rejected = Access::CreateCanonicalViewer(
                std::move(*config), settings, omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {});
            Check(!rejected.has_value() &&
                      rejected.error().find("requires loaded level content") != std::string::npos,
                  "canonical level viewer fails closed when no level content is loaded");
        }
    }

    // 5. Wave 11 M8 FrameTimeTracker & F3 telemetry HUD overlay in --canonical-level-view.
    {
        auto content = BuildPagedCanonicalLevelContent(tree);
        auto config = omega::runtime::ParseConfigText("");
        Check(content && config, "telemetry HUD canonical viewer fixture prepares");
        if (content && config)
        {
            auto created_app = Access::CreateCanonicalViewer(
                std::move(*config), settings, std::move(*content), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created_app.has_value(),
                  "DeveloperDiagnostics creates canonical level viewer for telemetry HUD test");
            if (created_app)
            {
                auto app = std::move(*created_app);
                const auto gpu_host0 = Access::HostGpuSnapshot(app);
                Check(!app.telemetry_hud_enabled() &&
                          app.frame_time_snapshot().total_frames_recorded == 0U,
                      "canonical level viewer telemetry HUD starts disabled with 0 frames recorded");

                // F3 in Title mode must respect menu isolation.
                Access::SetFrontEndMode(app, omega::app::FrontEndMode::Title);
                Check(PushKey(SDL_SCANCODE_F3, true), "Title F3 keydown enqueues");
                auto title_f3_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_F3, false), "Title F3 keyup enqueues");
                Check(title_f3_run.has_value() && !app.telemetry_hud_enabled() &&
                          app.frame_time_snapshot().total_frames_recorded == 1U,
                      "F3 in Title leaves telemetry HUD off while recording rendered frame");

                // Enter DiagnosticPlay and render 3 frames -> FrameTimeTracker records >= 4 frames.
                auto play_run = app.Run(3, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                const auto ft = app.frame_time_snapshot();
                Check(play_run.has_value() && play_run->rendered_frames == 3 &&
                          ft.total_frames_recorded >= 4U && ft.sample_count >= 4U &&
                          ft.avg_ms > 0.0 && ft.fps_avg > 0.0,
                      "canonical level viewer records rendered frame times into FrameTimeTracker");

                // Toggle telemetry HUD ON -> updates canonical HUD banner in-place with compact F3 FT/AVG/P99/FPS <= 448px.
                const std::uint64_t updates_before_toggle =
                    Access::CanonicalViewerHudUpdateCount(app);
                const bool toggled_on = app.ToggleTelemetryHud();
                const std::string_view banner_on =
                    Access::CanonicalViewerHudLastText(app);
                const std::uint64_t updates_after_toggle =
                    Access::CanonicalViewerHudUpdateCount(app);
                Check(toggled_on && app.telemetry_hud_enabled() &&
                          updates_after_toggle == updates_before_toggle + 1U &&
                          banner_on.find("F3 P1/2 M63 ") == 0U &&
                          banner_on.find("FT ") != std::string_view::npos &&
                          banner_on.find("AVG ") != std::string_view::npos &&
                          banner_on.find("P99 ") != std::string_view::npos &&
                          banner_on.find("FPS") != std::string_view::npos &&
                          MeasureHudTextWidthPx(banner_on) <= 448U,
                      "ToggleTelemetryHud updates canonical viewer HUD banner with compact F3 FT/AVG/P99/FPS strictly <= 448px");

                // Unchanged telemetry banner must hit canonical_viewer_hud_last_text cache without redundant GPU upload.
                Access::RefreshCanonicalViewerHud(app);
                Check(Access::CanonicalViewerHudUpdateCount(app) == updates_after_toggle,
                      "unchanged canonical viewer F3 telemetry banner hits text cache without redundant GPU re-upload");

                // Interactive F3 in DiagnosticPlay toggles telemetry HUD off cleanly.
                Check(PushKey(SDL_SCANCODE_F3, true), "DiagnosticPlay F3 off keydown enqueues");
                auto f3_off_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_F3, false), "DiagnosticPlay F3 off keyup enqueues");
                Check(f3_off_run.has_value() && !app.telemetry_hud_enabled() &&
                          Access::CanonicalViewerHudLastText(app).empty() &&
                          app.frame_time_snapshot().total_frames_recorded >= 5U,
                      "interactive F3 in canonical level viewer toggles telemetry HUD off cleanly");

                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          Access::HostGpuSnapshot(app).textures.resident_slots + 2U ==
                              gpu_host0.textures.resident_slots,
                      "telemetry HUD canonical viewer teardown leaks 0 GPU meshes or textures");
            }
        }
    }

    return failures == 0 ? 0 : 1;
}
