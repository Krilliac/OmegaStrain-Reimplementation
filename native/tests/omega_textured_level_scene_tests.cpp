#include "create_agent_framing.h"
#include "support_hand.h"
#include "mounted_draw_budget.h"
#include "ipca_ui_theme.h"
#include "level_details_view.h"
#include "level_scene_framing.h"
#include "omega_app.h"
#include "virtual_pad_fixture.h"
#include "pc_controls_view.h"
#include "pc_debrief_view.h"
#include "pc_pause_menu_view.h"
#include "pc_save_slots_view.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/interchange_exporters.h"
#include "omega/asset/level_ir.h"
#include "omega/content/game_data_service.h"
#include "omega/content/level_render_bridge.h"
#include "omega/content/level_texture_store.h"
#include "omega/frontend_presentation/retail_front_end_frame.h"
#include "omega/persistence/pc_save_slot_store.h"
#include "omega/retail/frontend_tdx_decoder.h"
#include "omega/runtime/config_service.h"
#include "omega/runtime/content_startup.h"
#include "omega/runtime/cooked_sandbox_loader.h"
#include "omega/runtime/launch_options.h"
#include "omega/runtime/render_frame_packet.h"
#include "omega/runtime/render_mesh_draw_list.h"
#include "omega/runtime/runtime_settings.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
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

namespace omega::content::detail
{
struct RetailFrontEndPresentationCapabilityTestAccess final
{
    [[nodiscard]] static RetailFrontEndPresentationCapability Make() noexcept
    {
        return RetailFrontEndPresentationCapability(
            RetailFrontEndPresentationCapability::ConstructionKey{});
    }
};

struct FrontEndScreenBundleTestAccess final
{
    [[nodiscard]] static FrontEndTextureBinding MakeTextureBinding(
        asset::IndexedImageIR image,
        const asset::IndexedImageEncoding sampling_encoding,
        const FrontEndTextureAlphaMode alpha_mode) noexcept
    {
        return FrontEndTextureBinding(std::move(image), sampling_encoding, alpha_mode);
    }

    [[nodiscard]] static FrontEndVisualScope MakeScope(
        asset::FrontendVisualDocumentIR document,
        FrontEndVisualScope::ResourceSet resources,
        FrontEndVisualScope::TextureMap textures)
    {
        return FrontEndVisualScope(
            std::move(document), std::move(resources), std::move(textures));
    }

    [[nodiscard]] static FrontEndScreenBundle MakeTitleBundleWithFonts(
        asset::FrontendWidgetDocumentIR widget_document,
        std::string primary_scope,
        FrontEndScreenBundle::VisualScopeMap visual_scopes,
        FrontEndScreenBundle::FontMap fonts,
        FrontEndScreenBundle::TextureMap font_atlases)
    {
        return FrontEndScreenBundle(FrontEndScreenKey::Title,
            std::move(widget_document), std::move(primary_scope),
            std::move(visual_scopes), std::move(fonts), std::move(font_atlases),
            {}, RetailFrontEndPresentationCapabilityTestAccess::Make());
    }
};
} // namespace omega::content::detail

namespace omega::app::detail
{
struct OmegaAppTestAccess final
{
    [[nodiscard]] static std::expected<OmegaApp, std::string> CreateNonSandbox(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content, const bool debug_device = false,
        const runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        const runtime::RenderTexturePoolConfig texture_config = {},
        const std::optional<runtime::RenderMeshPoolConfig> mesh_config = std::nullopt,
        std::optional<std::filesystem::path> input_profile_path = std::nullopt,
        std::unique_ptr<NativePersistence> persistence = nullptr,
        const SdlGpuPresentationMode gpu_presentation_mode =
            SdlGpuPresentationMode::Windowed)
    {
        return OmegaApp::CreateWithTextureConfig(std::move(config), settings,
            std::move(content), std::move(persistence), debug_device, texture_config, std::nullopt,
            presentation_mode, false, mesh_config, false, std::nullopt, std::nullopt,
            std::nullopt, std::nullopt, std::move(input_profile_path), std::nullopt,
            gpu_presentation_mode);
    }

    [[nodiscard]] static std::expected<OmegaApp, std::string> CreateNonSandboxCooked(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        const runtime::FrontEndPresentationMode presentation_mode,
        runtime::CookedSandboxScene cooked_scene, std::filesystem::path cooked_path)
    {
        return OmegaApp::CreateWithTextureConfig(std::move(config), settings,
            runtime::ContentStartupState{}, nullptr, false, {}, std::nullopt,
            presentation_mode, false, std::nullopt, false, std::move(cooked_scene),
            std::move(cooked_path), std::nullopt, std::nullopt, std::nullopt);
    }

    [[nodiscard]] static std::expected<void, std::string> ApplyCommand(
        OmegaApp& app, const FrontEndCommand command)
    {
        return app.ApplyFrontEndCommand(command);
    }

    [[nodiscard]] static persistence::SaveDatabase* PersistenceDatabase(
        OmegaApp& app) noexcept
    {
        return app.native_persistence_ ? &app.native_persistence_->database() : nullptr;
    }

    [[nodiscard]] static bool HasNonSandboxTacticalRuntime(const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_ != nullptr &&
               app.diagnostic_scene_presentation_->tactical_runtime != nullptr;
    }

    [[nodiscard]] static const TacticalGameplaySession* NonSandboxTacticalSession(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? &app.diagnostic_scene_presentation_->tactical_runtime->session
                   : nullptr;
    }

    [[nodiscard]] static bool HasNonSandboxIsoActorTexture(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app) &&
               app.diagnostic_scene_presentation_->tactical_runtime->iso_actor_texture_handle
                   .valid();
    }

    [[nodiscard]] static std::size_t CountNonSandboxNpcVariantTextures(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return 0U;
        std::size_t count = 0U;
        const auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        for (std::size_t v = 0U; v < rt.npc_actor_variant_count; ++v)
        {
            if (rt.npc_actor_variants[v].actor_gpu.valid())
            {
                for (const runtime::RenderTextureHandle& th :
                     rt.npc_actor_variants[v].actor_gpu.textures)
                {
                    if (th.valid())
                        ++count;
                }
            }
            else if (rt.npc_actor_variants[v].texture_handle.valid())
            {
                ++count;
            }
        }
        return count;
    }

    static void SetNonSandboxPlayerPosition(
        OmegaApp& app, const asset::Float3IR& position) noexcept
    {
        if (HasNonSandboxTacticalRuntime(app))
            app.diagnostic_scene_presentation_->tactical_runtime->session.character.position =
                position;
    }

    [[nodiscard]] static std::optional<asset::SceneCameraIR> ActiveSceneCamera(
        const OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr)
            return std::nullopt;
        return app.diagnostic_scene_presentation_->camera;
    }

    [[nodiscard]] static bool NonSandboxAudioAttached(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app) &&
               app.diagnostic_scene_presentation_->tactical_runtime->audio_attached;
    }

    [[nodiscard]] static std::uint64_t NonSandboxAudioEnqueued(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->audio_enqueued
                   : 0U;
    }

    [[nodiscard]] static std::string NonSandboxActiveLevelCode(const OmegaApp& app)
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->active_level_code
                   : std::string{};
    }

    [[nodiscard]] static std::uint32_t NonSandboxLevelSwitchCount(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->level_switch_count
                   : 0U;
    }

    [[nodiscard]] static std::uint32_t NonSandboxCampaignSaves(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->campaign_progress_saves
                   : 0U;
    }

    [[nodiscard]] static const TacticalMissionWorld* NonSandboxMissionWorld(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->mission_world.get()
                   : nullptr;
    }

    [[nodiscard]] static std::uint32_t NonSandboxMountedAudioClipsLoaded(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->mounted_audio_clips_loaded
                   : 0U;
    }

    [[nodiscard]] static std::uint32_t NonSandboxCheckpointCaptures(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->checkpoint_captures
                   : 0U;
    }

    [[nodiscard]] static std::uint32_t NonSandboxCheckpointRestores(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
                   ? app.diagnostic_scene_presentation_->tactical_runtime->checkpoint_restores
                   : 0U;
    }

    [[nodiscard]] static std::expected<OmegaApp, std::string> CreateSandbox(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content, const bool debug_device = false,
        const runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        std::optional<std::filesystem::path> input_profile_path = std::nullopt)
    {
        return OmegaApp::CreateWithTextureConfig(std::move(config), settings,
            std::move(content), nullptr, debug_device, {}, std::nullopt,
            presentation_mode, false, std::nullopt, true, std::nullopt, std::nullopt,
            std::nullopt, std::nullopt, std::move(input_profile_path));
    }

    static void SetResolvedRuntimeConfigPath(
        OmegaApp& app, std::filesystem::path path)
    {
        if (app.telemetry_and_panel_state_ != nullptr)
            app.telemetry_and_panel_state_->resolved_runtime_config_path = std::move(path);
    }

    [[nodiscard]] static bool HasCaptionStripTexture(const OmegaApp& app) noexcept
    {
        return app.telemetry_and_panel_state_ != nullptr &&
               app.telemetry_and_panel_state_->caption_strip != nullptr &&
               app.telemetry_and_panel_state_->caption_strip->texture.valid();
    }

    [[nodiscard]] static std::string CaptionStripLastLine(const OmegaApp& app)
    {
        if (!HasCaptionStripTexture(app))
            return {};
        return app.telemetry_and_panel_state_->caption_strip->last_line;
    }

    [[nodiscard]] static std::span<const std::byte> CaptionStripPixels(
        const OmegaApp& app) noexcept
    {
        if (!HasCaptionStripTexture(app))
            return {};
        return app.telemetry_and_panel_state_->caption_strip->pixels;
    }

    static void PushSubtitleCue(OmegaApp& app, const runtime::SubtitlePriority priority,
        const std::string_view speaker, const std::string_view text,
        const std::uint32_t duration_ms) noexcept
    {
        app.PushAccessibilityCaption(priority, speaker, text, duration_ms);
    }

    static void AdvanceSubtitlesAndRefresh(OmegaApp& app, const std::uint32_t ms) noexcept
    {
        if (app.telemetry_and_panel_state_ != nullptr)
            app.telemetry_and_panel_state_->subtitle_queue.Advance(ms);
        app.RefreshCaptionStrip();
    }

    [[nodiscard]] static std::span<const std::byte> SandboxHudPixels(
        const OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr ||
            !app.diagnostic_scene_presentation_->sandbox.has_value())
        {
            return {};
        }
        return app.diagnostic_scene_presentation_->sandbox->hud_pixels;
    }

    [[nodiscard]] static const runtime::RenderDrawList* SandboxHudDrawList(
        const OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr ||
            !app.diagnostic_scene_presentation_->sandbox.has_value())
        {
            return nullptr;
        }
        return &app.diagnostic_scene_presentation_->sandbox->hud_draw_list;
    }

    [[nodiscard]] static std::expected<void, std::string> AdoptLevelContent(
        OmegaApp& app, runtime::ContentStartupState content)
    {
        return app.AdoptLevelContent(
            std::make_unique<runtime::ContentStartupState>(std::move(content)));
    }

    [[nodiscard]] static GpuHostSnapshot HostGpuSnapshot(const OmegaApp& app) noexcept
    {
        return app.host_ ? app.host_->Snapshot() : GpuHostSnapshot{};
    }

    [[nodiscard]] static std::uint64_t AvailableTextureBytes(const OmegaApp& app) noexcept
    {
        return app.host_ ? app.host_->AvailableTextureBytes() : 0ULL;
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

    [[nodiscard]] static const runtime::RenderDrawList& ActiveOverlayDrawList(
        const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndDrawList();
    }

    [[nodiscard]] static runtime::RenderClearColorRgba8 ActiveClearColor(
        const OmegaApp& app) noexcept
    {
        return app.CurrentRenderClearColor();
    }

    [[nodiscard]] static bool HasSandboxState(const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_ != nullptr &&
               app.diagnostic_scene_presentation_->sandbox.has_value();
    }

    [[nodiscard]] static bool HasActorMesh(const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_ != nullptr &&
               app.diagnostic_scene_presentation_->actor_mesh_handle.valid();
    }

    [[nodiscard]] static bool PcControlsOpen(const OmegaApp& app) noexcept
    {
        return app.telemetry_and_panel_state_ != nullptr &&
               app.telemetry_and_panel_state_->pc_controls != nullptr;
    }

    [[nodiscard]] static std::size_t PcControlsPage(const OmegaApp& app) noexcept
    {
        return PcControlsOpen(app) ? app.telemetry_and_panel_state_->pc_controls->page : 0U;
    }

    [[nodiscard]] static runtime::InputTuningProfile ActiveInputTuning(
        const OmegaApp& app) noexcept
    {
        return app.sdl_input_ ? app.sdl_input_->InputTuning() : runtime::InputTuningProfile{};
    }

    [[nodiscard]] static std::size_t LevelTextureCount(const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_ != nullptr
                   ? app.diagnostic_scene_presentation_->level_texture_handles.size()
                   : 0U;
    }

    [[nodiscard]] static std::uint32_t TexturedDrawCount(const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_ != nullptr
                   ? app.diagnostic_scene_presentation_->textured_draw_count
                   : 0U;
    }

    [[nodiscard]] static std::uint32_t LevelMipTextureCount(const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_ != nullptr
                   ? app.diagnostic_scene_presentation_->level_mip_texture_count
                   : 0U;
    }

    [[nodiscard]] static std::uint32_t LevelFallbackBatchCount(const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_ != nullptr
                   ? app.diagnostic_scene_presentation_->level_fallback_batch_count
                   : 0U;
    }

    [[nodiscard]] static asset::SceneCameraIR SceneCamera(const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_ != nullptr
                   ? app.diagnostic_scene_presentation_->camera
                   : asset::SceneCameraIR{};
    }

    [[nodiscard]] static std::pair<std::size_t, std::size_t> InputBindingCounts(
        const OmegaApp& app) noexcept
    {
        if (!app.input_)
            return {0U, 0U};
        return {
            app.input_->bindings().bindings().size(),
            app.input_->bindings().actions().size(),
        };
    }

    [[nodiscard]] static constexpr std::size_t MaximumLevelTextures() noexcept
    {
        return OmegaApp::Sandbox3DState::kMaximumSandboxLevelTextures;
    }

    static void SetNextRunElapsedOverride(
        OmegaApp& app, const std::chrono::nanoseconds elapsed) noexcept
    {
        app.next_run_elapsed_override_for_testing_ = elapsed;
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
        packet->clear_color = app.CurrentRenderClearColor();
        packet->draw_list = app.CurrentFrontEndDrawList();
        packet->mesh_draw_list = app.CurrentFrontEndMeshDrawList();
        return app.host_->CaptureFrameRgba8(*packet);
    }

    [[nodiscard]] static std::expected<std::vector<std::uint8_t>, std::string>
    CaptureCurrentScaledFrame(
        OmegaApp& app, const std::uint32_t width, const std::uint32_t height)
    {
        if (!app.host_)
            return std::unexpected(std::string{"GPU host is unavailable"});
        auto packet = std::make_unique<runtime::RenderFramePacket>();
        packet->rendered_frame_index = 0U;
        packet->completed_simulation_steps = 0U;
        packet->simulated_time = std::chrono::nanoseconds::zero();
        packet->alive_entities = 1U;
        packet->clear_color = app.CurrentRenderClearColor();
        packet->draw_list = app.CurrentFrontEndDrawList();
        packet->mesh_draw_list = app.CurrentFrontEndMeshDrawList();
        return app.host_->CaptureScaledFrameRgba8(*packet, width, height);
    }

    static void ReleaseDiagnosticScene(OmegaApp& app) noexcept
    {
        app.ReleaseDiagnosticScenePresentation();
    }

    static void ClickNextMission(OmegaApp& app) noexcept
    {
        app.HandleNonSandboxDebriefMouseClick(PreviewPointerSample{
            .position = {.x = 160U * runtime::kNormalizedInputExtent / 640U,
                         .y = 390U * runtime::kNormalizedInputExtent / 448U},
            .width_pixels = 640U, .height_pixels = 448U, .pressed = true});
    }

    static void TriggerNonSandboxDebrief(OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ != nullptr &&
            app.diagnostic_scene_presentation_->tactical_runtime != nullptr)
        {
            app.diagnostic_scene_presentation_->tactical_runtime->mission_debrief_open = true;
            app.RefreshNonSandboxHudStrip(*app.diagnostic_scene_presentation_);
        }
    }

    [[nodiscard]] static std::uint32_t NonSandboxCollectedPickups(const OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr ||
            app.diagnostic_scene_presentation_->tactical_runtime == nullptr ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->tactical_runtime->mission_world
            ->collected_pickup_count();
    }

    [[nodiscard]] static std::size_t NonSandboxSubtitleNextIndex(const OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr ||
            app.diagnostic_scene_presentation_->tactical_runtime == nullptr)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->tactical_runtime->next_subtitle_index;
    }

    [[nodiscard]] static bool ExerciseCreateAgentTurntable(
        OmegaApp& app, const bool expect_hair = false) noexcept
    {
        if (!app.host_)
            return false;
        std::array<std::byte, 4U * 4U * 4U> px{};
        for (std::size_t i = 0U; i < px.size(); i += 4U)
            px[i + 3U] = std::byte{255U};
        auto uploaded = app.host_->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
            .width = 4U,
            .height = 4U,
            .pixels = px,
        });
        if (!uploaded)
            return false;
        const runtime::RenderTextureHandle saved_tex = app.retail_front_end_texture_;
        const bool saved_tex_valid = app.retail_front_end_texture_valid_;
        const bool saved_ready = app.retail_front_end_ready_;
        const auto saved_draw = app.retail_front_end_draw_list_;
        const auto saved_nav = app.retail_nav_;
        const auto saved_composed = app.retail_composed_nav_;
        const auto saved_mode = app.front_end_state_.mode;

        const std::array<runtime::RenderTextureBlitCommand, 1U> full{{
            runtime::RenderTextureBlitCommand{
                .texture = *uploaded,
                .source = {0U, 0U, runtime::kNormalizedRenderExtent, runtime::kNormalizedRenderExtent},
                .destination = {0U, 0U, runtime::kNormalizedRenderExtent, runtime::kNormalizedRenderExtent},
            },
        }};
        auto full_list = runtime::RenderDrawList::Create(full);
        if (!full_list)
        {
            static_cast<void>(app.host_->ReleaseTexture(*uploaded));
            return false;
        }

        app.retail_front_end_texture_ = *uploaded;
        app.retail_front_end_texture_valid_ = true;
        app.retail_front_end_draw_list_ = std::move(*full_list);
        app.retail_front_end_ready_ = true;
        app.front_end_state_.mode = FrontEndMode::Main;
        app.retail_nav_ = {.screen = content::FrontEndScreenKey::CreateAgent, .selected = 0U};
        app.retail_composed_nav_ = app.retail_nav_;

        const std::size_t meshes_before = app.host_->MeshSnapshot().resident_slots;
        const std::size_t tex_before = app.host_->Snapshot().textures.resident_slots;
        app.UpdateCreateAgentTurntable(0.016F, 0.25F);
        const bool active_v0 = app.CreateAgentTurntableActive();
        const auto& front_cmds = app.CurrentFrontEndDrawList().commands();
        const std::size_t strip_count = front_cmds.size();
        constexpr auto kFull = runtime::kNormalizedRenderExtent;
        const bool pill_cmd_ok =
            strip_count == 1U &&
            front_cmds[0U].alpha_blend &&
            front_cmds[0U].destination.left == (348U * kFull + 320U) / 640U &&
            front_cmds[0U].destination.top == (56U * kFull + 224U) / 448U &&
            front_cmds[0U].destination.right == ((348U + 264U) * kFull + 320U) / 640U &&
            front_cmds[0U].destination.bottom == ((56U + 20U) * kFull + 224U) / 448U;
        const auto& mesh_cmds = app.CurrentFrontEndMeshDrawList().commands();
        const std::size_t mesh_count = mesh_cmds.size();
        const bool hair_order_ok = !expect_hair ||
            (mesh_count == 5U && mesh_cmds.back().texture.valid() &&
                mesh_cmds.back().blend_mode == runtime::RenderMeshBlendMode::AlphaBlend &&
                std::all_of(mesh_cmds.begin(), mesh_cmds.end() - 1, [](const auto& cmd) {
                    return cmd.blend_mode == runtime::RenderMeshBlendMode::OpaqueCutout;
                }));
        const bool backdrop_cmd_ok =
            mesh_count >= 2U &&
            mesh_cmds[0U].texture == *uploaded &&
            mesh_cmds[0U].object_to_clip == asset::kIdentityMatrix4x4IR &&
            !mesh_cmds[0U].fog_enabled && mesh_cmds[0U].disable_alpha_cutout &&
            !mesh_cmds[1U].disable_alpha_cutout &&
            std::isfinite(mesh_cmds[1U].normal_yaw_radians);
        const auto atm = app.CurrentRenderAtmosphere();
        const bool atm_neutral =
            atm.enhanced_lighting_strength == 0.0F &&
            atm.filmic_tonemap_strength == 0.0F &&
            atm.point_light_count == 0U &&
            atm.alpha_cutout_threshold == 0.50F;
        const bool clear_default =
            app.CurrentRenderClearColor() == runtime::kDefaultRenderClearColor;

        // Inspect actual draw commands across a full revolution. The camera
        // fit and GPU geometry must stay fixed while the actor basis rotates.
        const bool rotation_ok = [&]() {
            if (!active_v0 || mesh_count < 2U)
                return false;
            const auto first = mesh_cmds[1U];
            const auto projection =
                app.telemetry_and_panel_state_->create_agent_turntable->preview_projection;
            const auto resident = app.host_->MeshSnapshot().resident_slots;
            for (int quarter = 1; quarter <= 4; ++quarter)
            {
                app.UpdateCreateAgentTurntable(0.0F, 1.57079633F);
                if (!app.CreateAgentTurntableActive() ||
                    app.telemetry_and_panel_state_->create_agent_turntable->preview_projection != projection ||
                    app.host_->MeshSnapshot().resident_slots != resident)
                    return false;
                const auto draws = app.CurrentFrontEndMeshDrawList().commands();
                if (draws.size() != mesh_count || draws[1U].mesh != first.mesh)
                    return false;
                const auto& matrix = draws[1U].object_to_clip.row_major;
                if (!(matrix[15] > 0.0F) ||
                    std::abs(320.0F * (1.0F + matrix[3] / matrix[15]) - 448.0F) > 0.01F)
                    return false;
                float delta = 0.0F;
                for (std::size_t i = 0; i < matrix.size(); ++i)
                {
                    if (!std::isfinite(matrix[i]))
                        return false;
                    delta = std::max(delta, std::abs(matrix[i] - first.object_to_clip.row_major[i]));
                }
                if (quarter < 4 ? delta < 0.1F : delta > 0.001F)
                    return false;
            }
            return true;
        }();

        // Cycle variant and verify turntable stays valid with rotated transform.
        app.active_agent_variant_index_ = 1U;
        app.UpdateCreateAgentTurntable(0.016F, 0.35F);
        const bool active_v1 = app.CreateAgentTurntableActive();

        app.ReleaseCreateAgentTurntable();
        const bool released_clean = !app.CreateAgentTurntableActive() &&
            app.host_->MeshSnapshot().resident_slots == meshes_before &&
            app.host_->Snapshot().textures.resident_slots == tex_before;

        app.retail_front_end_draw_list_ = saved_draw;
        app.retail_front_end_texture_ = saved_tex;
        app.retail_front_end_texture_valid_ = saved_tex_valid;
        app.retail_front_end_ready_ = saved_ready;
        app.retail_nav_ = saved_nav;
        app.retail_composed_nav_ = saved_composed;
        app.front_end_state_.mode = saved_mode;
        app.active_agent_variant_index_ = 0U;
        static_cast<void>(app.host_->ReleaseTexture(*uploaded));

        return active_v0 && active_v1 && released_clean &&
            pill_cmd_ok && backdrop_cmd_ok && hair_order_ok && rotation_ok && atm_neutral && clear_default;
    }

    [[nodiscard]] static const runtime::RenderDrawList& ActiveFrontEndDrawList(
        const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndDrawList();
    }

    [[nodiscard]] static std::size_t ActiveFrontEndDrawCommandCount(
        const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndDrawList().commands().size();
    }

    [[nodiscard]] static std::optional<std::vector<std::byte>> EncodeTacticalWorldSnapshotBlob(
        const TacticalWorldSnapshot& snap) noexcept
    {
        return OmegaApp::EncodeTacticalWorldSnapshotBlobForTest(snap);
    }

    [[nodiscard]] static bool ApplyTacticalWorldSnapshotBlob(
        const std::span<const std::byte> blob, TacticalWorldSnapshot& snap) noexcept
    {
        return OmegaApp::ApplyTacticalWorldSnapshotBlobForTest(blob, snap);
    }

    [[nodiscard]] static std::optional<asset::Float3IR> FirstNonSandboxNpcPosition(
        const OmegaApp& app) noexcept
    {
        if (!app.textured_level_scene_active() ||
            app.diagnostic_scene_presentation_->tactical_runtime == nullptr ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world->npcs().empty())
        {
            return std::nullopt;
        }
        return app.diagnostic_scene_presentation_->tactical_runtime->mission_world
            ->npcs().front().character.position;
    }

    [[nodiscard]] static bool CheckVariantDiagnostics(OmegaApp& app)
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->tactical_runtime)
            return false;
        auto& gpu = app.diagnostic_scene_presentation_->tactical_runtime->iso_actor_gpu;
        const auto loaded = gpu.player_variant;
        const auto selected = app.active_agent_variant_index_;
        const auto match = app.BuildDiagnosticSummaryJson({});
        app.active_agent_variant_index_ = content::PackAgentVariant(0U, 2U);
        const auto changed = app.BuildDiagnosticSummaryJson({});
        gpu.player_variant.reset();
        const auto unknown = app.BuildDiagnosticSummaryJson({});
        app.active_agent_variant_index_ = selected;
        gpu.player_variant = loaded;
        return match.find("\"selected_agent_variant\":[1,3]") != std::string::npos &&
            match.find("\"loaded_agent_variant\":[1,3]") != std::string::npos &&
            changed.find("\"selected_agent_variant\":[0,2]") != std::string::npos &&
            changed.find("\"loaded_agent_variant\":[1,3]") != std::string::npos &&
            unknown.find("\"loaded_agent_variant\":null") != std::string::npos;
    }

    [[nodiscard]] static std::string_view ActivePcName(const OmegaApp& app) noexcept
    {
        return app.active_pc_agent_name_.View();
    }

    [[nodiscard]] static bool LaunchSavedAgent(OmegaApp& app, const std::uint8_t index) noexcept
    {
        return app.TryLaunchPcSaveSlotFromLoadAgent(index);
    }

    template <typename TapKeyFn>
    [[nodiscard]] static bool ExerciseCreationDeployKey(OmegaApp& app, TapKeyFn&& tap)
    {
        // Seed a coherent preview on the isolated persistence fixture. The
        // transition itself must come from the normal SDL key path.
        if (!app.host_ || app.retail_front_end_texture_.valid())
            return false;
        constexpr std::array<std::byte, 64U> pixels{};
        auto texture = app.host_->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
            .width = 4U, .height = 4U, .pixels = pixels});
        if (!texture)
            return false;
        constexpr auto edge = runtime::kNormalizedRenderExtent;
        const std::array commands{runtime::RenderTextureBlitCommand{
            .texture = *texture, .source = {0U, 0U, edge, edge},
            .destination = {0U, 0U, edge, edge}}};
        auto list = runtime::RenderDrawList::Create(commands);
        if (!list)
        {
            static_cast<void>(app.host_->ReleaseTexture(*texture));
            return false;
        }
        app.retail_front_end_texture_ = *texture;
        app.retail_front_end_texture_valid_ = true;
        app.retail_front_end_draw_list_ = std::move(*list);
        app.retail_front_end_ready_ = true;
        app.retail_front_end_suppressed_ = false;
        app.front_end_state_.mode = FrontEndMode::Title;
        app.CommitPublishedRetailNavigation({.screen = content::FrontEndScreenKey::Title});
        app.CommitPublishedRetailNavigation({.screen = content::FrontEndScreenKey::CreateAgent});
        app.active_agent_variant_index_ = 2U;
        app.creation_name_.accepted.Assign("ECHO-4");
        const bool deployed = app.RetailPreviewActive() && tap(SDL_SCANCODE_F4) &&
            !app.RetailPreviewActive() && !app.variant_before_new_agent_ &&
            app.front_end_state_.mode == FrontEndMode::DiagnosticPlay &&
            app.active_agent_variant_index() == 2U && app.textured_level_scene_active();
        app.retail_front_end_draw_list_ = {};
        app.retail_front_end_texture_valid_ = false;
        app.retail_front_end_texture_ = {};
        static_cast<void>(app.host_->ReleaseTexture(*texture));
        return deployed;
    }

    [[nodiscard]] static bool ExerciseCreateAgentSaveAndDeploy(
        OmegaApp& app, const std::uint32_t selected = 2U,
        const CreationStart start = CreationStart::Closed) noexcept
    {
        app.retail_nav_ = {.screen = content::FrontEndScreenKey::Title, .selected = 0U};
        app.retail_composed_nav_ = app.retail_nav_;
        app.CommitPublishedRetailNavigation(
            {.screen = content::FrontEndScreenKey::CreateAgent, .selected = 0U});
        app.active_agent_variant_index_ = selected;
        app.creation_start_ = start;
        app.retail_front_end_ready_ = true;
        app.front_end_state_.mode = FrontEndMode::Title;
        if (!app.TryCreateAndDeployAgentFromCreateScreen())
            return false;
        return !app.RetailPreviewActive() &&
            app.front_end_state_.mode == FrontEndMode::DiagnosticPlay &&
            app.active_agent_variant_index() == selected &&
            !app.variant_before_new_agent_.has_value() &&
            app.textured_level_scene_active();
    }

    [[nodiscard]] static std::span<const std::uint8_t> PcDebriefPixels(
        const OmegaApp& app) noexcept
    {
        if (!app.pc_debrief_panel_active() || app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_debrief == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->pc_debrief->pixels;
    }

    [[nodiscard]] static std::uint32_t TurntableActorTriangles(const OmegaApp& app) noexcept
    {
        if (!app.CreateAgentTurntableActive() || app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->create_agent_turntable == nullptr)
        {
            return 0U;
        }
        return app.telemetry_and_panel_state_->create_agent_turntable->actor_gpu.total_triangles;
    }

    template <typename TapKeyFn>
    [[nodiscard]] static bool ExerciseModularCreateAgentShortcutsAndTurntable(
        OmegaApp& app, TapKeyFn&& tap_key)
    {
        if (!app.host_)
            return false;
        std::array<std::byte, 4U * 4U * 4U> px{};
        for (std::size_t i = 0U; i < px.size(); i += 4U)
            px[i + 3U] = std::byte{255U};
        auto uploaded = app.host_->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
            .width = 4U,
            .height = 4U,
            .pixels = px,
        });
        if (!uploaded)
            return false;

        const runtime::RenderTextureHandle saved_tex = app.retail_front_end_texture_;
        const bool saved_tex_valid = app.retail_front_end_texture_valid_;
        const bool saved_ready = app.retail_front_end_ready_;
        const auto saved_draw = app.retail_front_end_draw_list_;
        const auto saved_nav = app.retail_nav_;
        const auto saved_composed = app.retail_composed_nav_;
        const auto saved_mode = app.front_end_state_.mode;
        const std::uint32_t saved_variant = app.active_agent_variant_index_;

        const std::array<runtime::RenderTextureBlitCommand, 1U> full{{
            runtime::RenderTextureBlitCommand{
                .texture = *uploaded,
                .source = {0U, 0U, runtime::kNormalizedRenderExtent, runtime::kNormalizedRenderExtent},
                .destination = {0U, 0U, runtime::kNormalizedRenderExtent, runtime::kNormalizedRenderExtent},
            },
        }};
        auto full_list = runtime::RenderDrawList::Create(full);
        if (!full_list)
        {
            static_cast<void>(app.host_->ReleaseTexture(*uploaded));
            return false;
        }

        const std::size_t meshes_before = app.host_->MeshSnapshot().resident_slots;
        const std::size_t tex_before = app.host_->Snapshot().textures.resident_slots;

        app.retail_front_end_texture_ = *uploaded;
        app.retail_front_end_texture_valid_ = true;
        app.retail_front_end_draw_list_ = std::move(*full_list);
        app.retail_front_end_ready_ = true;
        app.front_end_state_.mode = FrontEndMode::Main;
        app.retail_nav_ = {.screen = content::FrontEndScreenKey::CreateAgent, .selected = 0U};
        app.retail_composed_nav_ = app.retail_nav_;
        app.active_agent_variant_index_ = content::PackAgentVariant(0U, 0U);

        app.UpdateCreateAgentTurntable(0.016F, 0.0F);
        const bool active_initial = app.CreateAgentTurntableActive();
        const std::uint32_t tris_b0_h0 = TurntableActorTriangles(app);

        // R cycles head +1 -> (body=0, head=1), swapping HEAD_A (2 tris) -> HEAD_B (4 tris) live!
        const bool r_ok = tap_key(SDL_SCANCODE_R) &&
            content::UnpackAgentBodyVariant(app.active_agent_variant_index()) == 0U &&
            content::UnpackAgentHeadVariant(app.active_agent_variant_index()) == 1U &&
            app.CreateAgentTurntableActive();
        const std::uint32_t tris_b0_h1 = TurntableActorTriangles(app);

        // E cycles body +1 -> (body=1, head=1), preserving head=1 while swapping TORSO_A -> TORSO_B!
        const bool e_ok = tap_key(SDL_SCANCODE_E) &&
            content::UnpackAgentBodyVariant(app.active_agent_variant_index()) == 1U &&
            content::UnpackAgentHeadVariant(app.active_agent_variant_index()) == 1U &&
            app.CreateAgentTurntableActive();
        const std::uint32_t tris_b1_h1 = TurntableActorTriangles(app);

        // Q cycles body -1 -> (body=0, head=1), and H cycles head +1 -> (body=0, head=2)!
        const bool qh_ok = tap_key(SDL_SCANCODE_Q) &&
            content::UnpackAgentBodyVariant(app.active_agent_variant_index()) == 0U &&
            content::UnpackAgentHeadVariant(app.active_agent_variant_index()) == 1U &&
            tap_key(SDL_SCANCODE_H) &&
            content::UnpackAgentBodyVariant(app.active_agent_variant_index()) == 0U &&
            content::UnpackAgentHeadVariant(app.active_agent_variant_index()) == 2U;

        app.ReleaseCreateAgentTurntable();
        const bool clean_release = !app.CreateAgentTurntableActive() &&
            app.host_->MeshSnapshot().resident_slots == meshes_before &&
            app.host_->Snapshot().textures.resident_slots == tex_before;

        app.retail_front_end_draw_list_ = saved_draw;
        app.retail_front_end_texture_ = saved_tex;
        app.retail_front_end_texture_valid_ = saved_tex_valid;
        app.retail_front_end_ready_ = saved_ready;
        app.retail_nav_ = saved_nav;
        app.retail_composed_nav_ = saved_composed;
        app.front_end_state_.mode = saved_mode;
        app.active_agent_variant_index_ = saved_variant;
        static_cast<void>(app.host_->ReleaseTexture(*uploaded));

        return active_initial && r_ok && e_ok && qh_ok && clean_release &&
            tris_b0_h0 > 0U && tris_b0_h1 != tris_b0_h0 && tris_b1_h1 != tris_b0_h1;
    }

    [[nodiscard]] static std::optional<content::OwnedRgba8Texture>
    ExpandSandboxTextureRgba8(
        const asset::TextureStorageIR& storage, const bool mounted_material = true)
    {
        return OmegaApp::ExpandSandboxTextureRgba8ForTest(storage, mounted_material);
    }

    [[nodiscard]] static std::pair<std::uint32_t, std::uint32_t>
    IpcaPreviewDimensions(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->ipca_preview == nullptr)
        {
            return {0U, 0U};
        }
        return {
            app.telemetry_and_panel_state_->ipca_preview->width,
            app.telemetry_and_panel_state_->ipca_preview->height,
        };
    }

    [[nodiscard]] static std::vector<asset::Float3IR>
    EvaluateSkinnedActorNormals(
        const content::LoadedSkinnedActorBundle& bundle,
        const asset::CookedAnimationClipIR* const clip = nullptr,
        const float time_seconds = 0.0F)
    {
        return OmegaApp::EvaluateSkinnedActorNormalsForTest(bundle, clip, time_seconds);
    }

    [[nodiscard]] static std::uint32_t VumReflectionBatchCount(const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_ != nullptr
            ? app.diagnostic_scene_presentation_->vum_reflection_batch_count
            : 0U;
    }

    [[nodiscard]] static std::optional<std::uint64_t>
    EnhancedHudStateHash(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->enhanced_hud == nullptr ||
            !app.telemetry_and_panel_state_->enhanced_hud->has_hash)
        {
            return std::nullopt;
        }
        return app.telemetry_and_panel_state_->enhanced_hud->last_state_hash;
    }

    [[nodiscard]] static bool HasLocalPlayerProjection(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app) &&
            app.diagnostic_scene_presentation_->local_player_clip.has_value();
    }

    static void RefreshEnhancedHudDirect(OmegaApp& app) noexcept
    {
        app.RefreshEnhancedTacticalHud();
    }

    [[nodiscard]] static float ObjectiveBannerSeconds(const OmegaApp& app) noexcept
    {
        return app.objective_banner_remaining_seconds_;
    }

    static void SetObjectiveBannerSeconds(OmegaApp& app, const float seconds) noexcept
    {
        app.objective_banner_remaining_seconds_ = seconds;
    }

    [[nodiscard]] static bool SetNonSandboxNpcCoverState(
        OmegaApp& app, const std::size_t npc_index, const int cover_box_index,
        const bool in_cover, const bool peeking) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (rt.mission_world == nullptr || npc_index >= rt.mission_world->npcs().size())
            return false;
        TacticalWorldSnapshot snap = rt.mission_world->CaptureCheckpoint(rt.session);
        if (npc_index >= snap.npcs.size())
            return false;
        snap.npcs[npc_index].cover_box_index =
            static_cast<std::int16_t>(in_cover ? cover_box_index : -1);
        snap.npcs[npc_index].in_cover = in_cover;
        snap.npcs[npc_index].peeking_from_cover = in_cover ? peeking : false;
        snap.npcs[npc_index].cover_cycle_seconds = in_cover ? 0.5F : 0.0F;
        snap.npcs[npc_index].burst_shots_remaining = 0U;
        if (!rt.mission_world->RestoreCheckpoint(rt.session, snap))
            return false;
        return app.ApplyTexturedLevelSceneCamera(
            app.diagnostic_scene_presentation_->camera).has_value();
    }

    [[nodiscard]] static bool SetNonSandboxArmorAndDanger(
        OmegaApp& app, const std::uint32_t armor, const float danger) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (rt.mission_world == nullptr)
            return false;
        TacticalWorldSnapshot snap = rt.mission_world->CaptureCheckpoint(rt.session);
        snap.player_armor = armor;
        snap.danger_level = danger;
        if (!rt.mission_world->RestoreCheckpoint(rt.session, snap))
            return false;
        app.RefreshEnhancedTacticalHud();
        return true;
    }

    [[nodiscard]] static std::span<const std::uint8_t> PcPauseMenuPixels(
        const OmegaApp& app) noexcept
    {
        if (!app.pause_menu_open() || app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_pause_menu == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->pc_pause_menu->pixels;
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

    [[nodiscard]] static bool MountedMouseCaptured(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app) &&
            app.diagnostic_scene_presentation_->tactical_runtime->mouse_look_captured;
    }

    [[nodiscard]] static bool MountedTracerRises(const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        const auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        return rt.tracer_count != 0U && rt.tracers[0].end.z > rt.tracers[0].start.z;
    }

    [[nodiscard]] static bool SetNonSandboxAimForward(
        OmegaApp& app, const std::array<float, 3U>& aim_forward) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        app.diagnostic_scene_presentation_->tactical_runtime->aim_forward = aim_forward;
        return app.RefreshDiagnosticActorDrawList(std::nullopt).has_value();
    }

    [[nodiscard]] static bool SetNonSandboxNpcAlive(
        OmegaApp& app, const std::size_t npc_index, const bool alive) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (rt.mission_world == nullptr || npc_index >= rt.mission_world->npcs().size())
            return false;
        TacticalWorldSnapshot snap = rt.mission_world->CaptureCheckpoint(rt.session);
        if (npc_index >= snap.npcs.size())
            return false;
        auto& npc = snap.npcs[npc_index];
        npc.health.alive = alive;
        npc.health.hitpoints = alive ? 100.0F : 0.0F;
        npc.defeated = !alive;
        if (!alive)
        {
            npc.cover_box_index = -1;
            npc.in_cover = false;
            npc.peeking_from_cover = false;
            npc.cover_cycle_seconds = 0.0F;
            npc.burst_shots_remaining = 0U;
        }
        return rt.mission_world->RestoreCheckpoint(rt.session, snap);
    }

    [[nodiscard]] static bool MatchesNonSandboxPlayerActorMesh(
        const OmegaApp& app, const runtime::RenderMeshHandle handle) noexcept
    {
        if (!handle.valid() || !HasNonSandboxTacticalRuntime(app))
            return false;
        const auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (handle == rt.iso_actor_mesh_handle)
            return true;
        for (const auto& part : rt.iso_actor_gpu.parts)
        {
            if (part.mesh == handle)
                return true;
        }
        for (const auto& peer_slot : rt.mp_remote_peer_pose_slots)
        {
            for (const auto& part : peer_slot.actor_gpu.parts)
            {
                if (part.mesh == handle)
                    return true;
            }
        }
        return false;
    }

    [[nodiscard]] static std::optional<multiplayer::SandboxActorPoseFrame>
    NonSandboxRemotePeerInterpolatedPose(const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return std::nullopt;
        const auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (rt.mp_session == nullptr)
            return std::nullopt;
        const auto& peers = rt.mp_session->RemotePeerSnapshots();
        if (peers.empty() || !peers[0U].has_pose)
            return std::nullopt;
        return peers[0U].interpolated_pose;
    }

    [[nodiscard]] static runtime::RenderMeshHandle NonSandboxPlayerWeaponMesh(
        const OmegaApp& app, const std::size_t slot) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr ||
            slot >= app.diagnostic_scene_presentation_->player_weapon_count)
        {
            return {};
        }
        return app.diagnostic_scene_presentation_->player_weapons[slot].mesh;
    }

    [[nodiscard]] static std::size_t NonSandboxNpcVariantPoseSlotCount(
        const OmegaApp& app, const std::size_t variant_index) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return 0U;
        const auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (variant_index >= rt.npc_actor_variant_count)
            return 0U;
        return rt.npc_actor_variants[variant_index].pose_slot_count;
    }

    static bool AttachNonSandboxMpSessionForTest(
        OmegaApp& app,
        std::unique_ptr<multiplayer_net::MpSessionRunner> runner,
        const bool is_host) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) || runner == nullptr)
            return false;
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        rt.mp_session = std::move(runner);
        rt.mp_is_host = is_host;
        rt.mp_remote_peer_count = rt.mp_session->RemotePeerSnapshots().size();
        return true;
    }

    [[nodiscard]] static std::size_t NonSandboxMpRemotePeerCount(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->mp_remote_peer_count
            : 0U;
    }

    [[nodiscard]] static std::uint64_t NonSandboxMpCoopEventsReceived(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->mp_coop_events_received
            : 0U;
    }

    [[nodiscard]] static runtime::RenderSceneAtmosphere CurrentRenderAtmosphere(
        const OmegaApp& app) noexcept
    {
        return app.CurrentRenderAtmosphere();
    }

    static void InstallRetailBundleForTest(
        OmegaApp& app,
        const content::FrontEndScreenKey key,
        content::FrontEndScreenBundle bundle) noexcept
    {
        if (auto* const slot = app.RetailBundleSlotForScreen(key))
            *slot = std::move(bundle);
    }

    [[nodiscard]] static bool RetailPreviewActive(const OmegaApp& app) noexcept
    {
        return app.RetailPreviewActive();
    }

    [[nodiscard]] static std::expected<void, runtime::FrontEndPresentationGateError>
    AuthorizeFrontEnd(const OmegaApp& app) noexcept
    {
        return app.AuthorizeCurrentFrontEndPresentation();
    }

    static void SetFrontEndModeForTest(OmegaApp& app, const FrontEndMode mode) noexcept
    {
        app.front_end_state_.mode = mode;
    }

    [[nodiscard]] static FrontEndMode CurrentFrontEndMode(const OmegaApp& app) noexcept
    {
        return app.front_end_state_.mode;
    }

    [[nodiscard]] static const runtime::RenderDrawList*
    VanillaCommandCenterDrawListAddr(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->vanilla_command_center == nullptr)
        {
            return nullptr;
        }
        return &app.telemetry_and_panel_state_->vanilla_command_center->draw_list;
    }

    [[nodiscard]] static std::span<const std::byte>
    IpcaPreviewPixels(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->ipca_preview == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->ipca_preview->pixels;
    }

    [[nodiscard]] static std::span<const std::uint8_t>
    VanillaCommandCenterPixels(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->vanilla_command_center == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->vanilla_command_center->pixels;
    }

    [[nodiscard]] static std::span<const std::byte>
    PcControlsPixels(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_controls == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->pc_controls->pixels;
    }

    [[nodiscard]] static std::span<const std::byte>
    PcSaveSlotsPixels(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_save_slots == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->pc_save_slots->pixels;
    }

    [[nodiscard]] static std::span<const std::byte>
    PcMpLobbyPixels(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_mp_lobby == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->pc_mp_lobby->pixels;
    }

    static void OpenPcControlsWithMoviesForTest(OmegaApp& app) noexcept
    {
        app.OpenPcControlsDirect(0U, true);
    }

    static void ClosePcControlsForTest(OmegaApp& app) noexcept
    {
        app.ClosePcControls();
    }

    [[nodiscard]] static bool OpenMpLobbyForTest(OmegaApp& app) noexcept
    {
        return app.OpenMpLobby();
    }

    static void CloseMpLobbyForTest(OmegaApp& app) noexcept
    {
        app.CloseMpLobby(true);
    }

    [[nodiscard]] static bool OpenSaveSlotsForTest(OmegaApp& app) noexcept
    {
        return app.OpenSaveSlotsPanel();
    }

    static void CloseSaveSlotsForTest(OmegaApp& app) noexcept
    {
        app.CloseSaveSlotsPanel();
    }

    [[nodiscard]] static gameplay::DebriefTab NonSandboxDebriefTab(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return gameplay::DebriefTab::Completed;
        return app.diagnostic_scene_presentation_->tactical_runtime->debrief_tab;
    }

    [[nodiscard]] static gameplay::RecoilKickState NonSandboxRecoilState(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return {};
        return app.diagnostic_scene_presentation_->tactical_runtime->recoil_kick_state;
    }

    static void SeedCampaignSummaryForTest(
        OmegaApp& app, const profiles::CampaignProgress& progress)
    {
        if (app.telemetry_and_panel_state_ != nullptr)
            app.telemetry_and_panel_state_->briefing_room_session.UpdateCampaignProgress(progress);
    }

    [[nodiscard]] static bool RefreshDebriefDirect(OmegaApp& app) noexcept
    {
        return app.RefreshPcDebriefPanel();
    }

    [[nodiscard]] static float NonSandboxReloadAnimRemainingSeconds(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return 0.0F;
        return app.diagnostic_scene_presentation_->tactical_runtime
            ->player_reload_anim_remaining_seconds;
    }

    [[nodiscard]] static std::size_t NonSandboxActiveTracerCount(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->tracer_count
            : 0U;
    }

    // Last frame in the two-weapon fixture, before scene teardown.
    [[nodiscard]] static bool MountedShotUsesFiringPose(OmegaApp& app)
    {
        auto& scene = *app.diagnostic_scene_presentation_;
        auto& rt = *scene.tactical_runtime;
        if (!rt.mission_world || scene.player_weapon_count < 2U ||
            !SetNonSandboxAimForward(app, {-1, 0, 0}))
            return false;
        rt.session.loadout.active_slot = gameplay::LoadoutSlot::Primary;
        rt.iso_actor_gpu.hand_grip_transform = asset::kIdentityMatrix4x4IR;
        auto& rifle = scene.player_weapons[0];
        rifle.wrist_local = false;
        rifle.rifle_tip = asset::Float3IR{0.25F, 2, 3};
        const auto p = rt.session.character.position;
        const float z = p.z - kMissionPlayerColliderRadius + 3.0F;
        const asset::Float3IR start{p.x - 1, p.y, z};
        const asset::Float3IR tip{p.x - 2, p.y + 0.25F, z};
        const asset::Float3IR end{p.x - 9, p.y, z};
        const asset::Float3IR npc{p.x + 3, p.y + 2, z};
        const auto near = [](auto a, auto b) {
            return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) < 0.0001F;
        };
        const auto fire = [&](asset::Float3IR hit) {
            rt.tracer_count = 0;
            app.SpawnNonSandboxTracer(rt, start, hit, true, OmegaApp::MountedShooter::Player);
            app.SpawnNonSandboxTracer(rt, npc, start, false, OmegaApp::MountedShooter::Npc);
            return app.ApplyTexturedLevelSceneCamera(scene.camera).has_value();
        };
        if (!fire(end) || rt.tracers[0].pending_rifle_muzzle ||
            !near(rt.tracers[0].start, tip) || rt.tracers[0].end != end ||
            rt.tracers[1].start != npc || !near(app.muzzle_flash_world_pos_, tip))
            return false;
        const auto lights = app.ActiveRenderAtmosphere();
        bool lit = false;
        for (std::size_t i = 0; i < lights.point_light_count; ++i)
            lit |= near(lights.point_lights[i].position, tip);
        if (!lit)
            return false;

        // Compare actual cube face centers, flash center and posed weapon
        // tip in homogeneous clip coordinates, including depth and w.
        const auto draws = scene.draw_list.commands();
        const auto find = [&](auto mesh) {
            return std::find_if(draws.begin(), draws.end(),
                [mesh](const auto& command) { return command.mesh == mesh; });
        };
        const auto weapon = find(rifle.mesh);
        const auto flash = find(scene.muzzle_flash_mesh);
        const auto beam = find(rt.tracer_mesh_handle);
        if (weapon == draws.end() || flash == draws.end() || beam == draws.end())
            return false;
        const auto& w = weapon->object_to_clip.row_major;
        const auto& b = beam->object_to_clip.row_major;
        const auto& f = flash->object_to_clip.row_major;
        for (std::size_t r = 0; r < 16; r += 4)
        {
            const float muzzle = w[r] * 0.25F + w[r + 1] * 2 + w[r + 2] * 3 + w[r + 3];
            if (std::fabs(muzzle - f[r + 3]) > 0.0001F ||
                std::fabs(muzzle - (b[r + 3] - 0.5F * b[r])) > 0.0001F)
                return false;
        }
        // A replay after switching slots must not move a shot in flight.
        rt.session.loadout.active_slot = gameplay::LoadoutSlot::Sidearm;
        if (!app.ApplyTexturedLevelSceneCamera(scene.camera) ||
            !near(rt.tracers[0].start, tip) || !near(app.muzzle_flash_world_pos_, tip))
            return false;
        if (!fire(end) || rt.tracers[0].start != start || rt.tracers[0].pending_rifle_muzzle)
            return false;
        rt.session.loadout.active_slot = gameplay::LoadoutSlot::Primary;
        const asset::Float3IR close{p.x - 1.25F, p.y, z};
        if (!fire(close) || rt.tracers[0].start != start || rt.tracers[0].end != close)
            return false;
        // With -X aim, local X points along world Y. Put the tip on
        // the far side of this level's y=-3.6 rear wall.
        rifle.rifle_tip = asset::Float3IR{-5, 2, 3};
        if (!fire(end) || rt.tracers[0].start != start || app.muzzle_flash_world_pos_ != start)
            return false;
        rifle.rifle_tip.reset();
        return fire(end) && rt.tracers[0].start == start && app.muzzle_flash_world_pos_ == start;
    }

    [[nodiscard]] static bool CloseCameraPreservesIncomingFire(OmegaApp& app)
    {
        auto& scene = *app.diagnostic_scene_presentation_;
        auto& rt = *scene.tactical_runtime;
        if (!SetNonSandboxAimForward(app, {0, 1, 0}) || scene.local_player_clip)
            return false;
        const auto p = rt.session.character.position;
        const asset::Float3IR start{p.x, p.y + 1, p.z + 1};
        const asset::Float3IR end{p.x, p.y + 9, p.z + 1};
        const asset::Float3IR npc{p.x + 2, p.y + 8, p.z + 1};
        const auto draws = [&](int beams, int flashes) {
            if (!app.ApplyTexturedLevelSceneCamera(scene.camera))
                return false;
            const auto cmds = scene.draw_list.commands();
            const auto count = [&](auto mesh) {
                return std::count_if(cmds.begin(), cmds.end(),
                    [mesh](const auto& cmd) { return cmd.mesh == mesh; });
            };
            return count(rt.tracer_mesh_handle) == beams &&
                count(scene.muzzle_flash_mesh) == flashes;
        };

        // Simultaneous local and incoming shots. Hit/miss and weapon slot
        // cannot identify the shooter. Rebuilding the same view must be stable.
        rt.tracer_count = 0;
        rt.session.loadout.active_slot = gameplay::LoadoutSlot::Sidearm;
        app.SpawnNonSandboxTracer(rt, start, end, false, OmegaApp::MountedShooter::Player);
        app.SpawnNonSandboxTracer(rt, npc, start, true, OmegaApp::MountedShooter::Npc);
        if (!draws(1, 0) || !draws(1, 0) || rt.tracer_count != 2 ||
            rt.tracers[0].end != end || rt.tracers[1].start != npc)
            return false;
        const auto cmds = scene.draw_list.commands();
        const auto incoming = std::find_if(cmds.begin(), cmds.end(),
            [&](const auto& cmd) { return cmd.mesh == rt.tracer_mesh_handle; });
        if (incoming == cmds.end() || incoming->color.green != 110U)
            return false;

        // An NPC can own the flash after the previous flash expires.
        app.muzzle_flash_remaining_seconds_ = 0.0F;
        app.SpawnNonSandboxTracer(rt, npc, start, false, OmegaApp::MountedShooter::Npc);
        return draws(2, 1) && app.muzzle_flash_world_pos_ == npc;
    }

    [[nodiscard]] static bool CrowdedFramePreservesShot(OmegaApp& app)
    {
        auto& scene = *app.diagnostic_scene_presentation_;
        const auto& rt = *scene.tactical_runtime;
        if (rt.tracer_count == 0 || scene.environment_draw_list.empty() ||
            !scene.muzzle_flash_mesh.valid() || !rt.tracer_mesh_handle.valid())
            return false;
        const auto original = std::make_unique<runtime::RenderMeshDrawList>(scene.environment_draw_list);
        const auto camera = scene.camera;
        // Fill every slot except sky, active beams and flash. Repeated
        // commands have no bounds and must be retained conservatively.
        const auto count = runtime::kMaximumRenderMeshDrawsPerFrame - rt.tracer_count - 2U;
        std::vector<runtime::RenderMeshDrawCommand> crowd(count, original->commands().front());
        if (!scene.environment_draw_list.Assign(crowd))
            return false;
        scene.environment_command_count = count;
        const bool built = app.ApplyTexturedLevelSceneCamera(camera).has_value();
        const auto draws = scene.draw_list.commands();
        const auto submitted = [&](runtime::RenderMeshHandle mesh) {
            return static_cast<std::size_t>(std::count_if(draws.begin(), draws.end(),
                [mesh](const auto& command) { return command.mesh == mesh; }));
        };
        const bool complete = built && draws.size() == runtime::kMaximumRenderMeshDrawsPerFrame &&
            submitted(crowd.front().mesh) == count &&
            submitted(rt.tracer_mesh_handle) == rt.tracer_count &&
            submitted(scene.muzzle_flash_mesh) == 1U;
        scene.environment_draw_list = *original;
        scene.environment_command_count = original->size();
        return app.ApplyTexturedLevelSceneCamera(camera).has_value() && complete;
    }

    [[nodiscard]] static float NonSandboxMuzzleFlashRemainingSeconds(
        const OmegaApp& app) noexcept
    {
        return app.muzzle_flash_remaining_seconds_;
    }

    [[nodiscard]] static float NonSandboxHitMarkerRemainingSeconds(
        const OmegaApp& app) noexcept
    {
        return app.hit_marker_remaining_seconds_;
    }

    [[nodiscard]] static gameplay::LoadoutSlot NonSandboxActiveLoadoutSlot(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return gameplay::LoadoutSlot::Primary;
        return app.diagnostic_scene_presentation_->tactical_runtime
            ->session.loadout.active_slot;
    }

    [[nodiscard]] static bool ActiveProfileConfirmed(const OmegaApp& app) noexcept
    {
        return app.ActiveProfileIsConfirmed();
    }

    [[nodiscard]] static std::uint64_t NonSandboxMpRemoteNpcHitsApplied(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->mp_remote_npc_hits_applied
            : 0ULL;
    }

    [[nodiscard]] static std::uint64_t NonSandboxMpCoopObjectiveSyncs(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->mp_coop_objective_syncs
            : 0ULL;
    }

    [[nodiscard]] static std::size_t NonSandboxLiveNpcCount(const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->tactical_runtime->mission_world->live_npc_count();
    }

    [[nodiscard]] static std::size_t NonSandboxCompletedObjectiveCount(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->tactical_runtime->mission_world
            ->completed_objective_count();
    }

    [[nodiscard]] static float NonSandboxSlotWeaponReloadDuration(
        const OmegaApp& app, const std::size_t slot_idx) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) || slot_idx >= 3U)
            return 0.0F;
        return app.diagnostic_scene_presentation_->tactical_runtime
            ->slot_weapon_reload_durations[slot_idx];
    }

    [[nodiscard]] static bool NonSandboxRemotePeerPoseGpuValid(
        const OmegaApp& app, const std::size_t peer_idx) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        const auto& slots =
            app.diagnostic_scene_presentation_->tactical_runtime->mp_remote_peer_pose_slots;
        return peer_idx < slots.size() && slots[peer_idx].actor_gpu.valid();
    }

    [[nodiscard]] static std::size_t NonSandboxRemotePeerActiveClipIndex(
        const OmegaApp& app, const std::size_t peer_idx) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return 0U;
        const auto& slots =
            app.diagnostic_scene_presentation_->tactical_runtime->mp_remote_peer_pose_slots;
        return peer_idx < slots.size() ? slots[peer_idx].active_clip_index : 0U;
    }

    [[nodiscard]] static std::size_t NonSandboxActiveThrowableCount(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->tactical_runtime->mission_world
            ->active_throwable_count();
    }

    [[nodiscard]] static std::uint32_t NonSandboxThrowablesSpawned(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->tactical_runtime->mission_world
            ->throwables_spawned();
    }

    [[nodiscard]] static std::uint32_t NonSandboxThrowableDetonations(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->tactical_runtime->mission_world
            ->throwable_detonations();
    }

    [[nodiscard]] static std::uint32_t NonSandboxThrowableSplashHits(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->tactical_runtime->mission_world
            ->throwable_splash_hits();
    }

    [[nodiscard]] static runtime::RenderMeshHandle NonSandboxPickupMeshHandle(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return {};
        return app.diagnostic_scene_presentation_->tactical_runtime->pickup_mesh_handle;
    }

    static void LoadMovieSubtitlesForStemForTest(
        OmegaApp& app, const std::string_view stem) noexcept
    {
        app.LoadMovieSubtitlesForStem(stem);
    }

    static void AdvanceMovieSubtitlesForTest(
        OmegaApp& app, const std::uint64_t delta_ms) noexcept
    {
        app.AdvanceMovieSubtitles(delta_ms);
    }

    static void ClearMovieSubtitlesForTest(OmegaApp& app) noexcept
    {
        app.ClearMovieSubtitles();
    }

    [[nodiscard]] static std::size_t MovieSubtitleCount(const OmegaApp& app) noexcept
    {
        return app.telemetry_and_panel_state_ != nullptr
            ? app.telemetry_and_panel_state_->movie_subtitles.size()
            : 0U;
    }

    static void OpenPcControlsPageForTest(OmegaApp& app, const std::uint8_t page) noexcept
    {
        app.OpenPcControlsDirect(page, false);
    }

    struct SpatialEmitterTelemetry final
    {
        float gain = 0.0F;
        float pan = 0.0F;
        bool occluded = false;
    };

    [[nodiscard]] static bool SeedNonSandboxAmbientEmittersForTest(
        OmegaApp& app, const std::span<const asset::Float3IR> positions)
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (rt.fire_clip.IsNull())
            return false;
        rt.ambient_emitters.clear();
        rt.ambient_emitters.reserve(positions.size());
        for (const asset::Float3IR& pos : positions)
        {
            rt.ambient_emitters.push_back(
                OmegaApp::DiagnosticScenePresentation::NonSandboxTacticalRuntime::
                    SpatialAmbientEmitter{
                        .position = pos,
                        .clip = rt.fire_clip,
                        .cooldown_remaining_seconds = 0.0F,
                    });
        }
        rt.spatial_emitter_triggers = 0U;
        rt.spatial_emitter_occluded_triggers = 0U;
        return true;
    }

    [[nodiscard]] static std::uint32_t NonSandboxSpatialEmitterTriggers(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->spatial_emitter_triggers
            : 0U;
    }

    [[nodiscard]] static std::uint32_t NonSandboxSpatialEmitterOccludedTriggers(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime
                  ->spatial_emitter_occluded_triggers
            : 0U;
    }

    [[nodiscard]] static std::optional<SpatialEmitterTelemetry>
    NonSandboxAmbientEmitterTelemetry(const OmegaApp& app, const std::size_t idx) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return std::nullopt;
        const auto& emitters =
            app.diagnostic_scene_presentation_->tactical_runtime->ambient_emitters;
        if (idx >= emitters.size())
            return std::nullopt;
        return SpatialEmitterTelemetry{
            .gain = emitters[idx].last_gain,
            .pan = emitters[idx].last_pan,
            .occluded = emitters[idx].last_occluded,
        };
    }

    [[nodiscard]] static std::size_t NonSandboxCollisionBvhTriangleCount(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->tactical_runtime->mission_world
            ->collision_bvh()
            .triangle_count();
    }

    [[nodiscard]] static std::uint8_t PauseMenuDossierTab(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_pause_menu == nullptr)
        {
            return 0U;
        }
        return app.telemetry_and_panel_state_->pc_pause_menu->dossier_tab;
    }

    [[nodiscard]] static bool RefreshPauseMenuDirectForTest(OmegaApp& app) noexcept
    {
        return app.RefreshPcPauseMenuPanel();
    }

    static void InstallVanillaDiscSubViewBundleForTest(
        OmegaApp& app,
        const content::RetailUiScreenKey key,
        content::FrontEndScreenBundle bundle)
    {
        if (app.telemetry_and_panel_state_ == nullptr)
            return;
        if (!app.telemetry_and_panel_state_->vanilla_disc_ui)
        {
            app.telemetry_and_panel_state_->vanilla_disc_ui =
                std::make_unique<OmegaApp::AppTelemetryAndPanelState::CachedVanillaDiscUiBundles>();
        }
        auto& ui_cache = *app.telemetry_and_panel_state_->vanilla_disc_ui;
        switch (key)
        {
        case content::RetailUiScreenKey::Briefing:
            ui_cache.briefing_screen.emplace(std::move(bundle));
            ui_cache.briefing_load_attempted = true;
            break;
        case content::RetailUiScreenKey::EquipSetup:
            ui_cache.equip_setup_screen.emplace(std::move(bundle));
            ui_cache.equip_setup_load_attempted = true;
            break;
        case content::RetailUiScreenKey::EquipModify:
            ui_cache.equip_modify_screen.emplace(std::move(bundle));
            ui_cache.equip_modify_load_attempted = true;
            break;
        case content::RetailUiScreenKey::Stats:
            ui_cache.stats_screen.emplace(std::move(bundle));
            ui_cache.stats_load_attempted = true;
            break;
        case content::RetailUiScreenKey::Medals:
            ui_cache.medals_screen.emplace(std::move(bundle));
            ui_cache.medals_load_attempted = true;
            break;
        case content::RetailUiScreenKey::Dossiers:
            ui_cache.dossiers_screen.emplace(std::move(bundle));
            ui_cache.dossiers_load_attempted = true;
            break;
        case content::RetailUiScreenKey::Ranks:
            ui_cache.ranks_screen.emplace(std::move(bundle));
            ui_cache.ranks_load_attempted = true;
            break;
        default:
            break;
        }
    }

    [[nodiscard]] static bool PauseMenuLoadoutModifySubview(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_pause_menu == nullptr)
        {
            return false;
        }
        return app.telemetry_and_panel_state_->pc_pause_menu->loadout_modify_subview;
    }

    [[nodiscard]] static std::optional<std::uint8_t> PauseMenuLoadoutPreviewSlot(
        const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_pause_menu == nullptr)
        {
            return std::nullopt;
        }
        return app.telemetry_and_panel_state_->pc_pause_menu->loadout_preview_slot;
    }

    static void SetIpcaPreviewModeForTest(
        OmegaApp& app, const OmegaApp::IpcaPreviewViewMode mode) noexcept
    {
        if (app.telemetry_and_panel_state_ != nullptr)
            app.telemetry_and_panel_state_->ipca_preview_mode = mode;
    }

    [[nodiscard]] static bool RefreshIpcaPreviewDirectForTest(OmegaApp& app) noexcept
    {
        return app.RefreshIpcaPreviewPanel();
    }

    [[nodiscard]] static std::uint32_t NonSandboxNpcReloadPoseTransitions(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->npc_reload_pose_transitions
            : 0U;
    }

    [[nodiscard]] static float NonSandboxNpcVisualReloadRemaining(
        const OmegaApp& app, const std::size_t npc_index) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return 0.0F;
        const auto& states =
            app.diagnostic_scene_presentation_->tactical_runtime->npc_visual_reload_states;
        return (npc_index < states.size()) ? states[npc_index].reload_remaining_seconds : 0.0F;
    }

    [[nodiscard]] static std::optional<std::array<std::uint8_t, 7U>>
    NonSandboxNpcVariantBucketToSlot(const OmegaApp& app, const std::size_t variant_index) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return std::nullopt;
        const auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (variant_index >= rt.npc_actor_variant_count)
            return std::nullopt;
        return rt.npc_actor_variants[variant_index].bucket_to_slot;
    }

    [[nodiscard]] static bool SeedNonSandboxNpcWeaponCooldownPulseForTest(
        OmegaApp& app, const std::size_t npc_index, const float cooldown_seconds) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return false;
        }
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        const std::span<const MissionNpcEntry> npcs = rt.mission_world->npcs();
        if (npc_index >= npcs.size())
            return false;
        const_cast<MissionNpcEntry&>(npcs[npc_index]).weapon.cooldown_seconds = cooldown_seconds;
        return true;
    }

    [[nodiscard]] static bool SeedNonSandboxSixMedalSessionStatsForTest(OmegaApp& app)
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return false;
        }
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        static_cast<void>(rt.mission_world->SyncSharedObjectiveMask(rt.session, 0xFFFFFFFFU));
        TacticalWorldSnapshot snap = rt.mission_world->CaptureCheckpoint(rt.session);
        snap.shots_fired = 10U;
        snap.shots_hit = 9U;
        snap.total_damage_taken = 0.0F;
        snap.health = gameplay::HealthState{
            .hitpoints = kTacticalMaxHitpoints,
            .alive = true,
        };
        snap.mission_completed = true;
        return rt.mission_world->RestoreCheckpoint(rt.session, snap) &&
            rt.mission_world->completed_objective_count() >= 1U;
    }

    [[nodiscard]] static std::optional<TacticalWorldSnapshot>
    CaptureNonSandboxWorldSnapshotForTest(const OmegaApp& app)
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return std::nullopt;
        }
        const auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        return rt.mission_world->CaptureCheckpoint(rt.session);
    }

    [[nodiscard]] static std::uint32_t NonSandboxThrowableBounceCues(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->throwable_bounce_cues
            : 0U;
    }

    [[nodiscard]] static VanillaDiscPanelStyle BuildVanillaDiscPanelStyleForTest(
        OmegaApp& app,
        const content::RetailUiScreenKey key,
        const bool allow_vanilla_disc,
        const bool high_contrast) noexcept
    {
        return app.BuildVanillaDiscPanelStyle(key, allow_vanilla_disc, high_contrast);
    }

    [[nodiscard]] static std::expected<content::FrontEndScreenBundle, content::GameDataError>
    LoadRetailUiScreenForTest(
        const OmegaApp& app,
        const content::RetailUiScreenKey key)
    {
        if (app.content_ == nullptr || !app.content_->game_data.has_value())
        {
            return std::unexpected(content::GameDataError{
                .code = content::GameDataErrorCode::InvalidConfiguration,
                .message = "game data service unavailable",
            });
        }
        return app.content_->game_data->LoadRetailUiScreen(key);
    }

    static void SeedNonSandboxLevelSubtitlesForTest(
        OmegaApp& app, std::vector<retail::SubCueIR> cues)
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return;
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        rt.level_subtitles = std::move(cues);
        rt.next_subtitle_index = 0U;
    }

    [[nodiscard]] static bool MoveNonSandboxPlayerToActiveObjective(
        OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        if (rt.mission_world == nullptr)
            return false;
        const auto pos = rt.mission_world->active_objective_target();
        if (!pos.has_value())
            return false;
        rt.session.character.position.x = pos->x;
        rt.session.character.position.y = pos->y;
        rt.session.character.position.z = pos->z;
        return true;
    }

    [[nodiscard]] static float NonSandboxObjectiveBannerRemainingSeconds(
        const OmegaApp& app) noexcept
    {
        return app.objective_banner_remaining_seconds_;
    }

    static void SetAudioCueCaptionsLiveForTest(OmegaApp& app, const bool enabled) noexcept
    {
        omega::runtime::AccessibilitySettings next = app.accessibility_settings_;
        next.audio_cue_captions = enabled;
        app.ApplyAccessibilitySettingsLive(next);
    }

    static void ApplyAccessibilityLiveForTest(
        OmegaApp& app, const omega::runtime::AccessibilitySettings& next) noexcept
    {
        app.ApplyAccessibilitySettingsLive(next);
    }

    static void ReleaseEnhancedHudForTest(OmegaApp& app) noexcept
    {
        app.ReleaseEnhancedTacticalHud();
    }

    [[nodiscard]] static omega::runtime::RenderTextureHandle EnhancedHudTextureHandle(
        const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->enhanced_hud == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->enhanced_hud->texture;
    }

    static void ClearCameraGeometryForTest(OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr)
            return;
        app.diagnostic_scene_presentation_->camera_geometry = {};
        app.diagnostic_scene_presentation_->active_pop_camera_index.reset();
        if (app.diagnostic_scene_presentation_->tactical_runtime != nullptr)
        {
            app.diagnostic_scene_presentation_->tactical_runtime->aim_forward = {0.0F, 1.0F, 0.0F};
            app.diagnostic_scene_presentation_->tactical_runtime->player_aiming = false;
        }
    }

    [[nodiscard]] static bool InstallWave60VisualCameraWallAndCutoutForTest(OmegaApp& app)
    {
        if (app.diagnostic_scene_presentation_ == nullptr ||
            app.diagnostic_scene_presentation_->tactical_runtime == nullptr ||
            app.diagnostic_scene_presentation_->environment_texture_slots.empty())
        {
            return false;
        }
        auto& pres = *app.diagnostic_scene_presentation_;
        auto& rt = *pres.tactical_runtime;
        rt.aim_forward = {0.0F, 1.0F, 0.0F};
        rt.player_aiming = false;
        pres.active_pop_camera_index.reset();
        const asset::Float3IR p = rt.session.character.position;

        struct TestVisualSurfaceBase final
        {
            std::uint32_t width = 4U;
            std::uint32_t height = 4U;
            std::vector<std::uint8_t> rgba8_pixels{};
        };
        struct TestVisualSurface final
        {
            TestVisualSurfaceBase base{};
        };
        struct TestVisualBatch final
        {
            std::vector<asset::Float3IR> positions{};
            std::vector<std::array<float, 2>> uvs{};
            std::vector<std::uint32_t> indices{};
            std::uint16_t texture_slot = 0U;
        };

        std::vector<TestVisualSurface> surfaces(2U);
        surfaces[0U].base.rgba8_pixels.assign(4U * 4U * 4U, 255U); // Slot 0: solid opaque
        surfaces[1U].base.rgba8_pixels.assign(4U * 4U * 4U, 255U); // Slot 1: cutout (alpha=0 corner)
        surfaces[1U].base.rgba8_pixels[3U] = 0U;

        const float wall_y = p.y - 5.5F;
        std::vector<TestVisualBatch> batches(1U);
        batches[0U].texture_slot = 0U;
        batches[0U].positions = {
            asset::Float3IR{.x = p.x - 10.0F, .y = wall_y, .z = p.z - 10.0F},
            asset::Float3IR{.x = p.x + 10.0F, .y = wall_y, .z = p.z - 10.0F},
            asset::Float3IR{.x = p.x + 10.0F, .y = wall_y, .z = p.z + 10.0F},
            asset::Float3IR{.x = p.x - 10.0F, .y = wall_y, .z = p.z + 10.0F},
        };
        batches[0U].uvs = {{0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}, {0.0F, 1.0F}};
        batches[0U].indices = {0U, 1U, 2U, 0U, 2U, 3U};

        pres.camera_geometry = MountedCameraGeometry::Build(batches, surfaces, 2U);
        if (pres.camera_geometry.empty() || !pres.camera_geometry.IsCutout(1U) ||
            pres.camera_geometry.IsCutout(0U))
        {
            return false;
        }
        pres.environment_texture_slots[0U] = 1U;
        if (pres.environment_texture_slots.size() > 1U)
            pres.environment_texture_slots[1U] = 0U;
        return true;
    }

    [[nodiscard]] static float ActiveCameraDistanceToNonSandboxPlayer(
        const OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr ||
            app.diagnostic_scene_presentation_->tactical_runtime == nullptr)
        {
            return 0.0F;
        }
        const auto& m = app.diagnostic_scene_presentation_->camera.world_to_view.row_major;
        const asset::Float3IR& p =
            app.diagnostic_scene_presentation_->tactical_runtime->session.character.position;
        const float vx = m[0U] * p.x + m[1U] * p.y + m[2U] * p.z + m[3U];
        const float vy = m[4U] * p.x + m[5U] * p.y + m[6U] * p.z + m[7U];
        const float vz = m[8U] * p.x + m[9U] * p.y + m[10U] * p.z + m[11U];
        return std::hypot(vx, vy, vz);
    }

    [[nodiscard]] static asset::Float3IR NonSandboxPlayerPosition(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return {};
        return app.diagnostic_scene_presentation_->tactical_runtime->session.character.position;
    }

    [[nodiscard]] static std::size_t NonSandboxEnvironmentSlotCount(
        const OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr)
            return 0U;
        return app.diagnostic_scene_presentation_->environment_texture_slots.size();
    }

    [[nodiscard]] static bool SetNonSandboxEnvironmentTextureSlotForTest(
        OmegaApp& app, const std::size_t index, const std::uint16_t slot) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr ||
            index >= app.diagnostic_scene_presentation_->environment_texture_slots.size())
        {
            return false;
        }
        app.diagnostic_scene_presentation_->environment_texture_slots[index] = slot;
        return true;
    }

    [[nodiscard]] static bool CycleNonSandboxPopCameraForTest(OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr)
            return false;
        auto& pres = *app.diagnostic_scene_presentation_;
        if (pres.pop_cameras.empty())
        {
            const asset::Float3IR p = HasNonSandboxTacticalRuntime(app)
                ? pres.tactical_runtime->session.character.position
                : asset::Float3IR{};
            retail::PopCameraPlacement cam{};
            cam.id = 1U;
            cam.params = {
                p.x + 12.0F, p.y + 12.0F, p.z + 8.0F,
                1.0F, 0.0F, 0.0F,
                0.0F, 0.0F, 1.0F,
                0.0F, 1.0F, 0.0F,
            };
            pres.pop_cameras.push_back(cam);
        }
        return app.CycleNonSandboxPopCameraPreset();
    }

    [[nodiscard]] static std::optional<std::size_t> NonSandboxActivePopCameraIndex(
        const OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr)
            return std::nullopt;
        return app.diagnostic_scene_presentation_->active_pop_camera_index;
    }

    static void ClearNonSandboxPopCameraIndexForTest(OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ != nullptr)
            app.diagnostic_scene_presentation_->active_pop_camera_index.reset();
    }

    [[nodiscard]] static std::size_t NonSandboxAvailableLevelCount(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return 0U;
        return app.diagnostic_scene_presentation_->tactical_runtime->available_level_codes.size();
    }

    [[nodiscard]] static bool NonSandboxCheckpointPromptOpen(const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        return app.diagnostic_scene_presentation_->tactical_runtime->checkpoint_prompt_open;
    }

    [[nodiscard]] static std::uint32_t NonSandboxMissionElapsedMs(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return 0U;
        return app.diagnostic_scene_presentation_->tactical_runtime->session.mission_elapsed_ms;
    }

    static void SetNonSandboxMuzzleFlashForTest(OmegaApp& app, const float seconds) noexcept
    {
        app.muzzle_flash_remaining_seconds_ = seconds;
    }

    [[nodiscard]] static std::size_t PcSaveSlotsSelectedSlot(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_save_slots == nullptr)
        {
            return 0U;
        }
        return app.telemetry_and_panel_state_->pc_save_slots->selected_slot;
    }

    [[nodiscard]] static bool NonSandboxCommonModelsSelected(const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        return app.diagnostic_scene_presentation_->tactical_runtime->common_models_selected;
    }

    [[nodiscard]] static const LevelAudioPreview* NonSandboxAudioPreview(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return nullptr;
        return &app.diagnostic_scene_presentation_->tactical_runtime->audio_preview;
    }

    [[nodiscard]] static bool NonSandboxFireClipResident(const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        const auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        return rt.audio_stream != nullptr && !rt.fire_clip.IsNull() &&
            rt.audio_stream->HasClip(rt.fire_clip);
    }

    [[nodiscard]] static bool NonSandboxDetailsTextureValid(const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        return app.diagnostic_scene_presentation_->tactical_runtime->details_texture.valid();
    }

    [[nodiscard]] static bool ApplyTexturedLevelSceneCameraForTest(
        OmegaApp& app, const asset::SceneCameraIR& cam)
    {
        return app.ApplyTexturedLevelSceneCamera(cam).has_value();
    }

    [[nodiscard]] static double ActiveCameraProjectionFarPlane(const OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr)
            return 0.0;
        const auto& pm = app.diagnostic_scene_presentation_->camera.view_to_clip.row_major;
        const double denom = static_cast<double>(pm[10U]) - 1.0;
        if (!(denom > 0.0) || !std::isfinite(denom))
            return 0.0;
        return -static_cast<double>(pm[11U]) / denom;
    }

    [[nodiscard]] static float NonSandboxAimCameraBlend(const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return 0.0F;
        return app.diagnostic_scene_presentation_->tactical_runtime->aim_camera_blend;
    }

    [[nodiscard]] static double ActiveCameraVerticalFovRadians(const OmegaApp& app) noexcept
    {
        if (app.diagnostic_scene_presentation_ == nullptr)
            return 0.0;
        const double f = static_cast<double>(
            app.diagnostic_scene_presentation_->camera.view_to_clip.row_major[5U]);
        if (!(f > 0.0) || !std::isfinite(f))
            return 0.0;
        return 2.0 * std::atan(1.0 / f);
    }

    static void SetNonSandboxSlotWeaponArchetypeForTest(
        OmegaApp& app, const std::size_t slot,
        const content::WeaponMeshArchetype archetype) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) || slot >= 3U)
            return;
        app.diagnostic_scene_presentation_->tactical_runtime->slot_weapon_archetypes[slot] =
            archetype;
    }

    static void SetNonSandboxCrouchReloadAndRecoilForTest(
        OmegaApp& app, const bool crouching, const float reload_remaining,
        const bool aiming, const float recoil_pitch) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return;
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        rt.prev_player_crouching = crouching;
        rt.player_reload_anim_remaining_seconds = reload_remaining;
        rt.player_aiming = aiming;
        rt.recoil_kick_state.pitch_radians = recoil_pitch;
        rt.recoil_kick_state.yaw_jitter_radians = 0.0F;
    }

    [[nodiscard]] static bool EnsureNonSandboxPickupMeshForTest(OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return false;
        return app.EnsureNonSandboxPickupMesh(
            *app.diagnostic_scene_presentation_->tactical_runtime);
    }

    [[nodiscard]] static float NonSandboxCameraStanceHeightOffset(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app))
            return 0.0F;
        return app.diagnostic_scene_presentation_->tactical_runtime->camera_stance_height_offset;
    }

    [[nodiscard]] static bool OpenPauseMenuForTest(OmegaApp& app) noexcept
    {
        return app.OpenPauseMenu();
    }

    static void ClosePauseMenuForTest(OmegaApp& app) noexcept
    {
        app.ClosePauseMenu();
    }

    static void SetPauseMenuHoverForTest(
        OmegaApp& app, const PcPauseMenuHitResult hover) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_pause_menu == nullptr)
        {
            return;
        }
        app.telemetry_and_panel_state_->pc_pause_menu->hover = hover;
        app.telemetry_and_panel_state_->pc_pause_menu->dirty = false;
    }

    [[nodiscard]] static PcPauseMenuHitResult PauseMenuHoverForTest(
        const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_pause_menu == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->pc_pause_menu->hover;
    }

    static void SetSaveSlotsHoverForTest(
        OmegaApp& app, const PcSaveSlotsHitResult hover) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_save_slots == nullptr)
        {
            return;
        }
        app.telemetry_and_panel_state_->pc_save_slots->hover = hover;
        app.telemetry_and_panel_state_->pc_save_slots->dirty = true;
        static_cast<void>(app.RefreshPcSaveSlotsPanel());
    }

    [[nodiscard]] static PcSaveSlotsHitResult SaveSlotsHoverForTest(
        const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_save_slots == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->pc_save_slots->hover;
    }

    [[nodiscard]] static std::span<const std::byte> PcSaveSlotsPixelsForTest(
        const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_save_slots == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->pc_save_slots->pixels;
    }

    static void HandleDebriefHoverForTest(
        OmegaApp& app, const std::optional<PreviewPointerSample>& pointer,
        const bool clear_hover) noexcept
    {
        app.HandleNonSandboxDebriefMouseHover(pointer, clear_hover);
    }

    [[nodiscard]] static PcDebriefHitResult DebriefHoverForTest(
        const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_debrief == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->pc_debrief->hover;
    }

    static void ClearNonSandboxDebriefForTest(OmegaApp& app) noexcept
    {
        if (HasNonSandboxTacticalRuntime(app))
            app.diagnostic_scene_presentation_->tactical_runtime->mission_debrief_open = false;
        app.ReleasePcDebriefPanel();
        app.RefreshEnhancedTacticalHud();
    }

    [[nodiscard]] static std::uint32_t NonSandboxJumpsPlayed(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->jumps_played
            : 0U;
    }

    [[nodiscard]] static std::uint32_t NonSandboxLandsPlayed(const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->lands_played
            : 0U;
    }

    [[nodiscard]] static std::array<float, 3> NonSandboxAimForward(
        const OmegaApp& app) noexcept
    {
        return HasNonSandboxTacticalRuntime(app)
            ? app.diagnostic_scene_presentation_->tactical_runtime->aim_forward
            : std::array<float, 3>{0.0F, 1.0F, 0.0F};
    }

    static void HandleBriefingRoomMouseHoverForTest(
        OmegaApp& app, const std::optional<PreviewPointerSample>& pointer,
        const bool clear_hover) noexcept
    {
        app.HandleBriefingRoomMouseHover(pointer, clear_hover);
    }

    [[nodiscard]] static OmegaApp::CommandCenterHitResult CommandCenterHoverForTest(
        const OmegaApp& app) noexcept
    {
        return app.telemetry_and_panel_state_ != nullptr
            ? app.telemetry_and_panel_state_->command_center_hover
            : OmegaApp::CommandCenterHitResult{};
    }

    [[nodiscard]] static bool SeedPeekingCoverNpcForTest(OmegaApp& app)
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return false;
        }
        auto& rt = *app.diagnostic_scene_presentation_->tactical_runtime;
        TacticalWorldSnapshot snap = rt.mission_world->CaptureCheckpoint(rt.session);
        if (snap.npcs.empty())
            return false;
        MissionNpcEntry& npc = snap.npcs[0U];
        npc.defeated = false;
        npc.health.alive = true;
        npc.health.hitpoints = 100.0F;
        npc.ai.state = gameplay::NpcState::Alerted;
        npc.was_alerted = true;
        npc.cover_box_index = 0;
        npc.in_cover = true;
        npc.peeking_from_cover = true;
        npc.cover_cycle_seconds = 1.60F;
        npc.burst_shots_remaining = 2U;
        npc.character.position = {
            rt.session.character.position.x,
            rt.session.character.position.y + 16.5F,
            rt.session.character.position.z,
        };
        npc.character.grounded = true;
        return rt.mission_world->RestoreCheckpoint(rt.session, snap);
    }

    [[nodiscard]] static bool FirstNonSandboxNpcPeekingForTest(
        const OmegaApp& app) noexcept
    {
        if (!HasNonSandboxTacticalRuntime(app) ||
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
        {
            return false;
        }
        const auto npcs =
            app.diagnostic_scene_presentation_->tactical_runtime->mission_world->npcs();
        return !npcs.empty() && npcs[0U].in_cover && npcs[0U].peeking_from_cover;
    }

    static void ClearSubtitlesForTest(OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ != nullptr)
            app.telemetry_and_panel_state_->subtitle_queue.Clear();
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
        std::cerr << "FAILED: " << label << '\n';
        ++g_failures;
    }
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

void WriteText(std::vector<std::byte>& bytes, const std::size_t offset,
    const std::string_view text)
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

[[nodiscard]] std::vector<std::byte> MakeWeaponStripSkm(
    const float length_m, const float width_m, const float height_m)
{
    const auto to_fp = [](const float v) -> std::int16_t {
        return static_cast<std::int16_t>(std::lround(v * 256.0F));
    };
    const auto push_u8 = [](std::vector<std::byte>& b, const std::uint8_t v) {
        b.push_back(static_cast<std::byte>(v));
    };
    const auto push_u16 = [&](std::vector<std::byte>& b, const std::uint16_t v) {
        push_u8(b, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(b, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    constexpr std::uint8_t kVertCount = 28U;
    static_assert((kVertCount % 4U) == 0U && kVertCount <= 30U);
    std::vector<std::byte> chunk;
    const auto push_vif = [&](const std::uint8_t cmd, const std::uint8_t num,
                              const std::uint16_t imm) {
        AppendU32(chunk, static_cast<std::uint32_t>(imm) |
                             (static_cast<std::uint32_t>(num) << 16U) |
                             (static_cast<std::uint32_t>(cmd) << 24U));
    };
    push_vif(0x6CU, 1U, 117U);
    AppendF32(chunk, 0.0F);
    AppendF32(chunk, 1.0F);
    AppendF32(chunk, -1.0F);
    AppendF32(chunk, 16.0F);
    push_vif(0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
    push_u16(chunk, 0U);
    push_u16(chunk, kVertCount);
    push_u16(chunk, 133U);
    push_u16(chunk, 0U);
    push_u16(chunk, kVertCount);
    push_u16(chunk, kVertCount);
    push_u16(chunk, 1U);
    push_u16(chunk, 3U);
    push_vif(0x05U, 0U, 1U);
    push_vif(0x6DU, static_cast<std::uint8_t>(kVertCount * 2U), 0x4004U);
    for (std::uint8_t vi = 0U; vi < kVertCount; ++vi)
    {
        const float t = static_cast<float>(vi) / static_cast<float>(kVertCount - 1U);
        const float px = (vi & 1U) != 0U ? width_m : 0.0F;
        const float py = length_m * t;
        const float pz = (vi & 2U) != 0U ? height_m : 0.0F;
        push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(to_fp(px)) + 32768));
        push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(to_fp(py)) + 32768));
        push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(to_fp(pz)) + 32768));
        push_u16(chunk, 32768U);
        push_u16(chunk, 32512U);
        push_u16(chunk, 32768U);
        push_u16(chunk, 33024U);
        push_u16(chunk, 33280U);
    }
    push_vif(0x05U, 0U, 0U);
    push_vif(0x6EU, static_cast<std::uint8_t>(kVertCount / 4U), 80U);
    for (std::uint8_t vi = 0U; vi < kVertCount; ++vi)
        push_u8(chunk, static_cast<std::uint8_t>((vi < 2U ? 0x80U : 0x00U) | vi));
    push_vif(0x14U, 0U, 0U);
    while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
        AppendU32(chunk, 0U);
    std::vector<std::byte> file;
    push_u8(file, 1U);
    push_u8(file, 3U);
    push_u8(file, static_cast<std::uint8_t>(chunk.size() / 16U));
    push_u8(file, kVertCount);
    while ((file.size() % 16U) != 0U)
        push_u8(file, 0U);
    file.insert(file.end(), chunk.begin(), chunk.end());
    return file;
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
    WriteU32(bytes, 4U, 0U);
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

[[nodiscard]] std::vector<std::byte> MakeMultiCellPop(
    const std::span<const std::string> vum_names)
{
    std::vector<std::byte> bytes;
    AppendU32(bytes, 70U);
    AppendText(bytes, "TER:");
    AppendU32(bytes, static_cast<std::uint32_t>(vum_names.size()));
    std::uint32_t observed_index = 10U;
    for (const std::string& vum_name : vum_names)
    {
        AppendU32(bytes, 4U);
        AppendU32(bytes, observed_index);
        observed_index += 10U;
        AppendText(bytes, vum_name);
        bytes.push_back(std::byte{0U});
        while ((bytes.size() % 4U) != 0U)
            bytes.push_back(std::byte{0U});
    }
    AppendText(bytes, "GOB:");
    AppendText(bytes, "NPC:");
    AppendU32(bytes, 0U);
    AppendText(bytes, "WPN:");
    AppendU32(bytes, 0U);
    AppendText(bytes, "NOD:");
    AppendU32(bytes, 0U);
    AppendText(bytes, "GEN:");
    AppendU32(bytes, 0U);
    AppendText(bytes, "BOX:");
    AppendU32(bytes, 1U);
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeVumMaterialMatchedUsn1(
    const std::string_view matched_tex_name,
    const float min_x, const float max_x, const float min_y, const float max_y)
{
    constexpr std::string_view kUnusedName = "UNUSED.TGA";
    const std::size_t raw_names_bytes =
        (kUnusedName.size() + 1U) + (matched_tex_name.size() + 1U);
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

    auto append_vif_code = [](std::vector<std::byte>& out,
                              const std::uint8_t cmd,
                              const std::uint8_t num,
                              const std::uint16_t immediate) {
        out.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(immediate & 0xFFU)));
        out.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((immediate >> 8U) & 0xFFU)));
        out.push_back(static_cast<std::byte>(num));
        out.push_back(static_cast<std::byte>(cmd));
    };
    auto append_u16 = [](std::vector<std::byte>& out, const std::uint16_t value) {
        out.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(value & 0xFFU)));
        out.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((value >> 8U) & 0xFFU)));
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
    WriteText(bytes, 112U + kUnusedName.size() + 1U, matched_tex_name);

    auto write_single_mtrl = [&](const std::size_t off, const std::uint32_t name_idx) {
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
    write_single_mtrl(first_material, 0U);
    write_single_mtrl(second_material, 1U);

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

[[nodiscard]] std::vector<std::byte> MakeVumMaterialMatchedUsn1WithBlend(
    const std::string_view matched_tex_name,
    const float min_x, const float max_x, const float min_y, const float max_y,
    const bool enable_abe, const std::uint32_t alpha_low_byte,
    const bool enable_fge = false)
{
    constexpr std::string_view kUnusedName = "UNUSED.TGA";
    const std::size_t raw_names_bytes =
        (kUnusedName.size() + 1U) + (matched_tex_name.size() + 1U);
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
    // 256-byte grouped middle span (in IsObservedMiddleSpan {16,256,480,704}) carries
    // GS ALPHA_1 (0x42) at +0x20, first final_ref at +0x74, and second final_ref at +0xF4.
    const std::uint32_t payload_b = payload_a + 256U;

    auto append_vif_code = [](std::vector<std::byte>& out,
                              const std::uint8_t cmd,
                              const std::uint8_t num,
                              const std::uint16_t immediate) {
        out.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(immediate & 0xFFU)));
        out.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((immediate >> 8U) & 0xFFU)));
        out.push_back(static_cast<std::byte>(num));
        out.push_back(static_cast<std::byte>(cmd));
    };
    auto append_u16 = [](std::vector<std::byte>& out, const std::uint16_t value) {
        out.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(value & 0xFFU)));
        out.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((value >> 8U) & 0xFFU)));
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

    // 6-quadword V4-32 batch header carrying anchor AABB, 12 single-strip slots,
    // vertex count marker (0x8004), and GIFtag gif_hi (bit 21 = PRIM.ABE).
    append_vif_code(final_payload, 0x6CU, 6U, 0U);
    AppendF32(final_payload, min_x);
    AppendF32(final_payload, min_y);
    AppendF32(final_payload, 0.0F);
    AppendF32(final_payload, 1.0F);
    AppendF32(final_payload, max_x);
    AppendF32(final_payload, max_y);
    AppendF32(final_payload, 1.0F);
    AppendF32(final_payload, 1.0F);
    for (int slot = 0; slot < 12; ++slot)
        AppendU32(final_payload, 2U);
    AppendU32(final_payload, 0x8004U);
    AppendU32(final_payload,
        (enable_abe ? (std::uint32_t{1U} << 21U) : 0U) |
        (enable_fge ? (std::uint32_t{1U} << 20U) : 0U));
    AppendU32(final_payload, 0U);
    AppendU32(final_payload, 0U);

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
    final_payload.resize(final_payload.size() + 32U, std::byte{0U});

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
    WriteText(bytes, 112U + kUnusedName.size() + 1U, matched_tex_name);

    auto write_single_mtrl = [&](const std::size_t off, const std::uint32_t name_idx) {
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
    write_single_mtrl(first_material, 0U);
    write_single_mtrl(second_material, 1U);

    WriteU32(bytes, metadata_t + 8U, metadata_q);
    WriteU32(bytes, metadata_t + 12U, 1U);
    WriteU32(bytes, metadata_q + 4U, payload_a);
    if (alpha_low_byte != 0U)
    {
        WriteU32(bytes, payload_a + 0x20U, alpha_low_byte);
        WriteU32(bytes, payload_a + 0x24U, 0U);
        WriteU32(bytes, payload_a + 0x28U, 0x42U);
        WriteU32(bytes, payload_a + 0x2CU, 0U);
    }
    WriteU32(bytes, payload_a + 0x74U, payload_b + 16U);
    WriteU32(bytes, metadata_q + 12U, primary_end - 28U);
    WriteU32(bytes, metadata_p, primary_end - 24U);
    WriteU32(bytes, payload_a + 0xF4U, primary_end - 16U);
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
    WriteU16(bytes, 0x02U, 0U);
    WriteU16(bytes, 0x04U, kWidth);
    WriteU16(bytes, 0x06U, kHeight);
    WriteU16(bytes, 0x08U, 24U);
    WriteU16(bytes, 0x0AU, 0x01U);
    WriteU16(bytes, 0x0CU, 1U);
    WriteU16(bytes, 0x0EU, 1U);
    WriteU16(bytes, 0x22U, 1U);
    WriteU16(bytes, 0x24U, 1U);
    WriteU16(bytes, 0x26U, 0U);
    WriteU16(bytes, 0x34U, static_cast<std::uint16_t>(kDescriptorBytes));
    WriteU16(bytes, 0x36U, 0U);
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
    WriteU32(block, kObject + 0x54U, 0U);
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

[[nodiscard]] std::vector<std::byte> MakeTranslucent32Tdx8x8(
    const std::uint8_t color_bias, const std::uint8_t gs_alpha)
{
    constexpr std::uint16_t kWidth = 8U;
    constexpr std::uint16_t kHeight = 8U;
    constexpr std::uint32_t kDescriptorBytes = 128U;
    constexpr std::uint32_t kPrimaryBase = 0x20U;
    constexpr std::uint32_t kPrimaryStart = kPrimaryBase + kDescriptorBytes;
    constexpr std::uint32_t kPayloadBytes = kWidth * kHeight * 4U;
    constexpr std::uint32_t kStride = kPrimaryStart + kPayloadBytes;

    std::vector<std::byte> bytes(64U, std::byte{0U});
    WriteU16(bytes, 0x00U, 5U);
    WriteU16(bytes, 0x02U, 0U);
    WriteU16(bytes, 0x04U, kWidth);
    WriteU16(bytes, 0x06U, kHeight);
    WriteU16(bytes, 0x08U, 32U);
    WriteU16(bytes, 0x0AU, 0x00U);
    WriteU16(bytes, 0x0CU, 1U);
    WriteU16(bytes, 0x0EU, 1U);
    WriteU16(bytes, 0x22U, 1U);
    WriteU16(bytes, 0x24U, 1U);
    WriteU16(bytes, 0x26U, 0U);
    WriteU16(bytes, 0x34U, static_cast<std::uint16_t>(kDescriptorBytes));
    WriteU16(bytes, 0x36U, 0U);
    WriteU32(bytes, 0x38U, kStride);

    std::vector<std::byte> block(kStride, std::byte{0U});
    WriteU32(block, 0x00U, 0x20U);
    WriteU32(block, 0x18U, kPrimaryBase);
    WriteU32(block, 0x1CU, kPrimaryBase);
    constexpr std::size_t kObject = kPrimaryBase + 0x20U;
    WriteU32(block, kObject + 0x04U, 0x00U << 24U);
    WriteU32(block, kObject + 0x20U, kWidth);
    WriteU32(block, kObject + 0x24U, kHeight);
    WriteU32(block, kObject + 0x40U, kPayloadBytes / 4U);
    WriteU32(block, kObject + 0x54U, 0U);
    for (std::uint32_t y = 0U; y < kHeight; ++y)
    {
        for (std::uint32_t x = 0U; x < kWidth; ++x)
        {
            const std::size_t off = kPrimaryStart + (y * kWidth + x) * 4U;
            block[off + 0U] = static_cast<std::byte>(
                static_cast<std::uint8_t>((200U - x * 12U + color_bias) & 0xFFU));
            block[off + 1U] = static_cast<std::byte>(
                static_cast<std::uint8_t>((64U + y * 20U + color_bias) & 0xFFU));
            block[off + 2U] = static_cast<std::byte>(
                static_cast<std::uint8_t>((40U + (x + y) * 10U) & 0xFFU));
            block[off + 3U] = static_cast<std::byte>(gs_alpha);
        }
    }
    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeSwizzledIndexed8Tdx32x32(
    const bool include_lower_planes)
{
    constexpr std::uint16_t kWidth = 32U;
    constexpr std::uint16_t kHeight = 32U;
    constexpr std::uint32_t kUploadWidth = 16U;
    constexpr std::uint32_t kUploadHeight = 16U;
    const std::uint32_t plane_count = include_lower_planes ? 3U : 1U;
    const std::uint32_t kDescriptorBytes = plane_count * 128U;
    constexpr std::uint32_t kPrimaryBase = 0xA0U;
    constexpr std::uint32_t kSecondaryBase = 0x20U;
    const std::uint32_t kPaletteTarget = kSecondaryBase + kDescriptorBytes + 128U;
    const std::uint32_t kPrimaryStart = kPrimaryBase + kDescriptorBytes + 0x400U;
    constexpr std::uint32_t kPrimaryBytes = kUploadWidth * kUploadHeight * 4U;
    const std::uint32_t kStride = kPrimaryStart + kPrimaryBytes +
        (include_lower_planes ? (8U * 8U + 4U * 4U) * 4U : 0U);

    std::vector<std::byte> bytes(64U, std::byte{0U});
    WriteU16(bytes, 0x00U, 5U);
    WriteU16(bytes, 0x02U, 1U);
    WriteU16(bytes, 0x04U, kWidth);
    WriteU16(bytes, 0x06U, kHeight);
    WriteU16(bytes, 0x08U, 8U);
    WriteU16(bytes, 0x0AU, 0x13U);
    WriteU16(bytes, 0x0CU, 2U);
    WriteU16(bytes, 0x0EU, 4U);
    WriteU16(bytes, 0x10U, 16U);
    WriteU16(bytes, 0x12U, 16U);
    WriteU16(bytes, 0x14U, 32U);
    WriteU16(bytes, 0x18U, 1U);
    WriteU16(bytes, 0x1AU, 4U);
    WriteU16(bytes, 0x22U, 1U);
    WriteU16(bytes, 0x24U, static_cast<std::uint16_t>(plane_count));
    WriteU16(bytes, 0x26U, 1U);
    WriteU16(bytes, 0x34U, static_cast<std::uint16_t>(kDescriptorBytes));
    WriteU16(bytes, 0x36U, 128U);
    WriteU32(bytes, 0x38U, kStride);

    std::vector<std::byte> block(kStride, std::byte{0U});
    WriteU32(block, 0x00U, 0x20U);
    WriteU32(block, 0x14U, 0x20U);
    WriteU32(block, 0x18U, kPrimaryBase);
    WriteU32(block, 0x1CU, kSecondaryBase);

    constexpr std::size_t kPrimaryObj = kPrimaryBase + 0x20U;
    WriteU32(block, kPrimaryObj + 0x04U, 0x00U << 24U);
    WriteU32(block, kPrimaryObj + 0x20U, kUploadWidth);
    WriteU32(block, kPrimaryObj + 0x24U, kUploadHeight);
    WriteU32(block, kPrimaryObj + 0x40U, kPrimaryBytes / 4U);
    WriteU32(block, kPrimaryObj + 0x54U, 0U);

    if (include_lower_planes)
    {
        std::uint32_t data_offset = kPrimaryBytes;
        for (std::uint32_t index = 1U; index < plane_count; ++index)
        {
            const std::uint32_t extent = kUploadWidth >> index;
            const std::uint32_t relative_object = 0x20U + index * 128U;
            const std::size_t object = kPrimaryBase + relative_object;
            WriteU32(block, index * 4U, relative_object);
            WriteU32(block, object + 0x04U, 0U);
            WriteU32(block, object + 0x20U, extent);
            WriteU32(block, object + 0x24U, extent);
            WriteU32(block, object + 0x40U, extent * extent);
            WriteU32(block, object + 0x54U, data_offset);
            data_offset += extent * extent * 4U;
        }
    }

    constexpr std::size_t kPaletteObj = kSecondaryBase + 0x20U;
    WriteU32(block, kPaletteObj + 0x04U, 0U);
    WriteU32(block, kPaletteObj + 0x20U, 16U);
    WriteU32(block, kPaletteObj + 0x24U, 16U);
    WriteU32(block, kPaletteObj + 0x40U, 256U);
    WriteU32(block, kPaletteObj + 0x54U, 0U);

    for (std::uint32_t entry = 0U; entry < 256U; ++entry)
    {
        const std::size_t off = kPaletteTarget + static_cast<std::size_t>(entry) * 4U;
        block[off + 0U] = static_cast<std::byte>(static_cast<std::uint8_t>((48U + entry) & 0xFFU));
        block[off + 1U] = static_cast<std::byte>(static_cast<std::uint8_t>((96U + (entry >> 1U)) & 0xFFU));
        block[off + 2U] = static_cast<std::byte>(static_cast<std::uint8_t>((160U ^ entry) & 0xFFU));
        block[off + 3U] = std::byte{0x80U};
    }

    std::vector<std::byte> gs_mem(8192U, std::byte{0U});
    for (std::uint32_t y = 0U; y < kHeight; ++y)
    {
        for (std::uint32_t x = 0U; x < kWidth; ++x)
        {
            const auto addr = omega::retail::GsPsmt8ByteAddress(0U, 2U, x, y);
            if (addr && *addr < gs_mem.size())
            {
                gs_mem[*addr] = static_cast<std::byte>(
                    static_cast<std::uint8_t>((x * 7U + y * 11U) & 0xFFU));
            }
        }
    }
    std::size_t dst = kPrimaryStart;
    for (std::uint32_t uy = 0U; uy < kUploadHeight; ++uy)
    {
        for (std::uint32_t ux = 0U; ux < kUploadWidth; ++ux)
        {
            const auto word_addr = omega::retail::GsPsmct32WordAddress(0U, 1U, ux, uy);
            if (word_addr && static_cast<std::size_t>(*word_addr) * 4U + 4U <= gs_mem.size())
            {
                const std::size_t src = static_cast<std::size_t>(*word_addr) * 4U;
                block[dst + 0U] = gs_mem[src + 0U];
                block[dst + 1U] = gs_mem[src + 1U];
                block[dst + 2U] = gs_mem[src + 2U];
                block[dst + 3U] = gs_mem[src + 3U];
            }
            dst += 4U;
        }
    }
    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

[[nodiscard]] bool WriteMountedRootHeader(const std::filesystem::path& root)
{
    return WriteFileText(root / "SYSTEM.CNF",
               "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n") &&
           WriteFileText(root / "SCUS_972.64", "synthetic boot placeholder");
}

[[nodiscard]] bool WriteMountedLevel(const std::filesystem::path& root,
    const std::string_view level_code, const std::size_t material_count,
    const bool include_matched_textures, const bool first_texture_mipmapped)
{
    const std::filesystem::path level_dir = root / "GAMEDATA" / level_code;
    std::vector<std::string> vum_names;
    std::vector<HogMember> data_members;
    std::vector<HogMember> tex_members;
    vum_names.reserve(material_count);
    data_members.reserve(material_count);
    if (include_matched_textures)
        tex_members.reserve(material_count);

    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(40.0F, 0.0F);
    const std::vector<std::byte> mip_tdx =
        first_texture_mipmapped ? MakeSwizzledIndexed8Tdx32x32(true) : std::vector<std::byte>{};
    const std::vector<std::byte> plain_tdx_a = MakeDirect24Tdx8x8(0U);
    const std::vector<std::byte> plain_tdx_b = MakeDirect24Tdx8x8(64U);

    for (std::size_t i = 0U; i < material_count; ++i)
    {
        const std::string idx = std::to_string(1000U + i).substr(1U);
        const std::string cell_stem = "C" + idx;
        const std::string vum_name = cell_stem + ".VUM";
        const std::string hog_name = cell_stem + ".HOG";
        const std::string tex_name = "M" + idx + ".TGA";
        const std::string tdx_name = "M" + idx + ".TDX";
        vum_names.push_back(vum_name);

        // Half-step grid offset ensures no VUM anchor vertex lands on the (0,0,0) null-slot sentinel.
        const float x0 = -22.0F + static_cast<float>(i % 10U) * 4.0F;
        const float y0 = -22.0F + static_cast<float>(i / 10U) * 4.0F;
        std::vector<HogMember> cell_members;
        cell_members.push_back(HogMember{
            .name = vum_name,
            .payload = MakeVumMaterialMatchedUsn1(tex_name, x0, x0 + 3.5F, y0, y0 + 3.5F),
        });
        cell_members.push_back(HogMember{.name = "F" + idx + ".COL", .payload = col_floor});
        data_members.push_back(HogMember{.name = hog_name, .payload = MakeHog(cell_members, 11U)});

        if (include_matched_textures)
        {
            tex_members.push_back(HogMember{
                .name = tdx_name,
                .payload = (i == 0U && first_texture_mipmapped)
                    ? mip_tdx
                    : ((i % 2U == 0U) ? plain_tdx_a : plain_tdx_b),
            });
        }
    }
    if (!include_matched_textures)
    {
        tex_members.push_back(HogMember{.name = "OTHER.TDX", .payload = plain_tdx_a});
    }

    const std::vector<std::byte> pop_bytes = MakeMultiCellPop(vum_names);
    const std::vector<std::byte> data_hog = MakeHog(data_members);
    const std::vector<std::byte> tex_hog = MakeHog(tex_members);
    const std::vector<std::byte> maptex_hog = MakeHog({});
    return WriteFileBytes(level_dir / "DATA.POP", pop_bytes) &&
           WriteFileBytes(level_dir / "DATA.HOG", data_hog) &&
           WriteFileBytes(level_dir / "TEX.HOG", tex_hog) &&
           WriteFileBytes(level_dir / "MAPTEX.HOG", maptex_hog);
}

[[nodiscard]] std::size_t CountNonClearPixels(
    const std::span<const omega::runtime::RenderClearColorRgba8> pixels,
    const omega::runtime::RenderClearColorRgba8 clear_color) noexcept
{
    std::size_t count = 0U;
    for (const auto& px : pixels)
    {
        if (px.red != clear_color.red || px.green != clear_color.green ||
            px.blue != clear_color.blue)
        {
            ++count;
        }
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

void TestLevelSceneFramingMath()
{
    omega::app::LevelSceneBounds empty{};
    Check(!omega::app::FrameLevelSceneCamera(empty).has_value(),
        "empty bounds fail closed");

    const std::array<omega::asset::Float3IR, 3U> bad_and_good{{
        {.x = std::numeric_limits<float>::quiet_NaN(), .y = 0.0F, .z = 0.0F},
        {.x = -10.0F, .y = -5.0F, .z = 0.0F},
        {.x = 10.0F, .y = 5.0F, .z = 4.0F},
    }};
    omega::app::LevelSceneBounds bounds{};
    Check(!bounds.Include(bad_and_good) && bounds.valid &&
              bounds.min.x == -10.0F && bounds.max.z == 4.0F,
        "non-finite vertices are flagged while finite vertices still populate bounds");

    const auto cam0 = omega::app::FrameLevelSceneCamera(bounds);
    const auto cam_orbit = omega::app::FrameLevelSceneCamera(
        bounds, omega::app::kLevelSceneAspectRatio, 0.25F, 0.85F);
    Check(cam0.has_value() && cam_orbit.has_value() && *cam0 != *cam_orbit,
        "framing and orbit/zoom produce distinct finite cameras");

    Check(!omega::app::FrameLevelSceneCamera(
               bounds, 0.0F, 0.0F, 1.0F).has_value() &&
              !omega::app::FrameLevelSceneCamera(
                  bounds, omega::app::kLevelSceneAspectRatio,
                  std::numeric_limits<float>::infinity(), 1.0F).has_value() &&
              !omega::app::FrameLevelSceneCamera(
                  bounds, omega::app::kLevelSceneAspectRatio, 0.0F, 0.0F).has_value(),
        "invalid aspect, orbit, or zoom fail closed");

    omega::app::LevelSceneBounds point_bounds{};
    const std::array<omega::asset::Float3IR, 1U> single{{{.x = 3.0F, .y = -2.0F, .z = 1.0F}}};
    Check(point_bounds.Include(single) &&
              omega::app::FrameLevelSceneCamera(point_bounds).has_value(),
        "degenerate single-point bounds still frame cleanly");

    omega::app::LevelSceneBounds inverted{
        .min = {.x = 5.0F, .y = 0.0F, .z = 0.0F},
        .max = {.x = -5.0F, .y = 0.0F, .z = 0.0F},
        .valid = true,
    };
    Check(!omega::app::FrameLevelSceneCamera(inverted).has_value(),
        "inverted manually-constructed bounds fail closed");

    Check(Access::MaximumLevelTextures() >= 715U &&
              omega::runtime::kMaximumRenderMeshDrawsPerFrame >= 768U,
        "shared textured-level draw/texture budget preserves the 715+ texture / 768 draw contract");
}

void TestNonSandboxMultiTextureAndLocomotion(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "multi_tex";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", 2U, true, true) &&
              WriteMountedLevel(root, "ITALY", 3U, true, false),
        "multi-texture mounted directory fixture writes cleanly");

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    {
        auto started = omega::runtime::StartContent(opts);
        auto config = omega::runtime::ParseConfigText("");
        Check(started.has_value() && config.has_value(), "multi-texture content starts cleanly");
        if (!started || !config)
            return;

        auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(*started));
        Check(created.has_value(), "non-sandbox OmegaApp boots mounted textured level");
        if (!created)
            return;
        auto app = std::move(*created);
        const auto gpu_active = Access::HostGpuSnapshot(app);
        const auto mesh_active = Access::HostMeshSnapshot(app);
        const auto input_counts = Access::InputBindingCounts(app);

        Check(!app.sandbox_3d_active() && !app.canonical_level_viewer_active() &&
                  app.textured_level_scene_active() && !Access::HasSandboxState(app) &&
                  !Access::HasActorMesh(app),
            "mounted level publishes textured scene outside --3d-sandbox and --canonical-level-view");
        Check(gpu_active.textures.slot_capacity == 2U * omega::runtime::kMaximumRenderMeshDrawsPerFrame &&
                  mesh_active.slot_capacity == 2U * omega::runtime::kMaximumRenderMeshDrawsPerFrame &&
                  input_counts.first > 26U && input_counts.second > 9U,
            "default pools widen and tactical bindings upgrade for mounted textured level");
        Check(Access::LevelTextureCount(app) == 2U &&
                  Access::TexturedDrawCount(app) == 2U &&
                  Access::LevelMipTextureCount(app) == 1U &&
                  Access::LevelFallbackBatchCount(app) == 0U &&
                  mesh_active.resident_slots == 2U,
            "both matched VUM batches and mipmapped + direct textures upload cleanly");

        auto run2 = app.Run(2, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
        const auto& draws = Access::ActiveMeshDrawList(app).commands();
        const auto clear = Access::ActiveClearColor(app);
        const auto frame = Access::CaptureCurrentFrame(app);
        constexpr omega::runtime::RenderClearColorRgba8 kExpectedClear{
            .red = 10U, .green = 15U, .blue = 26U, .alpha = 255U,
        };
        Check(run2.has_value() && run2->rendered_frames == 2 &&
                  draws.size() == 2U && draws[0U].texture.valid() && draws[1U].texture.valid() &&
                  draws[0U].texture != draws[1U].texture &&
                  Access::ActiveOverlayDrawList(app).commands().empty() &&
                  clear.red == kExpectedClear.red && clear.green == kExpectedClear.green &&
                  clear.blue == kExpectedClear.blue && clear.alpha == kExpectedClear.alpha &&
                  frame.has_value() && !frame->empty() &&
                  CountNonClearPixels(*frame, clear) > 0U,
            "DiagnosticPlay renders both distinct textured batches with tactical clear color, empty overlay, and non-clear pixels");

        // Drive real debug locomotion and verify camera/object-to-clip update without leaks.
        const auto camera_before = Access::SceneCamera(app);
        const auto clip_before = draws[0U].object_to_clip;
        {
            const ScopedWindowFocusLossDisabled focus_guard;
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
            Check(PushKey(SDL_SCANCODE_D, true), "locomotion key down pushes cleanly");
            Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(50));
            auto moved_run = app.Run(1);
            Check(PushKey(SDL_SCANCODE_D, false), "locomotion key up pushes cleanly");
            Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
            auto settled_run = app.Run(1);
            const auto& moved_draws = Access::ActiveMeshDrawList(app).commands();
            Check(moved_run.has_value() && settled_run.has_value() &&
                      Access::SceneCamera(app) != camera_before &&
                      moved_draws.size() == 2U && moved_draws[0U].object_to_clip != clip_before &&
                      Access::ActiveOverlayDrawList(app).commands().empty() &&
                      Access::HostGpuSnapshot(app).textures.resident_slots == gpu_active.textures.resident_slots &&
                      Access::HostMeshSnapshot(app).resident_slots == 2U,
                "locomotion updates textured scene camera and draw transforms with zero leaks and no overlay");
        }

        // Re-adopt another mounted level (ITALY, 3 materials) and confirm prior handles release.
        omega::runtime::LaunchOptions italy_opts{};
        italy_opts.data_root = root;
        italy_opts.level_code = "ITALY";
        auto italy_started = omega::runtime::StartContent(italy_opts);
        Check(italy_started.has_value(), "second mounted level starts cleanly");
        if (italy_started)
        {
            auto adopted = Access::AdoptLevelContent(app, std::move(*italy_started));
            const auto gpu_italy = Access::HostGpuSnapshot(app);
            const auto mesh_italy = Access::HostMeshSnapshot(app);
            Check(adopted.has_value() && app.textured_level_scene_active() &&
                      Access::LevelTextureCount(app) == 3U &&
                      Access::TexturedDrawCount(app) == 3U &&
                      mesh_italy.resident_slots == 3U &&
                      gpu_italy.textures.resident_slots == gpu_active.textures.resident_slots + 1U,
                "re-adopting another level releases prior textures/meshes and publishes the new textured scene");
        }

        const std::size_t expected_released_textures = Access::LevelTextureCount(app);
        const std::size_t tex_before_release = Access::HostGpuSnapshot(app).textures.resident_slots;
        Access::ReleaseDiagnosticScene(app);
        const auto gpu_after = Access::HostGpuSnapshot(app);
        const auto mesh_after = Access::HostMeshSnapshot(app);
        Check(!app.textured_level_scene_active() &&
                  mesh_after.resident_slots == 0U &&
                  gpu_after.textures.resident_slots + expected_released_textures == tex_before_release,
            "teardown releases 100% of uploaded meshes and textures with zero residual residency");
    }

    // Verify RetailRequired with the same mounted level still fails closed (after prior SDL teardown).
    auto retail_started = omega::runtime::StartContent(opts);
    auto retail_cfg = omega::runtime::ParseConfigText("");
    Check(retail_started.has_value() && retail_cfg.has_value(),
        "RetailRequired mounted level startup and config parse succeed");
    if (retail_started && retail_cfg)
    {
        auto retail_created = Access::CreateNonSandbox(std::move(*retail_cfg), settings,
            std::move(*retail_started), false,
            omega::runtime::FrontEndPresentationMode::RetailRequired);
        Check(retail_created.has_value(), "RetailRequired non-sandbox app creates cleanly");
        if (retail_created)
        {
            auto retail_app = std::move(*retail_created);
            constexpr omega::runtime::RenderTexturePoolConfig kDefaultTex{};
            Check(!retail_app.textured_level_scene_active() &&
                      Access::LevelTextureCount(retail_app) == 0U &&
                      Access::HostGpuSnapshot(retail_app).textures.slot_capacity ==
                          kDefaultTex.slot_capacity &&
                      !retail_app.Run(1).has_value(),
                "RetailRequired neither widens pools nor adopts diagnostic textured level scenes and remains fail-closed");
            Access::ReleaseDiagnosticScene(retail_app);
        }
    }
}

void TestNonSandboxLargeMaterialBatching(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // 80 distinct materials exceed the legacy 64-slot texture and mesh pool defaults.
    constexpr std::size_t kMaterialCount = 80U;
    const std::filesystem::path root = work_dir / "large_batch";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", kMaterialCount, true, false),
        "80-material mounted directory fixture writes cleanly");

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(started.has_value() && config.has_value(), "80-material content starts cleanly");
    if (!started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(*started));
    Check(created.has_value(), "non-sandbox OmegaApp boots 80-material mounted level");
    if (!created)
        return;
    auto app = std::move(*created);
    const std::size_t tex_before_release = Access::HostGpuSnapshot(app).textures.resident_slots;
    Check(app.textured_level_scene_active() &&
              Access::LevelTextureCount(app) == kMaterialCount &&
              Access::TexturedDrawCount(app) == kMaterialCount &&
              Access::HostMeshSnapshot(app).resident_slots == kMaterialCount,
        "non-sandbox textured level publishes >64 distinct material batches cleanly");
    auto run1 = app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
    Check(run1.has_value() && run1->rendered_frames == 1 &&
              Access::ActiveMeshDrawList(app).commands().size() == kMaterialCount,
        "80-material textured level renders cleanly outside --3d-sandbox");
    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
              Access::HostGpuSnapshot(app).textures.resident_slots + kMaterialCount ==
                  tex_before_release,
        "80-material teardown releases every texture and mesh handle");
}

void TestUntexturedFallbackAndTightPoolRollback(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // Part A: Empty-VUM / unmatched textures fall back cleanly to untextured .COL.
    {
        const std::filesystem::path root = work_dir / "unmatched_vum";
        Check(WriteMountedRootHeader(root) &&
                  WriteMountedLevel(root, "MINSK", 2U, false, false),
            "unmatched-texture mounted directory fixture writes cleanly");
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto config = omega::runtime::ParseConfigText("");
        Check(started.has_value() && config.has_value(),
            "unmatched VUM mounted level startup and config parse succeed");
        if (started && config)
        {
            auto created = Access::CreateNonSandbox(
                std::move(*config), settings, std::move(*started));
            Check(created.has_value(), "unmatched VUM level boots cleanly via .COL fallback");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                Check(!app.textured_level_scene_active() &&
                          Access::HasActorMesh(app) &&
                          Access::LevelTextureCount(app) == 0U &&
                          Access::TexturedDrawCount(app) == 0U &&
                          Access::HostMeshSnapshot(app).resident_slots >= 2U,
                    "unmatched VUM falls back cleanly to BuildGlobalSpatialDiagnosticScene (.COL)");
                auto run1 = app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                Check(run1.has_value() && run1->rendered_frames == 1,
                    "unmatched VUM .COL fallback renders cleanly");
                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              gpu_before.textures.resident_slots,
                    "unmatched VUM fallback teardown leaves zero leaked handles");
            }
        }
    }

    // Part B: Tight custom texture pool rejects partial upload and rolls back with zero leaks.
    {
        const std::filesystem::path root = work_dir / "tight_pool";
        Check(WriteMountedRootHeader(root) &&
                  WriteMountedLevel(root, "MINSK", 2U, true, false),
            "tight-pool mounted directory fixture writes cleanly");
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "MINSK";
        auto probe_started = omega::runtime::StartContent(opts);
        auto probe_cfg = omega::runtime::ParseConfigText("");
        std::size_t baseline_app_textures = 0U;
        if (probe_started && probe_cfg)
        {
            // Measure baseline non-level texture count with an unmatched level or after release.
            auto probe = Access::CreateNonSandbox(
                std::move(*probe_cfg), settings, std::move(*probe_started));
            if (probe)
            {
                Access::ReleaseDiagnosticScene(*probe);
                baseline_app_textures = Access::HostGpuSnapshot(*probe).textures.resident_slots;
            }
        }
        Check(baseline_app_textures > 0U, "baseline app texture residency measured");

        auto started = omega::runtime::StartContent(opts);
        auto config = omega::runtime::ParseConfigText("");
        if (started && config && baseline_app_textures > 0U)
        {
            // Allow room for all baseline front-end textures plus ONLY ONE of the two level
            // textures: texture #0 uploads, texture #1 fails, and rollback must release #0!
            const omega::runtime::RenderTexturePoolConfig tight_pool{
                .slot_capacity = baseline_app_textures + 1U,
                .maximum_resident_logical_bytes = 64ULL * 1024ULL * 1024ULL,
            };
            auto created = Access::CreateNonSandbox(std::move(*config), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                tight_pool);
            Check(created.has_value(),
                "tight custom texture pool falls back cleanly to .COL instead of failing startup");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_snap = Access::HostGpuSnapshot(app);
                Check(!app.textured_level_scene_active() &&
                          Access::HasActorMesh(app) &&
                          Access::LevelTextureCount(app) == 0U &&
                          gpu_snap.textures.slot_capacity == tight_pool.slot_capacity &&
                          gpu_snap.textures.resident_slots == baseline_app_textures,
                    "tight texture pool is preserved, rolls back partial texture #0 with zero leaks, and keeps .COL");
                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              baseline_app_textures,
                    "tight-pool fallback teardown leaves zero residual mesh or texture handles");
            }
        }
    }
}

void TestEmptyManifestLegacyContract(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "empty_manifest";
    const std::vector<std::byte> tdx = MakeDirect24Tdx8x8(12U);
    const std::array<HogMember, 1U> tex_members{HogMember{.name = "A.TDX", .payload = tdx}};
    Check(WriteMountedRootHeader(root) &&
              WriteFileBytes(root / "GAMEDATA/TEST/TEX.HOG", MakeHog(tex_members)) &&
              WriteFileBytes(root / "GAMEDATA/TEST/UNUSED.HOG", MakeHog({})),
        "empty-manifest directory fixture writes cleanly");

    auto opened = omega::content::GameDataService::Open({.root = root});
    auto config = omega::runtime::ParseConfigText("");
    Check(opened.has_value() && config.has_value(), "empty-manifest game-data opens cleanly");
    if (!opened || !config)
        return;

    omega::runtime::ContentStartupState state;
    state.game_data.emplace(std::move(*opened));
    omega::asset::LevelManifestIR manifest;
    manifest.data_hog_source = omega::asset::SourceLocator{
        .game_path = "GAMEDATA/TEST/UNUSED.HOG",
        .hog_entries = {},
    };
    manifest.texture_sources = {omega::asset::SourceLocator{
        .game_path = "GAMEDATA/TEST/TEX.HOG",
        .hog_entries = {},
    }};
    auto store = omega::content::LevelTextureStore::Open(*state.game_data, manifest);
    Check(store.has_value(), "empty-manifest texture store opens");
    if (!store)
        return;
    state.level_texture_store.emplace(std::move(*store));
    state.level_manifest.emplace(std::move(manifest));
    state.level_content.emplace();
    state.debug_image.emplace(omega::runtime::DebugImage{
        .width = 2U,
        .height = 2U,
        .rgba8_pixels = std::vector<std::byte>(16U, std::byte{64U}),
    });

    auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(state));
    Check(created.has_value(), "empty-manifest LevelContent non-sandbox app creates cleanly");
    if (!created)
        return;
    auto app = std::move(*created);
    const auto gpu = Access::HostGpuSnapshot(app);
    const auto mesh = Access::HostMeshSnapshot(app);
    const auto bindings = Access::InputBindingCounts(app);
    constexpr omega::runtime::RenderTexturePoolConfig kDefaultTex{};
    constexpr omega::runtime::RenderMeshPoolConfig kDefaultMesh{};
    Check(!app.textured_level_scene_active() &&
              gpu.textures.slot_capacity == kDefaultTex.slot_capacity &&
              Access::AvailableTextureBytes(app) <=
                  kDefaultTex.maximum_resident_logical_bytes &&
              mesh.slot_capacity == kDefaultMesh.slot_capacity &&
              bindings.first == 26U && bindings.second == 9U,
        "empty-manifest LevelContent leaves default 64-slot pools, .COL path, and 26/9 bindings untouched");
    Access::ReleaseDiagnosticScene(app);
}

void TestPcControlsPage2View()
{
    using omega::app::PcControlRegion;
    using omega::app::PcControlsHitAt;

    Check(PcControlsHitAt(520.0, 84.0).region == PcControlRegion::Page &&
              PcControlsHitAt(615.5, 97.5).region == PcControlRegion::Page &&
              PcControlsHitAt(515.5, 84.0).region == PcControlRegion::None &&
              PcControlsHitAt(616.0, 84.0).region == PcControlRegion::None,
        "Page toggle button hitbox matches exact [516..616) x [78..98) bounds");
    Check(PcControlsHitAt(30.0, 110.0, false, 1U).region == PcControlRegion::Row &&
              PcControlsHitAt(30.0, 110.0, false, 1U).action == 0U &&
              PcControlsHitAt(30.0, 270.0, false, 1U).region == PcControlRegion::Row &&
              PcControlsHitAt(30.0, 270.0, false, 1U).action == 5U &&
              PcControlsHitAt(30.0, 302.0, false, 1U).region == PcControlRegion::None &&
              PcControlsHitAt(340.0, 110.0, false, 1U).region == PcControlRegion::None,
        "Page 2 exposes exactly 6 action rows and leaves rows 6..15 inert");

    constexpr std::size_t kBytes = 640U * 448U * 4U;
    const auto glyph = [](const char ch) noexcept {
        return ch == ' ' ? std::array<std::uint8_t, 7U>{}
                         : std::array<std::uint8_t, 7U>{31U, 17U, 17U, 17U, 17U, 17U, 31U};
    };
    const auto profile = omega::runtime::DefaultInputBindingProfile();
    std::vector<std::byte> page1(kBytes, std::byte{0U});
    std::vector<std::byte> page2(kBytes, std::byte{0U});
    omega::app::RasterizePcControls(page1, profile, 0U, false, false, "READY", glyph,
        false, false, {}, false, 0U);
    omega::app::RasterizePcControls(page2, profile, 0U, false, false, "READY", glyph,
        false, false, {}, false, 1U);
    Check(page1 != page2, "Page 1 and Page 2 rasterize distinct controls panels");
}

void TestNonSandboxTexturedLevelPcControlsPage2AndTuning(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "controls_page2_level";
    const std::filesystem::path profile_path = work_dir / "page2_input_bindings.cfg";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", 2U, true, false),
        "controls Page 2 mounted level fixture writes cleanly");

    omega::runtime::InputBindingProfile seeded = omega::runtime::DefaultInputBindingProfile();
    seeded.tuning.gamepad_deadzone_percent = 10U;
    seeded.tuning.mouse_invert_y = true;
    Check(omega::runtime::SaveInputBindingProfileToFile(profile_path, seeded).has_value(),
        "seeded input profile with custom tuning writes cleanly");

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(started.has_value() && config.has_value(), "controls Page 2 content starts cleanly");
    if (!started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(*started),
        false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {},
        std::nullopt, profile_path);
    Check(created.has_value(), "non-sandbox textured level boots with custom input profile");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto gpu_before_modal = Access::HostGpuSnapshot(app);
    Check(app.textured_level_scene_active() &&
              Access::ActiveInputTuning(app) == seeded.tuning,
        "startup applies embedded InputTuningProfile to SdlInputService");

    auto run1 = app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
    Check(run1.has_value() && !Access::PcControlsOpen(app),
        "non-sandbox textured level enters DiagnosticPlay cleanly");

    const auto tap = [&](const SDL_Scancode key) {
        Check(PushKey(key, true) && PushKey(key, false), "controls key tap queues");
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
        Check(app.Run(1).has_value(), "controls frame advances cleanly");
    };

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // Open PC controls panel in non-sandbox textured level play.
        tap(SDL_SCANCODE_F2);
        Check(Access::PcControlsOpen(app) && Access::PcControlsPage(app) == 0U &&
                  Access::ActiveMeshDrawList(app).commands().empty(),
            "F2 opens PC controls modal in non-sandbox textured level play and suppresses 3D draws");

        // Switch to Page 2 (Confirm is row 0), bind Kp5, and save with F8.
        tap(SDL_SCANCODE_RIGHTBRACKET);
        Check(Access::PcControlsPage(app) == 1U, "RightBracket switches PC controls to Page 2");
        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_KP_5);
        tap(SDL_SCANCODE_F8);

        const auto saved_live = app.active_input_binding_profile();
        const auto reloaded = omega::runtime::LoadInputBindingProfileFromFile(profile_path);
        const auto confirm_idx =
            static_cast<std::size_t>(omega::runtime::LogicalInputAction::Confirm);
        Check(saved_live.actions[confirm_idx].primary ==
                  omega::runtime::NeutralControlBinding::Key(
                      omega::runtime::NeutralKeyCode::Kp5) &&
                  reloaded.has_value() && *reloaded == saved_live &&
                  Access::ActiveInputTuning(app) == seeded.tuning,
            "Page 2 Confirm rebind to Kp5 persists and applies while preserving active tuning");

        // F9 resets draft (including tuning) without touching live; F8 commits defaults.
        tap(SDL_SCANCODE_F9);
        Check(Access::ActiveInputTuning(app) == seeded.tuning,
            "F9 resets only the draft tuning until F8 Save");
        tap(SDL_SCANCODE_F8);
        Check(Access::ActiveInputTuning(app) == omega::runtime::InputTuningProfile{} &&
                  app.active_input_binding_profile() ==
                      omega::runtime::DefaultInputBindingProfile(),
            "F9 followed by F8 restores default bindings and default InputTuningProfile");

        // Close modal and verify textured scene resumes with zero leaked panel textures.
        tap(SDL_SCANCODE_F2);
        Check(!Access::PcControlsOpen(app) &&
                  Access::ActiveMeshDrawList(app).commands().size() == 2U &&
                  Access::HostGpuSnapshot(app).textures.resident_slots ==
                      gpu_before_modal.textures.resident_slots,
            "closing PC controls restores textured level draw list and releases panel texture");
    }

    Access::ReleaseDiagnosticScene(app);
}

[[nodiscard]] bool ContainsRgbaPixel(const std::span<const std::byte> rgba,
    const std::uint8_t r, const std::uint8_t g, const std::uint8_t b,
    const std::uint8_t a) noexcept
{
    for (std::size_t i = 0U; i + 3U < rgba.size(); i += 4U)
    {
        if (rgba[i] == std::byte{r} && rgba[i + 1U] == std::byte{g} &&
            rgba[i + 2U] == std::byte{b} && rgba[i + 3U] == std::byte{a})
        {
            return true;
        }
    }
    return false;
}

void TestAccessibilityHelpersAndHighContrastViews()
{
    using omega::app::OmegaApp;
    using omega::runtime::RenderTargetRectQ16;
    using omega::runtime::kNormalizedRenderExtent;

    const RenderTargetRectQ16 base_hud{
        .left = 0U, .top = 0U, .right = kNormalizedRenderExtent, .bottom = 3584U};
    const auto scaled_100 = OmegaApp::ScaleAccessibilityHudRect(base_hud, 100U);
    Check(scaled_100.left == base_hud.left && scaled_100.top == base_hud.top &&
              scaled_100.right == base_hud.right && scaled_100.bottom == 3584U,
        "100% UI scale leaves HUD rect bit-exact");

    const auto scaled_150 = OmegaApp::ScaleAccessibilityHudRect(base_hud, 150U);
    Check(scaled_150.left == 0U && scaled_150.top == 0U &&
              scaled_150.right == kNormalizedRenderExtent && scaled_150.bottom == 5376U,
        "150% UI scale expands HUD height deterministically");

    const auto scaled_200 = OmegaApp::ScaleAccessibilityHudRect(base_hud, 200U);
    Check(scaled_200.bottom == 7168U, "200% UI scale doubles HUD height");

    const auto scaled_clamped_low = OmegaApp::ScaleAccessibilityHudRect(base_hud, 50U);
    const auto scaled_clamped_high = OmegaApp::ScaleAccessibilityHudRect(base_hud, 400U);
    Check(scaled_clamped_low.bottom == 3584U && scaled_clamped_high.bottom == 7168U,
        "out-of-range UI scale clamps safely to [100, 200]");

    const RenderTargetRectQ16 near_bottom{
        .left = 0U, .top = 60000U, .right = kNormalizedRenderExtent, .bottom = 64000U};
    Check(OmegaApp::ScaleAccessibilityHudRect(near_bottom, 200U).bottom ==
              kNormalizedRenderExtent,
        "scaled HUD rect clamps cleanly to normalized render extent");

    bool was_held = false;
    bool latched = true;
    Check(!OmegaApp::ApplyAccessibilityToggleLatch(false, false, was_held, latched) &&
              !latched && !was_held,
        "hold mode clears any prior latch and mirrors released state");
    Check(OmegaApp::ApplyAccessibilityToggleLatch(false, true, was_held, latched) &&
              !latched && was_held,
        "hold mode mirrors pressed state without latching");

    was_held = false;
    latched = false;
    Check(OmegaApp::ApplyAccessibilityToggleLatch(true, true, was_held, latched) &&
              latched && was_held,
        "toggle mode latches on rising edge");
    Check(OmegaApp::ApplyAccessibilityToggleLatch(true, true, was_held, latched) &&
              latched,
        "toggle mode remains latched while key stays held");
    Check(OmegaApp::ApplyAccessibilityToggleLatch(true, false, was_held, latched) &&
              latched && !was_held,
        "toggle mode remains latched after key release");
    Check(!OmegaApp::ApplyAccessibilityToggleLatch(true, true, was_held, latched) &&
              !latched && was_held,
        "toggle mode unlatches on second rising edge");
    Check(!OmegaApp::ApplyAccessibilityToggleLatch(true, false, was_held, latched) &&
              !latched && !was_held,
        "toggle mode stays unlatched after second release");

    constexpr std::size_t kBytes = 640U * 448U * 4U;
    const auto glyph = [](const char ch) noexcept {
        return ch == ' ' ? std::array<std::uint8_t, 7U>{}
                         : std::array<std::uint8_t, 7U>{31U, 17U, 17U, 17U, 17U, 17U, 31U};
    };
    const auto profile = omega::runtime::DefaultInputBindingProfile();
    std::vector<std::byte> controls_default(kBytes, std::byte{0U});
    std::vector<std::byte> controls_default_explicit(kBytes, std::byte{0U});
    std::vector<std::byte> controls_hc(kBytes, std::byte{0U});
    omega::app::RasterizePcControls(controls_default, profile, 0U, false, false, "READY", glyph,
        false, false, {}, false, 0U);
    omega::app::RasterizePcControls(controls_default_explicit, profile, 0U, false, false, "READY",
        glyph, false, false, {}, false, 0U, false);
    omega::app::RasterizePcControls(controls_hc, profile, 0U, false, false, "READY", glyph,
        false, false, {}, false, 0U, true);
    Check(controls_default == controls_default_explicit,
        "PC controls default high_contrast=false is bit-exact");
    Check(controls_hc != controls_default &&
              controls_hc[0U] == std::byte{0U} && controls_hc[1U] == std::byte{0U} &&
              controls_hc[2U] == std::byte{0U} && controls_hc[3U] == std::byte{255U} &&
              ContainsRgbaPixel(controls_hc, 255U, 255U, 255U, 255U) &&
              ContainsRgbaPixel(controls_hc, 255U, 255U, 0U, 255U),
        "PC controls high-contrast mode uses black background with white and yellow accents");

    omega::app::LevelDetailsData details{
        .level = "MINSK",
        .drawn = 4U,
        .textures = 2U,
        .audio_eligible = 1U,
        .preview_count = 1U,
        .high_contrast = false,
    };
    std::vector<std::byte> details_default(kBytes, std::byte{0U});
    std::vector<std::byte> details_hc(kBytes, std::byte{0U});
    omega::app::RasterizeLevelDetails(details_default, details, glyph);
    details.high_contrast = true;
    omega::app::RasterizeLevelDetails(details_hc, details, glyph);
    Check(details_hc != details_default &&
              details_hc[0U] == std::byte{0U} && details_hc[1U] == std::byte{0U} &&
              details_hc[2U] == std::byte{0U} && details_hc[3U] == std::byte{255U} &&
              ContainsRgbaPixel(details_hc, 255U, 255U, 255U, 255U) &&
              ContainsRgbaPixel(details_hc, 255U, 255U, 0U, 255U),
        "level details high-contrast mode uses black background with white and yellow accents");
}

void TestSandboxAccessibilityHudScaleToggleAndCaptions()
{
    // Scope 1: Default accessibility leaves HUD rect 3584U, palette unchanged, and captions off.
    {
        const omega::runtime::RuntimeSettings default_settings{};
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "default sandbox accessibility config parses");
        if (config)
        {
            auto created = Access::CreateSandbox(std::move(*config), default_settings,
                omega::runtime::ContentStartupState{});
            Check(created.has_value(), "default sandbox boots for accessibility baseline");
            if (created)
            {
                auto app = std::move(*created);
                const auto* hud_list = Access::SandboxHudDrawList(app);
                const auto hud_pixels = Access::SandboxHudPixels(app);
                Check(hud_list != nullptr && hud_list->commands().size() == 1U &&
                          hud_list->commands()[0U].destination.bottom == 3584U &&
                          hud_pixels.size() >= 4U && hud_pixels[0U] == std::byte{14U} &&
                          hud_pixels[1U] == std::byte{22U} && hud_pixels[2U] == std::byte{34U},
                    "default accessibility preserves exact 3584U HUD rect and standard palette");

                const ScopedWindowFocusLossDisabled focus_guard;
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                          .has_value(),
                    "default sandbox enters DiagnosticPlay");
                Check(PushKey(SDL_SCANCODE_F, true), "default sandbox fire down queues");
                Access::SetNextRunElapsedOverride(app, default_settings.frame.simulation_step);
                Check(app.Run(1).has_value(), "default sandbox fire frame runs");
                Check(PushKey(SDL_SCANCODE_F, false), "default sandbox fire up queues");
                const auto snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() && snap->player_shots_fired >= 1U &&
                          snap->hud_text.find("SFX:") == std::string::npos,
                    "default accessibility omits audio cue captions on weapon fire");
                Access::ReleaseDiagnosticScene(app);
            }
        }
    }

    // Scope 2: Enabled accessibility scales HUD, paints high-contrast bar, latches toggles,
    // resets latches on modal open, and renders SFX:FIRE caption when firing.
    {
        omega::runtime::RuntimeSettings a11y_settings{};
        a11y_settings.accessibility = omega::runtime::AccessibilitySettings{
            .ui_scale_percent = 150U,
            .high_contrast_hud = true,
            .toggle_aim = true,
            .toggle_crouch = true,
            .toggle_sprint = true,
            .audio_cue_captions = true,
        };
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "accessibility sandbox config parses");
        if (config)
        {
            auto created = Access::CreateSandbox(std::move(*config), a11y_settings,
                omega::runtime::ContentStartupState{});
            Check(created.has_value(), "accessibility sandbox boots cleanly");
            if (created)
            {
                auto app = std::move(*created);
                const auto* hud_list = Access::SandboxHudDrawList(app);
                const auto hud_pixels = Access::SandboxHudPixels(app);
                const std::size_t accent_offset = static_cast<std::size_t>(15U) * 448U * 4U;
                Check(hud_list != nullptr && hud_list->commands().size() == 1U &&
                          hud_list->commands()[0U].destination.bottom == 5376U &&
                          hud_pixels.size() > accent_offset + 3U &&
                          hud_pixels[0U] == std::byte{0U} && hud_pixels[1U] == std::byte{0U} &&
                          hud_pixels[2U] == std::byte{0U} && hud_pixels[3U] == std::byte{255U} &&
                          hud_pixels[accent_offset] == std::byte{255U} &&
                          hud_pixels[accent_offset + 1U] == std::byte{255U} &&
                          hud_pixels[accent_offset + 2U] == std::byte{0U},
                    "enabled accessibility scales HUD bottom to 5376U and uses high-contrast bar");

                const ScopedWindowFocusLossDisabled focus_guard;
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                          .has_value(),
                    "accessibility sandbox enters DiagnosticPlay");

                const auto step_one = [&]() {
                    Access::SetNextRunElapsedOverride(app, a11y_settings.frame.simulation_step);
                    return app.Run(1).has_value();
                };

                // Toggle crouch: press then release stays crouched; second press unlatches.
                Check(PushKey(SDL_SCANCODE_LCTRL, true) && step_one(),
                    "toggle crouch press steps");
                Check(PushKey(SDL_SCANCODE_LCTRL, false) && step_one(),
                    "toggle crouch release steps");
                auto snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() && snap->player_crouching,
                    "toggle crouch remains active after key release");

                // Toggle aim: press then release stays aiming.
                Check(PushKey(SDL_SCANCODE_V, true) && step_one(),
                    "toggle aim press steps");
                Check(PushKey(SDL_SCANCODE_V, false) && step_one(),
                    "toggle aim release steps");
                snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() && snap->player_aiming && snap->player_crouching,
                    "toggle aim remains active alongside latched crouch after key release");

                // Opening F2 PC controls modal resets toggle latches so closing returns clean.
                Check(PushKey(SDL_SCANCODE_F2, true) && PushKey(SDL_SCANCODE_F2, false) &&
                          step_one(),
                    "F2 opens controls modal");
                Check(Access::PcControlsOpen(app), "F2 modal opens in accessibility sandbox");
                Check(PushKey(SDL_SCANCODE_F2, true) && PushKey(SDL_SCANCODE_F2, false) &&
                          step_one() && step_one(),
                    "F2 closes controls modal and resumes sandbox simulation");
                snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() && !snap->player_aiming && !snap->player_crouching,
                    "opening PC controls modal resets active toggle-aim and toggle-crouch latches");

                // Audio cue captions append SFX:HIT when a straight shot hits NPC 0,
                // and SFX:FIRE when turning away and firing a non-hit shot.
                Check(PushKey(SDL_SCANCODE_F, true) && step_one(),
                    "accessibility sandbox hit shot steps");
                Check(PushKey(SDL_SCANCODE_F, false) && step_one(),
                    "accessibility sandbox hit shot release steps");
                snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() && snap->player_shots_fired >= 1U &&
                          snap->player_hits_landed >= 1U &&
                          snap->hud_text.find("SFX:HIT") != std::string::npos,
                    "audio_cue_captions=true appends SFX:HIT badge on weapon hit");

                // Turn away from NPC 0 and clear the 0.25s weapon cooldown, then fire a miss.
                Check(PushKey(SDL_SCANCODE_L, true), "accessibility yaw turn down queues");
                bool turn_ok = true;
                for (int turn_step = 0; turn_step < 20; ++turn_step)
                    turn_ok = turn_ok && step_one();
                Check(turn_ok && PushKey(SDL_SCANCODE_L, false) && step_one(),
                    "accessibility yaw turn and cooldown clear cleanly");
                const std::uint32_t hits_before_miss = snap ? snap->player_hits_landed : 0U;
                Check(PushKey(SDL_SCANCODE_F, true) && step_one(),
                    "accessibility sandbox non-hit shot steps");
                Check(PushKey(SDL_SCANCODE_F, false), "accessibility sandbox fire release queues");
                snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() && snap->player_shots_fired >= 2U &&
                          snap->player_hits_landed == hits_before_miss &&
                          snap->hud_text.find("SFX:FIRE") != std::string::npos,
                    "audio_cue_captions=true appends SFX:FIRE badge on non-hit weapon fire");

                Access::ReleaseDiagnosticScene(app);
            }
        }
    }
}

void TestNonSandboxTacticalSessionAudioAndCampaignFlow(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // Scope 1: Empty-manifest non-sandbox stays 100% inert (no tactical runtime,
    // exact 26/9 bindings, fail-closed deploy and completion).
    {
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "empty-manifest non-sandbox config parses");
        if (config)
        {
            auto created = Access::CreateNonSandbox(std::move(*config), settings,
                omega::runtime::ContentStartupState{});
            Check(created.has_value(), "empty-manifest non-sandbox creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                const auto counts = Access::InputBindingCounts(app);
                Check(!app.textured_level_scene_active() &&
                          !Access::HasNonSandboxTacticalRuntime(app) &&
                          counts.first == 26U && counts.second == 9U &&
                          !app.DeploySelectedBriefingLevel().has_value() &&
                          !app.CompleteCurrentNonSandboxMission(0x1U).has_value(),
                    "empty-manifest non-sandbox preserves 26/9 bindings and fails closed on tactical/campaign flows");
            }
        }
    }

    // Scope 2: Mounted two-level non-sandbox textured scene (MINSK + ITALY) with
    // wide-key NativePersistence exercises InventoryLoadout, AudioMixStream cues,
    // DeploySelectedBriefingLevel level switching, and CampaignProgressStore persistence.
    const std::filesystem::path root = work_dir / "non_sandbox_campaign_root";
    const std::filesystem::path save_dir = work_dir / "non_sandbox_campaign_db";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", 2U, true, false) &&
              WriteMountedLevel(root, "ITALY", 3U, true, false),
        "two-level mounted textured fixture (MINSK + ITALY) writes cleanly");

    omega::persistence::SaveDatabaseLimits wide_limits{};
    wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
    auto bootstrapped = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(bootstrapped.has_value() && started.has_value() && config.has_value(),
        "two-level non-sandbox campaign content and wide-key persistence start cleanly");
    if (!bootstrapped || !started || !config)
        return;

    {
        auto created = Access::CreateNonSandbox(std::move(*config), settings,
            std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {},
            std::nullopt, std::nullopt,
            std::make_unique<omega::app::NativePersistence>(std::move(*bootstrapped)));
        Check(created.has_value(), "non-sandbox textured campaign app boots cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        const auto* session = Access::NonSandboxTacticalSession(app);
        Check(app.textured_level_scene_active() && !app.sandbox_3d_active() &&
                  Access::HasNonSandboxTacticalRuntime(app) &&
                  session != nullptr && session->active &&
                  Access::NonSandboxAudioAttached(app) &&
                  Access::NonSandboxActiveLevelCode(app) == "MINSK" &&
                  app.briefing_room_session().scenes().size() == 2U,
            "non-sandbox textured level initializes TacticalGameplaySession, attaches AudioMixStream, and loads 2 briefing scenes");

        // Fails closed before confirmed profile + character exist.
        Check(!app.CompleteCurrentNonSandboxMission(0x1U).has_value(),
            "CompleteCurrentNonSandboxMission fails closed without confirmed profile and character");

        // Confirm profile + character through native persistence.
        const auto mk_profile = Access::ApplyCommand(app, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::CreateFirstProfile});
        const auto sel_profile = Access::ApplyCommand(app, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::SetActiveProfile,
            .profile_slot = omega::app::FrontEndProfileSlot::First});
        const auto mk_char = Access::ApplyCommand(app, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
        const auto sel_char = Access::ApplyCommand(app, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::SetActiveCharacter,
            .character_slot = omega::app::FrontEndCharacterSlot::First});
        Check(mk_profile.has_value() && sel_profile.has_value() &&
                  mk_char.has_value() && sel_char.has_value(),
            "confirmed profile and character establish for non-sandbox campaign persistence");

        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "non-sandbox textured campaign enters DiagnosticPlay cleanly");

        const auto step_one = [&]() {
            Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
            return app.Run(1).has_value();
        };

        {
            const ScopedWindowFocusLossDisabled focus_guard;
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

            // Fire primary (F) -> consumes 1 round and enqueues AudioMixStream fire cue.
            Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F, false) && step_one(),
                "non-sandbox primary fire steps cleanly");
            session = Access::NonSandboxTacticalSession(app);
            const auto primary_after_fire =
                session ? omega::gameplay::GetActiveItem(session->loadout) : std::nullopt;
            Check(session != nullptr && session->shots_fired == 1U &&
                      primary_after_fire.has_value() && primary_after_fire->magazine_ammo == 29U &&
                      Access::NonSandboxAudioEnqueued(app) >= 1U,
                "non-sandbox primary fire decrements InventoryLoadout ammo and triggers real-time audio cue");

            // Reload primary (R) -> refills mag to 30 and triggers reload audio cue.
            const std::uint64_t audio_before_reload = Access::NonSandboxAudioEnqueued(app);
            Check(PushKey(SDL_SCANCODE_R, true) && step_one() &&
                      PushKey(SDL_SCANCODE_R, false) && step_one(),
                "non-sandbox reload steps cleanly");
            session = Access::NonSandboxTacticalSession(app);
            const auto primary_after_reload =
                session ? omega::gameplay::GetActiveItem(session->loadout) : std::nullopt;
            Check(session != nullptr && session->reloads == 1U &&
                      primary_after_reload.has_value() && primary_after_reload->magazine_ammo == 30U &&
                      primary_after_reload->reserve_ammo == 119U &&
                      Access::NonSandboxAudioEnqueued(app) > audio_before_reload,
                "non-sandbox reload refills InventoryLoadout and triggers real-time audio cue");

            // Switch to sidearm (2), fire, switch back to primary (1), use gadget (G), crouch (LCtrl).
            Check(PushKey(SDL_SCANCODE_2, true) && step_one() &&
                      PushKey(SDL_SCANCODE_2, false) && step_one(),
                "non-sandbox sidearm switch steps cleanly");
            session = Access::NonSandboxTacticalSession(app);
            Check(session != nullptr &&
                      session->loadout.active_slot == omega::gameplay::LoadoutSlot::Sidearm,
                "non-sandbox switches active InventoryLoadout slot to Sidearm");

            Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F, false) && step_one(),
                "non-sandbox sidearm fire steps cleanly");
            session = Access::NonSandboxTacticalSession(app);
            const auto sidearm_after_fire =
                session ? omega::gameplay::GetActiveItem(session->loadout) : std::nullopt;
            Check(session != nullptr && session->shots_fired == 2U &&
                      sidearm_after_fire.has_value() && sidearm_after_fire->magazine_ammo == 11U,
                "non-sandbox sidearm fire consumes sidearm magazine");

            Check(PushKey(SDL_SCANCODE_1, true) && step_one() &&
                      PushKey(SDL_SCANCODE_1, false) && step_one(),
                "non-sandbox primary switch steps cleanly");
            Check(PushKey(SDL_SCANCODE_G, true) && step_one() &&
                      PushKey(SDL_SCANCODE_G, false) && step_one(),
                "non-sandbox gadget use steps cleanly");
            Check(PushKey(SDL_SCANCODE_LCTRL, true) && step_one(),
                "non-sandbox crouch hold steps cleanly");
            session = Access::NonSandboxTacticalSession(app);
            Check(session != nullptr &&
                      session->loadout.active_slot == omega::gameplay::LoadoutSlot::Primary &&
                      session->items_used == 1U && session->crouching &&
                      session->mission_elapsed_ms > 0U,
                "non-sandbox primary return, gadget consumption, crouch stance, and mission clock update cleanly");
            Check(PushKey(SDL_SCANCODE_LCTRL, false) && step_one(),
                "non-sandbox crouch release steps cleanly");
        }

        // Persist MINSK mission completion and confirm BriefingRoomSession refreshes.
        const auto complete_minsk = app.CompleteCurrentNonSandboxMission(0x5U);
        Check(complete_minsk.has_value() &&
                  Access::NonSandboxCampaignSaves(app) == 1U &&
                  app.briefing_room_session().summary().completed_missions == 1U &&
                  app.briefing_room_session().summary().total_checkpoints_reached == 2U,
            "CompleteCurrentNonSandboxMission persists MINSK completion and refreshes BriefingRoomSession summary");

        if (auto* db = Access::PersistenceDatabase(app);
            db != nullptr && app.active_profile_id() && app.active_character_id())
        {
            omega::profiles::CampaignProgressStore store(*db);
            const auto loaded = store.Load(*app.active_profile_id(), *app.active_character_id());
            Check(loaded.has_value() && loaded->has_value() &&
                      (*loaded)->progress.missions.size() == 1U &&
                      (*loaded)->progress.missions[0U].status ==
                          omega::profiles::MissionProgressStatus::Completed &&
                      (*loaded)->progress.missions[0U].checkpoint_mask == 0x5U &&
                      (*loaded)->progress.missions[0U].best_time_milliseconds > 0U,
                "CampaignProgressStore reads back MINSK Completed record with checkpoint_mask and best time");
        }

        // Select ITALY in BriefingRoomSession (sorted [italy, minsk]; MINSK is index 1)
        // and deploy via DeploySelectedBriefingLevel.
        const auto gpu_before_deploy = Access::HostGpuSnapshot(app);
        const auto mesh_before_deploy = Access::HostMeshSnapshot(app);
        app.SelectPreviousBriefingScene();
        Check(app.briefing_room_session().selected_scene() != nullptr &&
                  app.briefing_room_session().selected_scene()->scene_id == "italy",
            "SelectPreviousBriefingScene selects ITALY from sorted [italy, minsk] roster");
        const auto deployed = app.DeploySelectedBriefingLevel();
        Check(deployed.has_value() && *deployed == "ITALY" &&
                  Access::NonSandboxActiveLevelCode(app) == "ITALY" &&
                  Access::NonSandboxLevelSwitchCount(app) == 1U &&
                  Access::ActiveMeshDrawList(app).commands().size() == 3U &&
                  Access::NonSandboxAudioAttached(app) &&
                  Access::HostMeshSnapshot(app).resident_slots == mesh_before_deploy.resident_slots + 1U &&
                  Access::HostGpuSnapshot(app).textures.resident_slots ==
                      gpu_before_deploy.textures.resident_slots + 1U,
            "non-sandbox DeploySelectedBriefingLevel switches MINSK -> ITALY with exact GPU counts and reattached audio");

        // Complete ITALY too and verify cumulative campaign progress (2 completed missions).
        const auto complete_italy = app.CompleteCurrentNonSandboxMission(0x3U);
        Check(complete_italy.has_value() &&
                  Access::NonSandboxCampaignSaves(app) == 2U &&
                  app.briefing_room_session().summary().completed_missions == 2U,
            "completing ITALY after non-sandbox deploy persists second mission and updates BriefingRoomSession");

        Access::ReleaseDiagnosticScene(app);
        Check(!Access::HasNonSandboxTacticalRuntime(app) &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "non-sandbox tactical teardown detaches audio stream and releases all meshes cleanly");
    }
}

void TestPcControlsPage3ViewAndSettings()
{
    using omega::app::AdjustPcControlsPage3Setting;
    using omega::app::PcControlRegion;
    using omega::app::PcControlsHitAt;
    using omega::app::PcControlsRowCountForPage;
    using omega::app::ResetPcControlsPage3Setting;

    Check(omega::app::kPcControlsPageCount == 4U &&
              PcControlsRowCountForPage(0U) == 16U &&
              PcControlsRowCountForPage(1U) == 6U &&
              PcControlsRowCountForPage(2U) == 12U &&
              PcControlsRowCountForPage(3U) == 8U,
        "PC controls exposes 4 pages with 16/6/12/8 row counts");

    // Page 3 hitboxes cover 6 left rows (0..5) and 6 right rows (6..11).
    Check(PcControlsHitAt(30.0, 110.0, false, 2U).region == PcControlRegion::Row &&
              PcControlsHitAt(30.0, 110.0, false, 2U).action == 0U &&
              PcControlsHitAt(30.0, 270.0, false, 2U).region == PcControlRegion::Row &&
              PcControlsHitAt(30.0, 270.0, false, 2U).action == 5U &&
              PcControlsHitAt(30.0, 302.0, false, 2U).region == PcControlRegion::None &&
              PcControlsHitAt(340.0, 110.0, false, 2U).region == PcControlRegion::Row &&
              PcControlsHitAt(340.0, 110.0, false, 2U).action == 6U &&
              PcControlsHitAt(520.0, 115.0, false, 2U).region == PcControlRegion::Binding &&
              PcControlsHitAt(520.0, 115.0, false, 2U).action == 6U &&
              PcControlsHitAt(340.0, 270.0, false, 2U).region == PcControlRegion::Row &&
              PcControlsHitAt(340.0, 270.0, false, 2U).action == 11U &&
              PcControlsHitAt(340.0, 302.0, false, 2U).region == PcControlRegion::None,
        "Page 3 hit-testing covers 6 left tuning rows and 6 right accessibility rows");

    omega::runtime::InputTuningProfile tuning{};
    omega::runtime::AccessibilitySettings a11y{};
    Check(AdjustPcControlsPage3Setting(0U, tuning, a11y) &&
              tuning.gamepad_deadzone_percent == 25U,
        "Page 3 row 0 steps gamepad deadzone +5%");
    tuning.gamepad_deadzone_percent = 50U;
    Check(AdjustPcControlsPage3Setting(0U, tuning, a11y) &&
              tuning.gamepad_deadzone_percent == 0U,
        "Page 3 row 0 wraps gamepad deadzone 50% -> 0%");
    Check(AdjustPcControlsPage3Setting(1U, tuning, a11y) &&
              tuning.gamepad_look_sensitivity_percent == 125U &&
              AdjustPcControlsPage3Setting(2U, tuning, a11y) && tuning.gamepad_invert_y &&
              AdjustPcControlsPage3Setting(3U, tuning, a11y) && tuning.gamepad_swap_sticks &&
              AdjustPcControlsPage3Setting(4U, tuning, a11y) &&
              tuning.mouse_sensitivity_percent == 125U &&
              AdjustPcControlsPage3Setting(5U, tuning, a11y) && tuning.mouse_invert_y,
        "Page 3 left column adjusts all 6 InputTuningProfile settings");
    Check(AdjustPcControlsPage3Setting(6U, tuning, a11y) && a11y.ui_scale_percent == 125U &&
              AdjustPcControlsPage3Setting(7U, tuning, a11y) && a11y.high_contrast_hud &&
              AdjustPcControlsPage3Setting(8U, tuning, a11y) && a11y.toggle_aim &&
              AdjustPcControlsPage3Setting(9U, tuning, a11y) && a11y.toggle_crouch &&
              AdjustPcControlsPage3Setting(10U, tuning, a11y) && a11y.toggle_sprint &&
              AdjustPcControlsPage3Setting(11U, tuning, a11y) && a11y.audio_cue_captions,
        "Page 3 right column adjusts all 6 AccessibilitySettings values");
    a11y.ui_scale_percent = 200U;
    Check(AdjustPcControlsPage3Setting(6U, tuning, a11y) && a11y.ui_scale_percent == 100U &&
              !AdjustPcControlsPage3Setting(12U, tuning, a11y) &&
              !ResetPcControlsPage3Setting(12U, tuning, a11y),
        "Page 3 HUD scale wraps 200% -> 100% and rejects out-of-range index 12");

    for (std::size_t i = 0U; i < 12U; ++i)
        Check(ResetPcControlsPage3Setting(i, tuning, a11y), "Page 3 single-row reset succeeds");
    Check(tuning == omega::runtime::InputTuningProfile{} &&
              a11y == omega::runtime::AccessibilitySettings{},
        "ResetPcControlsPage3Setting restores all 12 settings to exact defaults");

    constexpr std::size_t kBytes = 640U * 448U * 4U;
    const auto glyph = [](const char ch) noexcept {
        return ch == ' ' ? std::array<std::uint8_t, 7U>{}
                         : std::array<std::uint8_t, 7U>{31U, 17U, 17U, 17U, 17U, 17U, 31U};
    };
    const auto profile = omega::runtime::DefaultInputBindingProfile();
    std::vector<std::byte> page1(kBytes, std::byte{0U});
    std::vector<std::byte> page3(kBytes, std::byte{0U});
    std::vector<std::byte> page3_hc(kBytes, std::byte{0U});
    omega::app::RasterizePcControls(page1, profile, 0U, false, false, "READY", glyph,
        false, false, {}, false, 0U, false, &a11y);
    omega::app::RasterizePcControls(page3, profile, 0U, false, false, "READY", glyph,
        false, false, {}, false, 2U, false, &a11y);
    omega::app::RasterizePcControls(page3_hc, profile, 0U, false, false, "READY", glyph,
        false, false, {}, false, 2U, true, &a11y);
    Check(page3 != page1 && page3_hc != page3 &&
              page3_hc[0U] == std::byte{0U} && page3_hc[1U] == std::byte{0U} &&
              page3_hc[2U] == std::byte{0U} && page3_hc[3U] == std::byte{255U} &&
              ContainsRgbaPixel(page3_hc, 255U, 255U, 255U, 255U) &&
              ContainsRgbaPixel(page3_hc, 255U, 255U, 0U, 255U),
        "Page 3 rasterizes distinctly from Page 1 and supports WCAG high-contrast palette");
}

void TestSandboxPcControlsPage3LiveApplyAndPersistence(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path input_path = work_dir / "page3_input_bindings.cfg";
    const std::filesystem::path cfg_path = work_dir / "page3_openomega.cfg";
    Check(WriteFileText(cfg_path, "log.minimum_severity=warning\n"),
        "seed openomega.cfg with unrelated key for Page 3 persistence test");

    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "Page 3 sandbox config parses");
    if (!config)
        return;

    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, input_path);
    Check(created.has_value(), "Page 3 sandbox app boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Access::SetResolvedRuntimeConfigPath(app, cfg_path);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Page 3 sandbox enters DiagnosticPlay");

    const auto tap = [&](const SDL_Scancode key) {
        Check(PushKey(key, true) && PushKey(key, false), "Page 3 key tap queues");
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
        Check(app.Run(1).has_value(), "Page 3 frame advances cleanly");
    };

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // Open F2 -> cycle twice via ']' to Page 3 (index 2).
        tap(SDL_SCANCODE_F2);
        tap(SDL_SCANCODE_RIGHTBRACKET);
        tap(SDL_SCANCODE_RIGHTBRACKET);
        Check(Access::PcControlsOpen(app) && Access::PcControlsPage(app) == 2U,
            "Page 3 opens via two RightBracket presses from Page 1");

        // Row 0 (PAD DEADZONE): Enter -> 25%.
        tap(SDL_SCANCODE_RETURN);
        // Right -> Row 6 (HUD SCALE): Enter twice -> 150%.
        tap(SDL_SCANCODE_RIGHT);
        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_RETURN);
        // Down -> Row 7 (HIGH CONTRAST): Enter -> ON.
        tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_RETURN);
        // Down -> Row 8 (TOGGLE AIM): Enter -> ON.
        tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_RETURN);

        // Before F8 Save, live settings remain untouched defaults.
        Check(app.active_accessibility_settings() == omega::runtime::AccessibilitySettings{} &&
                  Access::ActiveInputTuning(app).gamepad_deadzone_percent == 20U,
            "Page 3 draft edits do not mutate live tuning or accessibility before F8 Save");

        // F8 Save persists both files and applies tuning + accessibility + HUD scale live.
        tap(SDL_SCANCODE_F8);
        const auto* hud_after_save = Access::SandboxHudDrawList(app);
        const auto live_a11y = app.active_accessibility_settings();
        Check(live_a11y.ui_scale_percent == 150U && live_a11y.high_contrast_hud &&
                  live_a11y.toggle_aim && !live_a11y.toggle_crouch &&
                  Access::ActiveInputTuning(app).gamepad_deadzone_percent == 25U &&
                  hud_after_save != nullptr && hud_after_save->commands().size() == 1U &&
                  hud_after_save->commands()[0U].destination.bottom == 5376U,
            "Page 3 F8 Save applies tuning, accessibility, and scaled 5376U HUD live");

        // Reload saved openomega.cfg via LoadRuntimeConfig + ParseRuntimeSettings.
        omega::runtime::LaunchOptions reload_opts{};
        reload_opts.config_path = cfg_path;
        auto reloaded_cfg = omega::runtime::LoadRuntimeConfig(reload_opts);
        auto reloaded_settings = reloaded_cfg
            ? omega::runtime::ResolveRuntimeSettings(*reloaded_cfg)
            : std::unexpected(std::string{"config load failed"});
        Check(reloaded_settings.has_value() &&
                  reloaded_settings->minimum_log_severity == omega::runtime::LogSeverity::Warning &&
                  reloaded_settings->accessibility == live_a11y,
            "Page 3 F8 Save atomically persists accessibility.* while preserving unrelated config keys");

        // F9 resets both drafts without mutating live until F8 Save.
        tap(SDL_SCANCODE_F9);
        Check(app.active_accessibility_settings() == live_a11y &&
                  Access::ActiveInputTuning(app).gamepad_deadzone_percent == 25U,
            "Page 3 F9 resets drafts only without mutating live settings before F8");
        tap(SDL_SCANCODE_F8);
        const auto* hud_after_reset = Access::SandboxHudDrawList(app);
        Check(app.active_accessibility_settings() == omega::runtime::AccessibilitySettings{} &&
                  Access::ActiveInputTuning(app) == omega::runtime::InputTuningProfile{} &&
                  hud_after_reset != nullptr && hud_after_reset->commands().size() == 1U &&
                  hud_after_reset->commands()[0U].destination.bottom == 3584U,
            "Page 3 F9 + F8 restores default tuning, accessibility, and 3584U HUD rect");

        auto reset_cfg = omega::runtime::LoadRuntimeConfig(reload_opts);
        auto reset_settings = reset_cfg
            ? omega::runtime::ResolveRuntimeSettings(*reset_cfg)
            : std::unexpected(std::string{"config load failed"});
        Check(reset_cfg.has_value() && reset_cfg->entry_count() == 1U &&
                  reset_settings.has_value() &&
                  reset_settings->minimum_log_severity == omega::runtime::LogSeverity::Warning &&
                  reset_settings->accessibility == omega::runtime::AccessibilitySettings{},
            "Page 3 default reset strips all accessibility.* keys while preserving unrelated keys");

        // Atomic Save ordering: if accessibility persistence fails (e.g., config path is a
        // directory), F8 must abort BEFORE overwriting input_bindings.cfg and leave live
        // bindings and accessibility settings untouched.
        const auto read_file_bytes = [](const std::filesystem::path& path) -> std::string {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return {};
            return std::string(std::istreambuf_iterator<char>(in),
                std::istreambuf_iterator<char>());
        };
        const std::string input_before_failed_save = read_file_bytes(input_path);
        Check(!input_before_failed_save.empty(),
            "input_bindings.cfg exists on disk before failed accessibility save test");
        Access::SetResolvedRuntimeConfigPath(app, work_dir);
        // Move back to Row 0 (PAD DEADZONE -> 25%) and Row 7 (HIGH CONTRAST -> ON).
        // After F9 reset, Page 3 selection is at Row 8 (TOGGLE AIM); Up -> Row 7, Left -> Row 0.
        tap(SDL_SCANCODE_UP);
        tap(SDL_SCANCODE_RETURN); // HIGH CONTRAST -> ON (a11y_changed = true)
        tap(SDL_SCANCODE_LEFT);   // Row 1 (PAD SENSITIVITY)
        tap(SDL_SCANCODE_UP);     // Row 0 (PAD DEADZONE)
        tap(SDL_SCANCODE_RETURN); // PAD DEADZONE -> 25% (panel.draft changed)
        tap(SDL_SCANCODE_F8);     // Save fails on directory config path before writing bindings
        Check(app.active_accessibility_settings() == omega::runtime::AccessibilitySettings{} &&
                  Access::ActiveInputTuning(app) == omega::runtime::InputTuningProfile{} &&
                  read_file_bytes(input_path) == input_before_failed_save,
            "failed accessibility F8 Save aborts before overwriting input_bindings.cfg and leaves live state intact");
        Access::SetResolvedRuntimeConfigPath(app, cfg_path);

        tap(SDL_SCANCODE_F2);
        Check(!Access::PcControlsOpen(app), "F2 closes Page 3 panel cleanly");
    }

    Access::ReleaseDiagnosticScene(app);
}

[[nodiscard]] std::vector<std::byte> MakeSyntheticShortVag(
    const std::uint8_t nibble_byte, const std::uint32_t frame_count = 4U)
{
    const std::uint32_t data_bytes = frame_count * 16U;
    std::vector<std::byte> bytes(48U + static_cast<std::size_t>(data_bytes), std::byte{0U});
    bytes[0U] = std::byte{'V'};
    bytes[1U] = std::byte{'A'};
    bytes[2U] = std::byte{'G'};
    bytes[3U] = std::byte{'p'};
    bytes[0x0CU] = static_cast<std::byte>(static_cast<std::uint8_t>((data_bytes >> 24U) & 0xFFU));
    bytes[0x0DU] = static_cast<std::byte>(static_cast<std::uint8_t>((data_bytes >> 16U) & 0xFFU));
    bytes[0x0EU] = static_cast<std::byte>(static_cast<std::uint8_t>((data_bytes >> 8U) & 0xFFU));
    bytes[0x0FU] = static_cast<std::byte>(static_cast<std::uint8_t>(data_bytes & 0xFFU));
    bytes[0x12U] = std::byte{0x56U}; // 22050 Hz
    bytes[0x13U] = std::byte{0x22U};
    for (std::uint32_t f = 0U; f < frame_count; ++f)
    {
        const std::size_t base = 48U + static_cast<std::size_t>(f) * 16U;
        bytes[base] = std::byte{0x04U};
        bytes[base + 1U] = std::byte{0x00U};
        for (std::size_t i = 0U; i < 14U; ++i)
            bytes[base + 2U + i] = std::byte{nibble_byte};
    }
    return bytes;
}

void TestNonSandboxMissionWorldCombatCheckpointAndIndexedAudio(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "mission_world_root";
    const std::filesystem::path save_dir = work_dir / "mission_world_db";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", 2U, true, false) &&
              WriteFileBytes(root / "GAMEDATA" / "MINSK" / "SOUND0.VAG",
                  MakeSyntheticShortVag(0x12U, 4U)) &&
              WriteFileBytes(root / "GAMEDATA" / "MINSK" / "SOUND1.VAG",
                  MakeSyntheticShortVag(0x34U, 4U)),
        "mission world fixture with .COL + .VUM + .TDX + 2 short .VAG clips writes cleanly");

    omega::persistence::SaveDatabaseLimits wide_limits{};
    wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
    auto bootstrapped = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(bootstrapped.has_value() && started.has_value() && config.has_value(),
        "mission world content and persistence bootstrap cleanly");
    if (!bootstrapped || !started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), settings,
        std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {},
        std::nullopt, std::nullopt,
        std::make_unique<omega::app::NativePersistence>(std::move(*bootstrapped)));
    Check(created.has_value(), "non-sandbox mission world app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto* world = Access::NonSandboxMissionWorld(app);
    Check(app.textured_level_scene_active() && world != nullptr &&
              world->collision_triangle_count() > 0U &&
              world->live_npc_count() == 1U &&
              world->total_objective_count() == 3U &&
              Access::NonSandboxAudioAttached(app) &&
              Access::NonSandboxMountedAudioClipsLoaded(app) == 2U,
        "non-sandbox mission world builds .COL BVH, seeds NPC + 3-phase DAG, and loads 2 mounted short .VAG cues");

    // Establish confirmed profile + character for automatic mission completion persistence.
    const auto mk_profile = Access::ApplyCommand(app, omega::app::FrontEndCommand{
        .type = omega::app::FrontEndCommandType::CreateFirstProfile});
    const auto sel_profile = Access::ApplyCommand(app, omega::app::FrontEndCommand{
        .type = omega::app::FrontEndCommandType::SetActiveProfile,
        .profile_slot = omega::app::FrontEndProfileSlot::First});
    const auto mk_char = Access::ApplyCommand(app, omega::app::FrontEndCommand{
        .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
    const auto sel_char = Access::ApplyCommand(app, omega::app::FrontEndCommand{
        .type = omega::app::FrontEndCommandType::SetActiveCharacter,
        .character_slot = omega::app::FrontEndCharacterSlot::First});
    Check(mk_profile.has_value() && sel_profile.has_value() &&
              mk_char.has_value() && sel_char.has_value(),
        "confirmed profile and character establish for mission world auto-persistence");

    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "non-sandbox mission world enters DiagnosticPlay");

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        return app.Run(1).has_value();
    };

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // Advance 1 step so Infiltrate trigger fires (0x1), then capture F6 checkpoint.
        Check(step_one(), "mission world infiltrate step runs");
        Check(PushKey(SDL_SCANCODE_F6, true) && step_one() &&
                  PushKey(SDL_SCANCODE_F6, false) && step_one(),
            "F6 captures non-sandbox tactical checkpoint");
        const auto* session_at_chk = Access::NonSandboxTacticalSession(app);
        const auto shots_at_chk = session_at_chk ? session_at_chk->shots_fired : 99U;
        const auto npc_hp_at_chk =
            (world && !world->npcs().empty()) ? world->npcs()[0U].health.hitpoints : 0.0F;
        Check(Access::NonSandboxCheckpointCaptures(app) == 1U &&
                  world->active_checkpoint_mask() == 0x1U &&
                  shots_at_chk == 0U && npc_hp_at_chk == 100.0F,
            "F6 checkpoint captures Infiltrate state with 0 shots and full NPC health");

        // Fire 2 shots at forward NPC -> hits NPC, burns 2 rounds, triggers hit+alert audio cues.
        const std::uint64_t audio_before = Access::NonSandboxAudioEnqueued(app);
        for (int s = 0; s < 2; ++s)
        {
            Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F, false) && step_one(),
                "mission world combat shot steps");
        }
        const auto* session_mid = Access::NonSandboxTacticalSession(app);
        Check(session_mid != nullptr && session_mid->shots_fired == 2U &&
                  world->npcs()[0U].health.hitpoints < npc_hp_at_chk &&
                  Access::NonSandboxAudioEnqueued(app) >= audio_before + 3U,
            "combat shots damage NPC, consume ammo, and trigger mounted fire + hit audio cues");

        // Press F7 to restore checkpoint -> exact ammo, shots, and NPC HP revert cleanly.
        Check(PushKey(SDL_SCANCODE_F7, true) && step_one() &&
                  PushKey(SDL_SCANCODE_F7, false) && step_one(),
            "F7 restores non-sandbox tactical checkpoint");
        const auto* session_restored = Access::NonSandboxTacticalSession(app);
        const auto mag_restored = session_restored
            ? omega::gameplay::GetActiveItem(session_restored->loadout)
            : std::nullopt;
        Check(Access::NonSandboxCheckpointRestores(app) == 1U &&
                  session_restored != nullptr && session_restored->shots_fired == 0U &&
                  mag_restored.has_value() && mag_restored->magazine_ammo == 30U &&
                  world->npcs()[0U].health.hitpoints == 100.0F &&
                  world->live_npc_count() == 1U,
            "F7 restores exact pre-combat shots, ammo, and NPC health");

        // Defeat the patrol NPC (5 primary hits = 110 dmg >= 100 HP) and advance 2 steps
        // so Neutralize (0x2) + Extract (0x4) complete the full 3-phase mission DAG
        // and automatically persist to CampaignProgressStore + BriefingRoomSession.
        for (int s = 0; s < 5; ++s)
        {
            Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F, false) && step_one(),
                "mission world lethal shot steps");
        }
        Check(step_one() && step_one(), "mission world post-defeat extract steps run");
        Check(world->live_npc_count() == 0U && world->mission_completed() &&
                  world->active_checkpoint_mask() == 0x7U &&
                  Access::NonSandboxCampaignSaves(app) == 1U &&
                  app.briefing_room_session().summary().completed_missions == 1U,
            "defeating NPC + extract completes 3-phase DAG (0x7) and auto-persists to CampaignProgressStore and BriefingRoomSession");
    }

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasNonSandboxTacticalRuntime(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "mission world teardown detaches audio stream and releases all meshes with zero leaks");
}

void TestNonSandboxCaptionStripClearedOnLevelSwitch(const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "caption_switch_root";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", 2U, true, false) &&
              WriteMountedLevel(root, "ITALY", 3U, true, false),
        "caption level-switch two-level fixture writes cleanly");

    omega::runtime::RuntimeSettings caption_settings{};
    caption_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(started.has_value() && config.has_value(),
        "caption level-switch content starts cleanly");
    if (!started || !config)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*config), caption_settings, std::move(*started));
    Check(created.has_value(), "non-sandbox app boots for caption level-switch test");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto gpu_before_caption = Access::HostGpuSnapshot(app);
    Check(app.textured_level_scene_active() &&
              app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "non-sandbox caption level-switch app enters DiagnosticPlay");

    Access::PushSubtitleCue(app, omega::runtime::SubtitlePriority::Action,
        "SFX", "WEAPON FIRE", 2000U);
    Access::AdvanceSubtitlesAndRefresh(app, 0U);
    Check(Access::HasCaptionStripTexture(app) &&
              !Access::ActiveOverlayDrawList(app).commands().empty() &&
              Access::HostGpuSnapshot(app).textures.resident_slots ==
                  gpu_before_caption.textures.resident_slots + 1U,
        "non-sandbox caption strip allocates 1 texture and populates overlay draw list");

    // Switch MINSK (2 textures) -> ITALY (3 textures) via 1-arg ReleaseDiagnosticScenePresentation:
    // caption strip texture and caption_overlay_draw_list must clear immediately with zero leaks.
    app.SelectPreviousBriefingScene();
    const auto deployed = app.DeploySelectedBriefingLevel();
    Check(deployed.has_value() && *deployed == "ITALY" &&
              !Access::HasCaptionStripTexture(app) &&
              Access::ActiveOverlayDrawList(app).commands().empty() &&
              Access::HostGpuSnapshot(app).textures.resident_slots ==
                  gpu_before_caption.textures.resident_slots + 1U,
        "level switch clears caption strip texture and overlay draw list via 1-arg ReleaseDiagnosticScenePresentation");

    Access::ReleaseDiagnosticScene(app);
}

void TestNonSandboxPopAtmosphereAndWorldWiring(const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "pop_wired_root";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", 2U, true, false),
        "POP-wired mounted level base fixture writes cleanly");

    // Overwrite DATA.POP with a full synthetic multi-section POP containing TER:, NPC:,
    // WPN:, PLR:, SKY:, PNT:, DIR:, ENV:, NOD:, CAM:+NIS:, INV:, and BUG:.
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : "C001.VUM");
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");

    // NPC: 1 sentry at (4.0, 12.0, 0.0) matching NOD node 0.
    AppendText(pop, "NPC:");
    AppendU32(pop, 1U);
    {
        const std::size_t rec_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 0x1001U);
        AppendText(pop, "sentry_pop.mdl");
        pop.push_back(std::byte{0U});
        while (((pop.size() - rec_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendU32(pop, 0xFFFFFF00U);
        AppendU32(pop, 200U);
        AppendU32(pop, 100U);
        AppendF32(pop, 4.0F);
        AppendF32(pop, 12.0F);
        AppendF32(pop, 0.0F);
        for (int i = 0; i < 4; ++i)
            AppendF32(pop, i == 3 ? 1.0F : 0.0F);
    }

    // WPN: 1 loadout entry with 3 item IDs.
    AppendText(pop, "WPN:");
    AppendU32(pop, 1U);
    AppendU32(pop, 3U);
    AppendU32(pop, 10U);
    AppendU32(pop, 20U);
    AppendU32(pop, 30U);

    // PLR: 1 player spawn at (-6.0, -4.0, 0.0) with identity 3x3 basis.
    AppendText(pop, "PLR:");
    AppendU32(pop, 1U);
    {
        const std::size_t rec_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 7001U);
        AppendU32(pop, 1U);
        AppendU32(pop, 0U);
        AppendText(pop, "PLAYER_START");
        pop.push_back(std::byte{0U});
        while (((pop.size() - rec_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendF32(pop, -6.0F);
        AppendF32(pop, -4.0F);
        AppendF32(pop, 0.0F);
        constexpr std::array<float, 9U> kIdentityBasis{
            1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        for (const float v : kIdentityBasis)
            AppendF32(pop, v);
    }

    AppendText(pop, "SKY:");
    AppendU32(pop, 0U);

    // PNT: 1 point light (88 bytes).
    AppendText(pop, "PNT:");
    AppendU32(pop, 1U);
    AppendU32(pop, 301U);
    for (int w = 1; w <= 4; ++w)
        AppendU32(pop, 0U);
    AppendF32(pop, 2.0F);
    AppendF32(pop, 4.0F);
    AppendF32(pop, 6.0F);
    AppendF32(pop, 0.8F);
    AppendF32(pop, 0.7F);
    AppendF32(pop, 0.5F);
    AppendF32(pop, 8.0F);
    AppendF32(pop, 32.0F);
    for (int w = 13; w <= 21; ++w)
        AppendU32(pop, 0U);

    // DIR: 1 directional light (0.0, 0.6, 0.8), 44 bytes.
    AppendText(pop, "DIR:");
    AppendU32(pop, 1U);
    AppendU32(pop, 401U);
    AppendU32(pop, 0U);
    AppendU32(pop, 0U);
    AppendF32(pop, 0.0F);
    AppendF32(pop, 0.6F);
    AppendF32(pop, 0.8F);
    AppendF32(pop, 0.9F);
    AppendF32(pop, 0.85F);
    AppendF32(pop, 0.75F);
    AppendU32(pop, 0U);
    AppendF32(pop, 0.5F);

    // ENV: 1 environment with fog_near=40, fog_far=220, fog_rgb=(0.10, 0.15, 0.20), 76 bytes.
    AppendText(pop, "ENV:");
    AppendU32(pop, 1U);
    AppendU32(pop, 501U);
    AppendU32(pop, 7U);
    AppendF32(pop, 0.25F);
    AppendF32(pop, 0.30F);
    AppendF32(pop, 0.35F);
    AppendU32(pop, 0U);
    AppendF32(pop, 0.5F);
    AppendF32(pop, 40.0F);
    AppendF32(pop, 220.0F);
    AppendF32(pop, 0.10F);
    AppendF32(pop, 0.15F);
    AppendF32(pop, 0.20F);
    for (int w = 12; w <= 18; ++w)
        AppendU32(pop, 0U);

    // NOD: 2 linked nav nodes; node 0 at (4,12,0) links to node 1 at (16,12,0).
    AppendText(pop, "NOD:");
    AppendU32(pop, 2U);
    const auto append_nod = [&](const std::uint32_t id, const float x, const float y,
                                const float z, const std::uint32_t neighbor) {
        AppendU32(pop, 12U);
        AppendU32(pop, id);
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendF32(pop, x);
        AppendF32(pop, y);
        AppendF32(pop, z);
        for (int i = 0; i < 6; ++i)
            AppendF32(pop, 0.0F);
        AppendU32(pop, 1U);
        AppendU32(pop, neighbor);
        AppendU32(pop, 4U);
    };
    append_nod(0x3001U, 4.0F, 12.0F, 0.0F, 1U);
    append_nod(0x3002U, 16.0F, 12.0F, 0.0F, 0U);

    // CAM: 2 camera placements (56 bytes each) + embedded NIS: 0.
    AppendText(pop, "CAM:");
    AppendU32(pop, 2U);
    for (std::uint32_t c = 0U; c < 2U; ++c)
    {
        AppendU32(pop, 601U + c);
        AppendU32(pop, 0U);
        for (int p = 0; p < 12; ++p)
            AppendF32(pop, static_cast<float>(p + 1));
    }
    AppendText(pop, "NIS:");
    AppendU32(pop, 0U);

    // INV: 2 pickups (84 bytes each).
    AppendText(pop, "INV:");
    AppendU32(pop, 2U);
    const auto append_inv = [&](const std::uint32_t id, const float x, const float y,
                                const float z, const std::uint32_t cat, const std::uint32_t sub) {
        AppendU32(pop, id);
        AppendU32(pop, 0U);
        AppendF32(pop, x);
        AppendF32(pop, y);
        AppendF32(pop, z);
        AppendU32(pop, 0U);
        AppendU32(pop, cat);
        AppendU32(pop, sub);
        for (int w = 8; w <= 20; ++w)
            AppendU32(pop, 0U);
    };
    append_inv(801U, -2.0F, -4.0F, 0.0F, 3U, 11U);
    append_inv(802U, 10.0F, 8.0F, 0.0F, 4U, 22U);

    AppendText(pop, "BUG:");
    AppendU32(pop, 0U);

    Check(WriteFileBytes(root / "GAMEDATA" / "MINSK" / "DATA.POP", pop),
        "POP-wired synthetic DATA.POP writes cleanly");

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(started.has_value() && config.has_value(),
        "POP-wired mounted level content starts cleanly");
    if (!started || !config)
        return;

    const omega::runtime::RuntimeSettings default_settings{};
    auto created = Access::CreateNonSandbox(
        std::move(*config), default_settings, std::move(*started));
    Check(created.has_value(), "non-sandbox app boots POP-wired level cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto atm = app.ActiveRenderAtmosphere();
    const auto near_f = [](const float a, const float b) noexcept {
        return std::fabs(a - b) < 1.0e-3F;
    };
    Check(app.textured_level_scene_active() && Access::HasNonSandboxTacticalRuntime(app),
        "POP-wired level adopts textured scene and tactical runtime");
    Check(near_f(atm.fog_color.x, 0.10F) && near_f(atm.fog_color.y, 0.15F) &&
              near_f(atm.fog_color.z, 0.20F) && near_f(atm.fog_near, 40.0F) &&
              near_f(atm.fog_far, 220.0F) && near_f(atm.fog_max_strength, 0.82F) &&
              near_f(atm.key_light_direction.x, 0.0F) &&
              near_f(atm.key_light_direction.y, 0.6F) &&
              near_f(atm.key_light_direction.z, 0.8F) &&
              near_f(atm.alpha_cutout_threshold, 0.50F),
        "ActiveRenderAtmosphere applies POP ENV fog, DIR light direction, and 0.50F GS cutout");
    Check(app.PopCameraCount() == 2U,
        "PopCameraCount captures bounded CAM: placements from mounted DATA.POP");

    const auto* session = Access::NonSandboxTacticalSession(app);
    const auto* world = Access::NonSandboxMissionWorld(app);
    Check(app.NonSandboxUsedPopPlayerSpawn() && session != nullptr &&
              near_f(session->character.position.x, -6.0F) &&
              near_f(session->character.position.y, -4.0F),
        "NonSandboxTacticalRuntime spawns player at POP PLR: position");
    Check(app.NonSandboxPickupCount() == 2U,
        "NonSandboxTacticalRuntime registers both POP INV: pickups");
    Check(app.NonSandboxNavLinkedNpcCount() == 1U && world != nullptr &&
              world->npcs().size() == 1U &&
              near_f(world->npcs()[0U].patrol_b[0U], 16.0F) &&
              near_f(world->npcs()[0U].patrol_b[1U], 12.0F),
        "NonSandboxTacticalRuntime links POP NPC patrol target to connected NOD: neighbor");

    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "POP-wired non-sandbox level renders cleanly through DiagnosticPlay");
    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "POP-wired non-sandbox level teardown releases all meshes with zero leaks");
}

void TestNonSandboxPopPointLightsNearestFourAndCamPresetCycling(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "pop_pnt_cam_cycle_root";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", 2U, true, false),
        "PNT/CAM cycling level root writes cleanly");

    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : "C001.VUM");
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");
    AppendText(pop, "NPC:");
    AppendU32(pop, 0U);
    AppendText(pop, "WPN:");
    AppendU32(pop, 0U);

    AppendText(pop, "PLR:");
    AppendU32(pop, 1U);
    {
        const std::size_t rec_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 7101U);
        AppendU32(pop, 1U);
        AppendU32(pop, 0U);
        AppendText(pop, "PLAYER_START");
        pop.push_back(std::byte{0U});
        while (((pop.size() - rec_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendF32(pop, -6.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        constexpr std::array<float, 9U> kIdentityBasis{
            1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        for (const float v : kIdentityBasis)
            AppendF32(pop, v);
    }

    AppendText(pop, "SKY:");
    AppendU32(pop, 0U);

    // PNT: 6 point lights at x = -8, -4, 0, 4, 30, 34 (88 bytes each).
    AppendText(pop, "PNT:");
    AppendU32(pop, 6U);
    const auto append_pnt = [&](const std::uint32_t id, const float x, const float r,
                                const float g, const float b) {
        AppendU32(pop, id);
        for (int w = 1; w <= 4; ++w)
            AppendU32(pop, 0U);
        AppendF32(pop, x);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, r);
        AppendF32(pop, g);
        AppendF32(pop, b);
        AppendF32(pop, 4.0F);
        AppendF32(pop, 20.0F);
        for (int w = 13; w <= 21; ++w)
            AppendU32(pop, 0U);
    };
    append_pnt(301U, -8.0F, 1.0F, 0.1F, 0.1F);
    append_pnt(302U, -4.0F, 0.1F, 1.0F, 0.1F);
    append_pnt(303U, 0.0F, 0.1F, 0.1F, 1.0F);
    append_pnt(304U, 4.0F, 1.0F, 1.0F, 0.1F);
    append_pnt(305U, 30.0F, 1.0F, 0.1F, 1.0F);
    append_pnt(306U, 34.0F, 0.1F, 1.0F, 1.0F);

    AppendText(pop, "DIR:");
    AppendU32(pop, 0U);
    AppendText(pop, "ENV:");
    AppendU32(pop, 0U);
    AppendText(pop, "NOD:");
    AppendU32(pop, 0U);

    // CAM: 2 distinct camera presets (56 bytes each) + NIS: 0.
    AppendText(pop, "CAM:");
    AppendU32(pop, 2U);
    const auto append_cam = [&](const std::uint32_t id, const float ex, const float ey,
                                const float ez, const float tx, const float ty, const float tz) {
        AppendU32(pop, id);
        AppendU32(pop, 0U);
        AppendF32(pop, ex);
        AppendF32(pop, ey);
        AppendF32(pop, ez);
        AppendF32(pop, tx);
        AppendF32(pop, ty);
        AppendF32(pop, tz);
        for (int p = 6; p < 12; ++p)
            AppendF32(pop, 0.0F);
    };
    append_cam(601U, 0.0F, -25.0F, 12.0F, 0.0F, 0.0F, 0.0F);
    append_cam(602U, 25.0F, 10.0F, 18.0F, 0.0F, 0.0F, 0.0F);
    AppendText(pop, "NIS:");
    AppendU32(pop, 0U);
    AppendText(pop, "INV:");
    AppendU32(pop, 0U);
    AppendText(pop, "BUG:");
    AppendU32(pop, 0U);

    Check(WriteFileBytes(root / "GAMEDATA" / "MINSK" / "DATA.POP", pop),
        "PNT/CAM synthetic DATA.POP writes cleanly");

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(started.has_value() && config.has_value(),
        "PNT/CAM mounted level content starts cleanly");
    if (!started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(*started));
    Check(created.has_value(), "PNT/CAM non-sandbox app boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto near_f = [](const float a, const float b) noexcept {
        return std::fabs(a - b) < 1.0e-3F;
    };

    Check(app.PopPointLightCount() == 6U && app.PopCameraCount() == 2U &&
              !app.ActivePopCameraPresetIndex().has_value(),
        "mounted level retains all 6 PNT lights, 2 CAM presets, and starts in tactical camera");

    // Nearest 4 to player at x=-6.0 are x=-8.0, -4.0 (tie-broken by index), 0.0, 4.0.
    const auto atm_initial = app.ActiveRenderAtmosphere();
    Check(atm_initial.point_light_count == 4U &&
              near_f(atm_initial.point_lights[0U].position.x, -8.0F) &&
              near_f(atm_initial.point_lights[1U].position.x, -4.0F) &&
              near_f(atm_initial.point_lights[2U].position.x, 0.0F) &&
              near_f(atm_initial.point_lights[3U].position.x, 4.0F),
        "ActiveRenderAtmosphere selects the 4 closest PNT lights around initial spawn");

    // Move player near x=32.0 (at resting floor height) -> nearest 4 shift to x=30.0, 34.0 (tie-broken by index), 4.0, 0.0.
    Access::SetNonSandboxPlayerPosition(app, {.x = 32.0F, .y = 0.0F, .z = omega::app::kMissionPlayerColliderRadius});
    const auto atm_moved = app.ActiveRenderAtmosphere();
    Check(atm_moved.point_light_count == 4U &&
              near_f(atm_moved.point_lights[0U].position.x, 30.0F) &&
              near_f(atm_moved.point_lights[1U].position.x, 34.0F) &&
              near_f(atm_moved.point_lights[2U].position.x, 4.0F) &&
              near_f(atm_moved.point_lights[3U].position.x, 0.0F),
        "ActiveRenderAtmosphere updates nearest-4 PNT lights dynamically as player moves");

    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "PNT/CAM level enters DiagnosticPlay cleanly");

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    Check(step_one(), "PNT/CAM baseline follow camera settles on floor");
    const auto cam_tactical = Access::ActiveSceneCamera(app);
    Check(cam_tactical.has_value(), "baseline tactical camera is present");

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // F11 #1: nullopt -> preset 0
        Check(PushKey(SDL_SCANCODE_F11, true) && step_one() &&
                  PushKey(SDL_SCANCODE_F11, false) && step_one(),
            "F11 first press steps cleanly");
        const auto cam_preset_0 = Access::ActiveSceneCamera(app);
        Check(app.ActivePopCameraPresetIndex() == std::optional<std::size_t>{0U} &&
                  cam_preset_0.has_value() && cam_tactical.has_value() &&
                  *cam_preset_0 != *cam_tactical,
            "F11 #1 selects POP CAM preset 0 and updates active scene camera");

        // F11 #2: preset 0 -> preset 1
        Check(PushKey(SDL_SCANCODE_F11, true) && step_one() &&
                  PushKey(SDL_SCANCODE_F11, false) && step_one(),
            "F11 second press steps cleanly");
        const auto cam_preset_1 = Access::ActiveSceneCamera(app);
        Check(app.ActivePopCameraPresetIndex() == std::optional<std::size_t>{1U} &&
                  cam_preset_1.has_value() && cam_preset_0.has_value() &&
                  *cam_preset_1 != *cam_preset_0,
            "F11 #2 advances to POP CAM preset 1 with distinct camera matrix");

        // F11 #3: preset 1 -> nullopt (restores tactical framing)
        Check(PushKey(SDL_SCANCODE_F11, true) && step_one() &&
                  PushKey(SDL_SCANCODE_F11, false) && step_one(),
            "F11 third press steps cleanly");
        const auto cam_restored = Access::ActiveSceneCamera(app);
        Check(!app.ActivePopCameraPresetIndex().has_value() &&
                  cam_restored.has_value() && cam_tactical.has_value() &&
                  *cam_restored == *cam_tactical,
            "F11 #3 wraps back to nullopt and restores baseline tactical camera framing");
    }

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
              !app.ActivePopCameraPresetIndex().has_value(),
        "PNT/CAM level teardown releases all meshes cleanly with zero leaks");
}

void TestNonSandboxVumBlendSplitIsoSkmActorAndSpatialSndEmitters(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave20_vum_actor_snd_root";
    const std::filesystem::path level_dir = root / "GAMEDATA" / "MINSK";
    const std::filesystem::path shared_dir = root / "GAMEDATA" / "SHARED";
    Check(WriteMountedRootHeader(root), "Wave 20 root header writes cleanly");

    // 1. Three VUM cells sharing ONE texture M000.TGA but carrying Additive (C000),
    // OpaqueCutout (C001), and AlphaBlend (C002) deliberately out of order so we verify
    // both per-blend splitting and OpaqueCutout -> AlphaBlend -> Additive pass ordering.
    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(40.0F, 0.0F);
    const std::vector<std::byte> vum_add =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", -10.5F, -6.5F, -4.5F, -0.5F, true, 0x68U);
    const std::vector<std::byte> vum_opaque =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", -4.5F, -0.5F, -4.5F, -0.5F, false, 0U);
    const std::vector<std::byte> vum_alpha =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", 1.5F, 5.5F, -4.5F, -0.5F, true, 0x44U);

    // 2. Synthetic .SKM + .SKEL + .SKL + .SKA actor bundle.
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
    const std::array<std::array<std::int16_t, 3>, 4> pts{{
        {0, 0, 0},
        {256, 0, 0},
        {0, 0, 512},
        {256, 0, 512},
    }};
    for (const auto& p : pts)
    {
        push_u16(skm_chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
        push_u16(skm_chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
        push_u16(skm_chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
        push_u16(skm_chunk, 32768U);
        push_u16(skm_chunk, 32768U);
        push_u16(skm_chunk, 32768U);
        push_u16(skm_chunk, 32768U);
        push_u16(skm_chunk, 33024U);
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
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, i == 0U ? 0.0F : 0.1F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
    }

    std::vector<std::byte> ska_file(112U, std::byte{0U});
    WriteU32(ska_file, 0U, 3U);
    WriteU32(ska_file, 4U, 2U);
    WriteU32(ska_file, 8U, 88U);
    WriteU32(ska_file, 12U, std::bit_cast<std::uint32_t>(1.0F / 30.0F));
    WriteU32(ska_file, 16U, 1U);
    WriteU32(ska_file, 32U, 0x1FFFFFU);
    for (int f = 0; f < 2; ++f)
    {
        AppendF32(ska_file, 0.0F);
        AppendF32(ska_file, 0.0F);
        AppendF32(ska_file, f == 0 ? 0.0F : 0.05F);
        AppendF32(ska_file, 0.0F);
        for (int b = 0; b < 21; ++b)
        {
            AppendF32(ska_file, 0.0F);
            AppendF32(ska_file, 0.0F);
            AppendF32(ska_file, f == 0 ? 0.0F : 0.1F);
            AppendF32(ska_file, f == 0 ? 1.0F : std::sqrt(1.0F - 0.01F));
        }
    }

    const std::string skl_text =
        "HERO_BON\r\n"
        "PRESET0\r\n"
        "HERO_BODY\r\n"
        "HUMANOID.SKEL\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX\r\n";
    std::vector<std::byte> skl_file;
    for (const char ch : skl_text)
        skl_file.push_back(static_cast<std::byte>(ch));

    // 3. Synthetic DATA.POP with 3 TER cells, PLR at (0,0,0), and 2 SND: emitters
    // (one within 28m hearing radius at (8,0,0), one far away at (100,0,0)).
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 3U);
    for (std::uint32_t i = 0U; i < 3U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : (i == 1U ? "C001.VUM" : "C002.VUM"));
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");
    AppendText(pop, "SND:");
    AppendU32(pop, 2U);
    const auto append_snd = [&](const std::uint32_t uid, const std::string_view name,
                                const float x, const float y, const float z) {
        AppendU32(pop, 1U);
        AppendU32(pop, 1U);
        AppendU32(pop, uid);
        const std::size_t name_start = pop.size();
        AppendText(pop, name);
        pop.push_back(std::byte{0U});
        while (((pop.size() - name_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendU32(pop, 0xFFFFFF00U);
        AppendF32(pop, x);
        AppendF32(pop, y);
        AppendF32(pop, z);
        constexpr std::array<float, 9U> kId3{
            1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        for (const float v : kId3)
            AppendF32(pop, v);
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
    };
    append_snd(901U, "near_hum", 8.0F, 0.0F, 0.0F);
    append_snd(902U, "far_hum", 100.0F, 0.0F, 0.0F);
    AppendText(pop, "INL:");
    AppendU32(pop, 0U);
    AppendText(pop, "NPC:");
    AppendU32(pop, 1U);
    {
        const std::size_t rec_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 0x2001U);
        AppendText(pop, "guard_w20.mdl");
        pop.push_back(std::byte{0U});
        while (((pop.size() - rec_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendU32(pop, 0xFFFFFF00U);
        AppendU32(pop, 200U);
        AppendU32(pop, 100U);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 14.0F);
        AppendF32(pop, 0.0F);
        for (int i = 0; i < 4; ++i)
            AppendF32(pop, i == 3 ? 1.0F : 0.0F);
    }
    AppendText(pop, "WPN:");
    AppendU32(pop, 0U);
    AppendText(pop, "PLR:");
    AppendU32(pop, 1U);
    {
        const std::size_t rec_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 7201U);
        AppendU32(pop, 1U);
        AppendU32(pop, 0U);
        AppendText(pop, "PLAYER_START");
        pop.push_back(std::byte{0U});
        while (((pop.size() - rec_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        constexpr std::array<float, 9U> kId3{
            1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        for (const float v : kId3)
            AppendF32(pop, v);
    }
    AppendText(pop, "SKY:");
    AppendU32(pop, 0U);
    AppendText(pop, "PNT:");
    AppendU32(pop, 0U);
    AppendText(pop, "DIR:");
    AppendU32(pop, 0U);
    AppendText(pop, "ENV:");
    AppendU32(pop, 0U);
    AppendText(pop, "NOD:");
    AppendU32(pop, 0U);
    AppendText(pop, "CAM:");
    AppendU32(pop, 0U);
    AppendText(pop, "NIS:");
    AppendU32(pop, 0U);
    AppendText(pop, "INV:");
    AppendU32(pop, 0U);
    AppendText(pop, "BUG:");
    AppendU32(pop, 0U);

    const std::array<HogMember, 2U> c0_members{{
        {.name = "C000.VUM", .payload = vum_add},
        {.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c1_members{{
        {.name = "C001.VUM", .payload = vum_opaque},
        {.name = "F001.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c2_members{{
        {.name = "C002.VUM", .payload = vum_alpha},
        {.name = "F002.COL", .payload = col_floor},
    }};
    const std::vector<HogMember> data_members{
        {.name = "C000.HOG", .payload = MakeHog(c0_members, 11U)},
        {.name = "C001.HOG", .payload = MakeHog(c1_members, 11U)},
        {.name = "C002.HOG", .payload = MakeHog(c2_members, 11U)},
        {.name = "HERO.SKL", .payload = skl_file},
        {.name = "HERO_BODY.SKM", .payload = skm_file},
    };
    const std::vector<HogMember> tex_members{
        {.name = "M000.TDX", .payload = MakeTranslucent32Tdx8x8(0U, 0x40U)},
        {.name = "HERO_TEX.TDX", .payload = MakeDirect24Tdx8x8(48U)},
    };
    const std::vector<HogMember> shared_members{
        {.name = "HUMANOID.SKEL", .payload = skel_file},
        {.name = "WALK.SKA", .payload = ska_file},
    };
    Check(WriteFileBytes(level_dir / "DATA.POP", pop) &&
              WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
              WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
              WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({})) &&
              WriteFileBytes(shared_dir / "COMMON.HOG", MakeHog(shared_members)),
        "Wave 20 synthetic level + actor + SND fixture writes cleanly");

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(started.has_value() && config.has_value(),
        "Wave 20 mounted level content starts cleanly");
    if (!started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(*started));
    Check(created.has_value(), "Wave 20 non-sandbox app boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.textured_level_scene_active() && Access::HasNonSandboxTacticalRuntime(app),
        "Wave 20 adopts textured level scene and tactical runtime");
    Check(app.NonSandboxVumBlendedBatchCount() == 2U,
        "VUM blend splitting preserves AlphaBlend and Additive batches on shared texture");
    Check(app.NonSandboxIsoActorLoaded() && app.NonSandboxIsoActorTriangles() > 0U,
        "non-sandbox runtime loads live ISO SKL/SKM/SKEL/SKA actor bundle cleanly");

    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 20 non-sandbox level enters DiagnosticPlay cleanly");
    const auto& draws = Access::ActiveMeshDrawList(app).commands();
    Check(draws.size() >= 5U &&
              draws[0U].texture == draws[1U].texture &&
              draws[1U].texture == draws[2U].texture &&
              draws[0U].blend_mode == omega::runtime::RenderMeshBlendMode::OpaqueCutout &&
              draws[1U].blend_mode == omega::runtime::RenderMeshBlendMode::AlphaBlend &&
              draws[2U].blend_mode == omega::runtime::RenderMeshBlendMode::Additive,
        "VUM draw commands split on same texture in OpaqueCutout -> AlphaBlend -> Additive order and append actor draws");

    const std::size_t meshes_before_anim = Access::HostMeshSnapshot(app).resident_slots;
    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        Check(step_one() && step_one() && step_one(),
            "Wave 20 animated ISO actor and spatial SND emitters step cleanly");
    }
    Check(Access::HostMeshSnapshot(app).resident_slots == meshes_before_anim,
        "transactional animated SKA actor re-upload leaks zero GPU mesh slots");
    Check(app.NonSandboxSpatialEmitterTriggerCount() == 1U,
        "proximity SND emitter within 28m triggers once with cooldown while distant emitter stays silent");

    const std::size_t expected_released_textures =
        Access::LevelTextureCount(app) + (Access::HasNonSandboxIsoActorTexture(app) ? 1U : 0U);
    const std::size_t tex_before_release = Access::HostGpuSnapshot(app).textures.resident_slots;
    Access::ReleaseDiagnosticScene(app);
    Check(!app.NonSandboxIsoActorLoaded() &&
              Access::HostMeshSnapshot(app).resident_slots == 0U &&
              Access::HostGpuSnapshot(app).textures.resident_slots +
                      expected_released_textures ==
                  tex_before_release,
        "Wave 20 teardown releases all environment and ISO actor meshes and textures with zero leaks");
}

void TestNonSandboxSubtractiveFogVariantsAndClipSwitching(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave21_subtractive_variants_root";
    const std::filesystem::path level_dir = root / "GAMEDATA" / "MINSK";
    const std::filesystem::path shared_dir = root / "GAMEDATA" / "SHARED";
    Check(WriteMountedRootHeader(root), "Wave 21 root header writes cleanly");

    // 1. Three VUM cells sharing M000.TGA:
    //    C000: Subtractive (0x62, ABE=1, FGE=0)
    //    C001: OpaqueCutout (ABE=0, FGE=1 -> fog_enabled=true)
    //    C002: OpaqueCutout (ABE=0, FGE=0 -> fog_enabled=false)
    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(40.0F, 0.0F);
    const std::vector<std::byte> vum_sub =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", -10.5F, -6.5F, -4.5F, -0.5F, true, 0x62U, false);
    const std::vector<std::byte> vum_op_fog =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", -4.5F, -0.5F, -4.5F, -0.5F, false, 0U, true);
    const std::vector<std::byte> vum_op_nofog =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", 1.5F, 5.5F, -4.5F, -0.5F, false, 0U, false);

    // 2. Synthetic SKM, SKEL, 3 SKL manifests (HERO, ALPHA_GUARD, BETA_SNIPER), and 4 SKA clips.
    auto push_u8 = [](std::vector<std::byte>& b, const std::uint8_t v) {
        b.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& b, const std::uint16_t v) {
        push_u8(b, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(b, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    auto make_skm = [&](const std::int16_t width_scale) {
        std::vector<std::byte> chunk;
        auto push_vif = [&](const std::uint8_t cmd, const std::uint8_t num, const std::uint16_t imm) {
            AppendU32(chunk, static_cast<std::uint32_t>(imm) |
                                 (static_cast<std::uint32_t>(num) << 16U) |
                                 (static_cast<std::uint32_t>(cmd) << 24U));
        };
        push_vif(0x6CU, 1U, 117U);
        AppendF32(chunk, 0.0F);
        AppendF32(chunk, 1.0F);
        AppendF32(chunk, -1.0F);
        AppendF32(chunk, 16.0F);
        push_vif(0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
        push_u16(chunk, 0U);
        push_u16(chunk, 4U);
        push_u16(chunk, 140U);
        push_u16(chunk, 0U);
        push_u16(chunk, 4U);
        push_u16(chunk, 4U);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);
        push_vif(0x05U, 0U, 1U);
        push_vif(0x6DU, 8U, 0x4004U);
        const std::array<std::array<std::int16_t, 3>, 4> pts{{
            {0, 0, 0},
            {width_scale, 0, 0},
            {0, 0, 512},
            {width_scale, 0, 512},
        }};
        for (const auto& p : pts)
        {
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 33024U);
        }
        push_vif(0x05U, 0U, 0U);
        push_vif(0x6EU, 1U, 80U);
        push_u8(chunk, 0x80U);
        push_u8(chunk, 0x81U);
        push_u8(chunk, 0x02U);
        push_u8(chunk, 0x03U);
        push_vif(0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            AppendU32(chunk, 0U);

        std::vector<std::byte> skm;
        push_u8(skm, 1U);
        push_u8(skm, 3U);
        push_u8(skm, static_cast<std::uint8_t>(chunk.size() / 16U));
        push_u8(skm, 4U);
        while ((skm.size() % 16U) != 0U)
            push_u8(skm, 0U);
        skm.insert(skm.end(), chunk.begin(), chunk.end());
        return skm;
    };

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
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, i == 0U ? 0.0F : 0.1F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
    }

    auto make_ska = [&](const float z_delta) {
        std::vector<std::byte> ska(112U, std::byte{0U});
        WriteU32(ska, 0U, 3U);
        WriteU32(ska, 4U, 2U);
        WriteU32(ska, 8U, 88U);
        WriteU32(ska, 12U, std::bit_cast<std::uint32_t>(1.0F / 30.0F));
        WriteU32(ska, 16U, 1U);
        WriteU32(ska, 32U, 0x1FFFFFU);
        for (int f = 0; f < 2; ++f)
        {
            AppendF32(ska, 0.0F);
            AppendF32(ska, 0.0F);
            AppendF32(ska, f == 0 ? 0.0F : z_delta);
            AppendF32(ska, 0.0F);
            for (int b = 0; b < 21; ++b)
            {
                AppendF32(ska, 0.0F);
                AppendF32(ska, 0.0F);
                AppendF32(ska, f == 0 ? 0.0F : 0.08F);
                AppendF32(ska, f == 0 ? 1.0F : std::sqrt(1.0F - 0.0064F));
            }
        }
        return ska;
    };

    auto make_skl = [&](const std::string_view part_stem, const std::string_view tex_stem) {
        std::string txt;
        txt += "HERO_BON\r\nPRESET0\r\n";
        txt += part_stem;
        txt += "\r\nHUMANOID.SKEL\r\n";
        for (int p = 0; p < 3; ++p)
        {
            txt += part_stem;
            txt += "\r\n";
            txt += tex_stem;
            txt += "\r\n";
        }
        std::vector<std::byte> out;
        for (const char ch : txt)
            out.push_back(static_cast<std::byte>(ch));
        return out;
    };

    // 3. Synthetic DATA.POP with 2 distinct NPC models + SKY: + ENV: for clear-color tint.
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 3U);
    for (std::uint32_t i = 0U; i < 3U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : (i == 1U ? "C001.VUM" : "C002.VUM"));
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");
    AppendText(pop, "NPC:");
    AppendU32(pop, 2U);
    const auto append_npc = [&](const std::uint32_t uid, const std::string_view model_name,
                                const float x, const float y) {
        const std::size_t rec_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, uid);
        AppendText(pop, model_name);
        pop.push_back(std::byte{0U});
        while (((pop.size() - rec_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendU32(pop, 0xFFFFFF00U);
        AppendU32(pop, 200U);
        AppendU32(pop, 100U);
        AppendF32(pop, x);
        AppendF32(pop, y);
        AppendF32(pop, 0.0F);
        for (int i = 0; i < 4; ++i)
            AppendF32(pop, i == 3 ? 1.0F : 0.0F);
    };
    append_npc(0x3001U, "alpha_guard.mdl", 0.0F, 12.0F);
    append_npc(0x3002U, "beta_sniper.mdl", 6.0F, 12.0F);

    AppendText(pop, "WPN:");
    AppendU32(pop, 0U);
    AppendText(pop, "PLR:");
    AppendU32(pop, 1U);
    {
        const std::size_t rec_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 7301U);
        AppendU32(pop, 1U);
        AppendU32(pop, 0U);
        AppendText(pop, "PLAYER_START");
        pop.push_back(std::byte{0U});
        while (((pop.size() - rec_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        constexpr std::array<float, 9U> kId3{
            1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        for (const float v : kId3)
            AppendF32(pop, v);
    }

    // SKY: 1 sky descriptor (param0 = 20.0F).
    AppendText(pop, "SKY:");
    AppendU32(pop, 1U);
    {
        AppendU32(pop, 1U);
        AppendU32(pop, 0x77U);
        const std::size_t name_start = pop.size();
        AppendText(pop, "sky_dawn");
        pop.push_back(std::byte{0U});
        while (((pop.size() - name_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendF32(pop, 20.0F);
        AppendF32(pop, 0.0F);
        AppendU32(pop, 0U);
        AppendU32(pop, 0xFFFFFF00U);
    }

    AppendText(pop, "PNT:");
    AppendU32(pop, 0U);
    AppendText(pop, "DIR:");
    AppendU32(pop, 0U);

    // ENV: 1 environment with fog_rgb=(0.40, 0.50, 0.80) for SKY clear-color modulation.
    AppendText(pop, "ENV:");
    AppendU32(pop, 1U);
    AppendU32(pop, 511U);
    AppendU32(pop, 7U);
    AppendF32(pop, 0.25F);
    AppendF32(pop, 0.30F);
    AppendF32(pop, 0.35F);
    AppendU32(pop, 0U);
    AppendF32(pop, 0.5F);
    AppendF32(pop, 40.0F);
    AppendF32(pop, 200.0F);
    AppendF32(pop, 0.40F);
    AppendF32(pop, 0.50F);
    AppendF32(pop, 0.80F);
    for (int w = 12; w <= 18; ++w)
        AppendU32(pop, 0U);

    AppendText(pop, "NOD:");
    AppendU32(pop, 0U);
    AppendText(pop, "CAM:");
    AppendU32(pop, 0U);
    AppendText(pop, "NIS:");
    AppendU32(pop, 0U);
    AppendText(pop, "INV:");
    AppendU32(pop, 0U);
    AppendText(pop, "BUG:");
    AppendU32(pop, 0U);

    const std::array<HogMember, 2U> c0_members{{
        {.name = "C000.VUM", .payload = vum_sub},
        {.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c1_members{{
        {.name = "C001.VUM", .payload = vum_op_fog},
        {.name = "F001.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c2_members{{
        {.name = "C002.VUM", .payload = vum_op_nofog},
        {.name = "F002.COL", .payload = col_floor},
    }};
    const std::vector<HogMember> data_members{
        {.name = "C000.HOG", .payload = MakeHog(c0_members, 11U)},
        {.name = "C001.HOG", .payload = MakeHog(c1_members, 11U)},
        {.name = "C002.HOG", .payload = MakeHog(c2_members, 11U)},
        {.name = "HERO.SKL", .payload = make_skl("HERO_BODY", "HERO_TEX")},
        {.name = "HERO_BODY.SKM", .payload = make_skm(256)},
        {.name = "ALPHA_GUARD.SKL", .payload = make_skl("ALPHA_BODY", "ALPHA_TEX")},
        {.name = "ALPHA_BODY.SKM", .payload = make_skm(320)},
        {.name = "BETA_SNIPER.SKL", .payload = make_skl("BETA_BODY", "BETA_TEX")},
        {.name = "BETA_BODY.SKM", .payload = make_skm(192)},
    };
    const std::vector<HogMember> tex_members{
        {.name = "M000.TDX", .payload = MakeDirect24Tdx8x8(0U)},
        {.name = "HERO_TEX.TDX", .payload = MakeDirect24Tdx8x8(32U)},
        {.name = "ALPHA_TEX.TDX", .payload = MakeDirect24Tdx8x8(96U)},
        {.name = "BETA_TEX.TDX", .payload = MakeDirect24Tdx8x8(160U)},
    };
    const std::vector<HogMember> shared_members{
        {.name = "HUMANOID.SKEL", .payload = skel_file},
        {.name = "IDLE.SKA", .payload = make_ska(0.02F)},
        {.name = "WALK.SKA", .payload = make_ska(0.06F)},
        {.name = "CROUCH.SKA", .payload = make_ska(0.04F)},
        {.name = "AIM.SKA", .payload = make_ska(0.08F)},
    };
    Check(WriteFileBytes(level_dir / "DATA.POP", pop) &&
              WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
              WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
              WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({})) &&
              WriteFileBytes(shared_dir / "COMMON.HOG", MakeHog(shared_members)),
        "Wave 21 synthetic level + multi-variant NPCs + 4 SKA clips writes cleanly");

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(started.has_value() && config.has_value(),
        "Wave 21 mounted level content starts cleanly");
    if (!started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(*started));
    Check(created.has_value(), "Wave 21 non-sandbox app boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.NonSandboxVumBlendedBatchCount() == 1U &&
              app.NonSandboxVumFogDisabledBatchCount() == 2U,
        "VUM Subtractive blend and per-batch PRIM.FGE fog_enabled split cleanly");
    Check(app.NonSandboxIsoActorLoaded() && app.NonSandboxNpcVariantCount() == 2U,
        "non-sandbox runtime loads 2 distinct PopNpcSpawn::model ISO actor variants");

    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 21 enters DiagnosticPlay cleanly");

    const auto clear = Access::ActiveClearColor(app);
    Check(clear.blue > 60U && clear.green > 30U,
        "POP SKY: + ENV: gently tints DiagnosticPlay clear color away from dark default");

    const auto& draws = Access::ActiveMeshDrawList(app).commands();
    Check(draws.size() == 6U &&
              draws[0U].blend_mode == omega::runtime::RenderMeshBlendMode::OpaqueCutout &&
              !draws[0U].fog_enabled &&
              draws[1U].blend_mode == omega::runtime::RenderMeshBlendMode::OpaqueCutout &&
              draws[1U].fog_enabled &&
              draws[2U].blend_mode == omega::runtime::RenderMeshBlendMode::Subtractive &&
              !draws[2U].fog_enabled &&
              draws[4U].mesh != draws[5U].mesh,
        "Subtractive + per-draw fog_enabled order cleanly and distinct NPC variants bind distinct meshes");

    const std::size_t meshes_before_anim = Access::HostMeshSnapshot(app).resident_slots;
    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        Check(step_one(), "Wave 21 idle step succeeds");
        const std::size_t clip_idle = app.NonSandboxActiveActorClipIndex();

        Check(PushKey(SDL_SCANCODE_W, true) && step_one(), "Wave 21 walk step succeeds");
        const std::size_t clip_walk = app.NonSandboxActiveActorClipIndex();
        Check(PushKey(SDL_SCANCODE_W, false) && step_one(), "Wave 21 walk release succeeds");

        Check(PushKey(SDL_SCANCODE_LCTRL, true) && step_one(), "Wave 21 crouch step succeeds");
        const std::size_t clip_crouch = app.NonSandboxActiveActorClipIndex();
        Check(PushKey(SDL_SCANCODE_LCTRL, false) && step_one(), "Wave 21 crouch release succeeds");

        Check(PushKey(SDL_SCANCODE_F, true) && step_one(), "Wave 21 fire/aim step succeeds");
        const std::size_t clip_aim = app.NonSandboxActiveActorClipIndex();
        Check(PushKey(SDL_SCANCODE_F, false) && step_one(), "Wave 21 fire release succeeds");

        Check(clip_walk != clip_idle &&
                  clip_crouch != clip_idle && clip_crouch != clip_walk &&
                  clip_aim != clip_idle && clip_aim != clip_walk && clip_aim != clip_crouch,
            "multi-clip .SKA locomotion switches distinctly across idle, walk, crouch, and aim/fire");
    }
    Check(Access::HostMeshSnapshot(app).resident_slots == meshes_before_anim,
        "multi-variant + multi-clip animated re-upload leaks zero GPU mesh slots");

    const std::size_t expected_released_textures =
        Access::LevelTextureCount(app) +
        (Access::HasNonSandboxIsoActorTexture(app) ? 1U : 0U) +
        Access::CountNonSandboxNpcVariantTextures(app);
    const std::size_t tex_before_release = Access::HostGpuSnapshot(app).textures.resident_slots;
    Access::ReleaseDiagnosticScene(app);
    Check(!app.NonSandboxIsoActorLoaded() &&
              app.NonSandboxNpcVariantCount() == 0U &&
              Access::HostMeshSnapshot(app).resident_slots == 0U &&
              Access::HostGpuSnapshot(app).textures.resident_slots +
                      expected_released_textures ==
                  tex_before_release,
        "Wave 21 teardown releases all environment, default actor, and NPC variant meshes and textures cleanly");
}

void TestNonSandboxCookedPackageBootAndHotReload(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path pkg_path = work_dir / "non_sandbox_scene.oocook";
    const auto write_cooked_pkg = [&](const float spawn_x) -> bool {
        omega::asset::SpatialMeshIR floor_mesh{};
        floor_mesh.vertices = {
            {.x = -30.0F, .y = -30.0F, .z = 0.0F},
            {.x = 30.0F, .y = -30.0F, .z = 0.0F},
            {.x = 30.0F, .y = 30.0F, .z = 0.0F},
            {.x = -30.0F, .y = 30.0F, .z = 0.0F},
        };
        floor_mesh.triangles = {
            omega::asset::SpatialTriangleIR{.vertex_indices = {0U, 1U, 2U}},
            omega::asset::SpatialTriangleIR{.vertex_indices = {0U, 2U, 3U}},
        };

        omega::asset::CookedSceneManifestIR manifest{};
        manifest.has_spawn = true;
        manifest.spawn = {.x = spawn_x, .y = 0.0F, .z = 0.0F};
        manifest.covers.push_back(omega::asset::CookedSceneCoverIR{
            .id = "cover_alpha",
            .minimum = {.x = spawn_x - 4.0F, .y = 6.0F, .z = 0.0F},
            .maximum = {.x = spawn_x + 4.0F, .y = 6.5F, .z = 3.0F},
            .height = omega::asset::CookedCoverHeight::Low,
        });
        manifest.patrols.push_back(omega::asset::CookedScenePatrolIR{
            .npc_id = "guard_1",
            .speed = 6.0F,
            .waypoints = {
                {.x = spawn_x, .y = 18.0F, .z = 0.0F},
                {.x = spawn_x + 8.0F, .y = 18.0F, .z = 0.0F},
            },
        });
        manifest.triggers.push_back(omega::asset::CookedSceneTriggerIR{
            .name = "infiltrate",
            .position = {.x = spawn_x, .y = 0.0F, .z = 0.0F},
            .radius = 12.0F,
        });
        manifest.triggers.push_back(omega::asset::CookedSceneTriggerIR{
            .name = "extract",
            .position = {.x = spawn_x, .y = 10.0F, .z = 0.0F},
            .radius = 12.0F,
        });

        omega::asset::MonoPcm16IR cue{};
        cue.sample_rate_hz = 22050U;
        cue.samples.assign(512U, static_cast<std::int16_t>(4000));

        omega::asset::CookedAssetPackage pkg{};
        pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "floor.col",
            .payload = std::move(floor_mesh),
        });
        pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "scene.manifest",
            .payload = std::move(manifest),
        });
        pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "fire.pcm",
            .payload = std::move(cue),
        });
        auto serialized = omega::asset::SerializeCookedPackage(pkg);
        if (!serialized)
            return false;
        return WriteFileBytes(pkg_path, *serialized);
    };

    Check(write_cooked_pkg(-4.0F), "initial non-sandbox .oocook package serializes cleanly");

    // 1. RetailRequired with sandbox_3d=false + cooked package MUST still fail closed.
    {
        auto loaded = omega::runtime::LoadCookedSandboxSceneFromFile(pkg_path);
        auto config = omega::runtime::ParseConfigText("");
        Check(loaded.has_value() && config.has_value(),
            "cooked package loads cleanly for RetailRequired fail-closed check");
        if (loaded && config)
        {
            auto rejected = Access::CreateNonSandboxCooked(std::move(*config), settings,
                omega::runtime::FrontEndPresentationMode::RetailRequired,
                std::move(*loaded), pkg_path);
            Check(!rejected.has_value(),
                "RetailRequired rejects non-sandbox cooked package fail-closed");
        }
    }

    // 2. DeveloperDiagnostics non-sandbox cooked boot + gameplay + checkpoint + F5 hot-reload + corrupt rollback.
    {
        auto loaded = omega::runtime::LoadCookedSandboxSceneFromFile(pkg_path);
        auto config = omega::runtime::ParseConfigText("");
        Check(loaded.has_value() && config.has_value(),
            "cooked package loads cleanly for non-sandbox boot");
        if (!loaded || !config)
            return;

        auto created = Access::CreateNonSandboxCooked(std::move(*config), settings,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            std::move(*loaded), pkg_path);
        Check(created.has_value(), "non-sandbox OmegaApp boots cooked .oocook package cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        const auto near_f = [](const float a, const float b) noexcept {
            return std::fabs(a - b) < 1.0e-3F;
        };
        const auto* session_v1 = Access::NonSandboxTacticalSession(app);
        const auto* world_v1 = Access::NonSandboxMissionWorld(app);
        const auto gpu_v1 = Access::HostGpuSnapshot(app);
        const auto mesh_v1 = Access::HostMeshSnapshot(app);
        Check(!app.sandbox_3d_active() && app.textured_level_scene_active() &&
                  app.non_sandbox_cooked_active() && app.non_sandbox_cooked_reload_count() == 0U &&
                  session_v1 != nullptr && near_f(session_v1->character.position.x, -4.0F) &&
                  world_v1 != nullptr && world_v1->cover_segments().size() >= 1U &&
                  world_v1->npcs().size() == 1U &&
                  Access::NonSandboxMountedAudioClipsLoaded(app) == 1U &&
                  Access::NonSandboxAudioAttached(app),
            "non-sandbox cooked boot adopts textured scene, manifest spawn/cover/patrol, and cooked audio");

        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "non-sandbox cooked scene enters DiagnosticPlay cleanly");

        const auto step_one = [&]() {
            Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
            return app.Run(1).has_value();
        };
        {
            const ScopedWindowFocusLossDisabled focus_guard;
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

            // Capture checkpoint (F6), fire shot (F), restore checkpoint (F7).
            Check(PushKey(SDL_SCANCODE_F6, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F6, false) && step_one(),
                "cooked non-sandbox F6 checkpoint capture steps");
            Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F, false) && step_one(),
                "cooked non-sandbox F fire steps");
            Check(Access::NonSandboxTacticalSession(app) != nullptr &&
                      Access::NonSandboxTacticalSession(app)->shots_fired == 1U,
                "cooked non-sandbox tactical fire advances shots_fired");
            Check(PushKey(SDL_SCANCODE_F7, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F7, false) && step_one(),
                "cooked non-sandbox F7 checkpoint restore steps");
            Check(Access::NonSandboxCheckpointCaptures(app) == 1U &&
                      Access::NonSandboxCheckpointRestores(app) == 1U &&
                      Access::NonSandboxTacticalSession(app) != nullptr &&
                      Access::NonSandboxTacticalSession(app)->shots_fired == 0U,
                "cooked non-sandbox F7 restores pre-shot state cleanly");

            // Update .oocook on disk (spawn_x = 12.0F) and trigger F5 hot-reload.
            Check(write_cooked_pkg(12.0F), "updated .oocook package writes cleanly for F5 reload");
            Check(PushKey(SDL_SCANCODE_F5, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F5, false) && step_one(),
                "cooked non-sandbox F5 hot-reload steps cleanly");
            const auto* session_v2 = Access::NonSandboxTacticalSession(app);
            const auto gpu_v2 = Access::HostGpuSnapshot(app);
            const auto mesh_v2 = Access::HostMeshSnapshot(app);
            Check(app.non_sandbox_cooked_active() &&
                      app.non_sandbox_cooked_reload_count() == 1U &&
                      session_v2 != nullptr && near_f(session_v2->character.position.x, 12.0F) &&
                      Access::NonSandboxAudioAttached(app) &&
                      gpu_v2.textures.resident_slots == gpu_v1.textures.resident_slots &&
                      mesh_v2.resident_slots == mesh_v1.resident_slots,
                "F5 hot-reloads updated non-sandbox .oocook package with new spawn and zero GPU leaks");

            // Overwrite .oocook with corrupt bytes -> reload must fail soft leaving live scene intact.
            Check(WriteFileText(pkg_path, "CORRUPT_OOCOOK_PAYLOAD"),
                "corrupt payload writes cleanly for rollback check");
            const auto failed_reload = app.ReloadCookedNonSandboxPackage();
            Check(!failed_reload.has_value(),
                "ReloadCookedNonSandboxPackage rejects corrupt package fail-closed");
            Check(PushKey(SDL_SCANCODE_F5, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F5, false) && step_one(),
                "F5 on corrupt package fails soft without crashing or aborting loop");
            const auto* session_after_corrupt = Access::NonSandboxTacticalSession(app);
            Check(app.non_sandbox_cooked_active() &&
                      app.non_sandbox_cooked_reload_count() == 1U &&
                      session_after_corrupt != nullptr &&
                      near_f(session_after_corrupt->character.position.x, 12.0F) &&
                      Access::HostGpuSnapshot(app).textures.resident_slots ==
                          gpu_v1.textures.resident_slots &&
                      Access::HostMeshSnapshot(app).resident_slots == mesh_v1.resident_slots,
                "corrupt F5 reload leaves live non-sandbox cooked scene, spawn, and GPU pools untouched");
        }

        Access::ReleaseDiagnosticScene(app);
        Check(!app.non_sandbox_cooked_active() &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "non-sandbox cooked package teardown releases all meshes cleanly");
    }
}

void TestSubtitleQueueAndLazyCaptionStrip()
{
    // Scope 1: audio_cue_captions=false allocates zero caption textures even after events.
    {
        const omega::runtime::RuntimeSettings default_settings{};
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "default caption strip config parses");
        if (config)
        {
            auto created = Access::CreateSandbox(std::move(*config), default_settings,
                omega::runtime::ContentStartupState{});
            Check(created.has_value(), "default sandbox boots for caption strip baseline");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                          .has_value(),
                    "default sandbox enters DiagnosticPlay");
                Access::PushSubtitleCue(app, omega::runtime::SubtitlePriority::Objective,
                    "OBJ", "SHOULD NOT APPEAR", 2000U);
                Access::AdvanceSubtitlesAndRefresh(app, 0U);
                Check(!Access::HasCaptionStripTexture(app) &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              gpu_before.textures.resident_slots,
                    "audio_cue_captions=false allocates zero caption GPU textures");
                Access::ReleaseDiagnosticScene(app);
            }
        }
    }

    // Scope 2: audio_cue_captions=true lazily allocates 448x16 caption texture on demand,
    // enforces priority preemption (Objective > Alert > Action), respects high_contrast +
    // 150% UI scale, and releases the texture immediately upon TTL expiry or teardown.
    {
        omega::runtime::RuntimeSettings a11y_settings{};
        a11y_settings.accessibility = omega::runtime::AccessibilitySettings{
            .ui_scale_percent = 150U,
            .high_contrast_hud = true,
            .audio_cue_captions = true,
        };
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "enabled caption strip config parses");
        if (config)
        {
            auto created = Access::CreateSandbox(std::move(*config), a11y_settings,
                omega::runtime::ContentStartupState{});
            Check(created.has_value(), "accessibility sandbox boots for lazy caption strip test");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                Check(!Access::HasCaptionStripTexture(app),
                    "caption strip stays unallocated at startup until a cue arrives");
                Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                          .has_value(),
                    "accessibility sandbox enters DiagnosticPlay");

                Access::PushSubtitleCue(app, omega::runtime::SubtitlePriority::Action,
                    "SFX", "WEAPON FIRE", 500U);
                Access::AdvanceSubtitlesAndRefresh(app, 0U);
                const auto pixels = Access::CaptionStripPixels(app);
                const auto& overlay_cmds = Access::ActiveOverlayDrawList(app).commands();
                Check(Access::HasCaptionStripTexture(app) &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              gpu_before.textures.resident_slots + 1U &&
                          Access::CaptionStripLastLine(app) == "[SFX] WEAPON FIRE" &&
                          overlay_cmds.size() == 2U &&
                          (overlay_cmds[1U].destination.bottom - overlay_cmds[1U].destination.top) ==
                              5376U &&
                          pixels.size() == 448U * 16U * 4U &&
                          pixels[0U] == std::byte{255U} && pixels[1U] == std::byte{255U} &&
                          pixels[2U] == std::byte{0U} &&
                          pixels[448U * 4U] == std::byte{0U} &&
                          pixels[448U * 4U + 1U] == std::byte{0U} &&
                          pixels[448U * 4U + 2U] == std::byte{0U},
                    "lazy 448x16 caption strip allocates 1 texture, scales 150% (5376U), and uses high-contrast black/yellow");

                // Priority preemption: Objective > Alert > Action.
                Access::PushSubtitleCue(app, omega::runtime::SubtitlePriority::Alert,
                    "ALERT", "HOSTILE ALERTED", 1000U);
                Access::PushSubtitleCue(app, omega::runtime::SubtitlePriority::Objective,
                    "OBJ", "MISSION COMPLETE", 300U);
                Access::AdvanceSubtitlesAndRefresh(app, 0U);
                Check(Access::CaptionStripLastLine(app) == "[OBJ] MISSION COMPLETE",
                    "Objective cue preempts Alert and Action cues on caption strip");

                // Advance 350ms -> Objective expires, Alert takes over.
                Access::AdvanceSubtitlesAndRefresh(app, 350U);
                Check(Access::CaptionStripLastLine(app) == "[ALERT] HOSTILE ALERTED",
                    "after Objective TTL expiry, Alert cue surfaces ahead of Action");

                // Advance 700ms -> all cues expire and caption texture releases immediately.
                Access::AdvanceSubtitlesAndRefresh(app, 700U);
                Check(!Access::HasCaptionStripTexture(app) &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              gpu_before.textures.resident_slots,
                    "expiring all subtitle cues releases the lazy caption texture immediately");

                // Teardown cleans up an active caption texture with zero leaks.
                Access::PushSubtitleCue(app, omega::runtime::SubtitlePriority::Action,
                    "SYSTEM", "CHECKPOINT SAVED", 2000U);
                Access::AdvanceSubtitlesAndRefresh(app, 0U);
                Check(Access::HasCaptionStripTexture(app),
                    "caption strip re-allocates cleanly for subsequent cue");
                Access::ReleaseDiagnosticScene(app);
                Check(!Access::HasCaptionStripTexture(app),
                    "teardown releases active caption strip texture cleanly");
            }
        }
    }
}

void TestWave23PcSaveSlotsMultiPartIsoActorAndBlendPromotion(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // 1. Pure PcSaveSlotsView rasterization (standard vs high-contrast).
    {
        std::array<omega::persistence::PcSaveSlotSummary, omega::persistence::kMaxPcSaveSlots>
            slots{};
        slots[0U].slot_index = 0U;
        slots[0U].occupied = true;
        slots[0U].label = "QUICKSAVE";
        slots[0U].level_code = "MINSK";
        slots[0U].player_health = 85U;
        slots[0U].player_ammo = 42U;
        constexpr std::size_t kBytes =
            static_cast<std::size_t>(omega::app::kSaveSlotsWidth) *
            omega::app::kSaveSlotsHeight * 4U;
        std::vector<std::byte> std_pixels(kBytes, std::byte{0U});
        std::vector<std::byte> hc_pixels(kBytes, std::byte{0U});
        const auto test_glyph = [](const char) noexcept {
            return std::array<std::uint8_t, 7U>{0x1FU, 0x11U, 0x11U, 0x1FU, 0x11U, 0x11U, 0x1FU};
        };
        omega::app::RasterizePcSaveSlotsPanelRgba8(
            omega::app::PcSaveSlotsRenderData{
                .slots = slots,
                .selected_slot = 0U,
                .status_line = "READY",
                .high_contrast = false,
            },
            std_pixels, test_glyph);
        omega::app::RasterizePcSaveSlotsPanelRgba8(
            omega::app::PcSaveSlotsRenderData{
                .slots = slots,
                .selected_slot = 0U,
                .status_line = "READY",
                .high_contrast = true,
            },
            hc_pixels, test_glyph);
        Check(std_pixels != hc_pixels && hc_pixels[0U] == std::byte{0U} &&
                  hc_pixels[3U] == std::byte{245U},
            "PcSaveSlotsView rasterizes distinct standard vs WCAG high-contrast 640x448 frames");
    }

    // 2. Build mounted fixture with:
    //    - Opaque-texture AlphaBlend VUM cell (MUST promote to OpaqueCutout via ResolveEffectiveVumBlendHint)
    //    - Multi-part .SKL with 2 .SKM meshes referencing 2 distinct .TDX textures + real UVs
    const std::filesystem::path root = work_dir / "wave23_save_slots_multipart_root";
    const std::filesystem::path save_dir = work_dir / "wave23_save_slots_db";
    const std::filesystem::path level_dir = root / "GAMEDATA" / "MINSK";
    const std::filesystem::path shared_dir = root / "GAMEDATA" / "SHARED";
    Check(WriteMountedRootHeader(root), "Wave 23 root header writes cleanly");

    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(40.0F, 0.0F);
    const std::vector<std::byte> vum_alpha_on_opaque =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", -6.0F, 0.0F, -6.0F, 6.0F, true, 0x44U, false);
    const std::vector<std::byte> vum_opaque =
        MakeVumMaterialMatchedUsn1WithBlend("M001.TGA", 0.0F, 6.0F, -6.0F, 6.0F, false, 0U, false);

    auto push_u8 = [](std::vector<std::byte>& b, const std::uint8_t v) {
        b.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& b, const std::uint16_t v) {
        push_u8(b, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(b, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    auto make_skm = [&](const std::int16_t z_bias) {
        std::vector<std::byte> chunk;
        auto push_vif = [&](const std::uint8_t cmd, const std::uint8_t num, const std::uint16_t imm) {
            AppendU32(chunk, static_cast<std::uint32_t>(imm) |
                                 (static_cast<std::uint32_t>(num) << 16U) |
                                 (static_cast<std::uint32_t>(cmd) << 24U));
        };
        push_vif(0x6CU, 1U, 117U);
        AppendF32(chunk, 0.0F);
        AppendF32(chunk, 1.0F);
        AppendF32(chunk, -1.0F);
        AppendF32(chunk, 16.0F);
        push_vif(0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
        push_u16(chunk, 0U);
        push_u16(chunk, 4U);
        push_u16(chunk, 140U);
        push_u16(chunk, 0U);
        push_u16(chunk, 4U);
        push_u16(chunk, 4U);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);
        push_vif(0x05U, 0U, 1U);
        push_vif(0x6DU, 8U, 0x4004U);
        const std::array<std::array<std::int16_t, 3U>, 4U> verts{{
            {0, 0, static_cast<std::int16_t>(z_bias)},
            {400, 0, static_cast<std::int16_t>(z_bias)},
            {0, 0, static_cast<std::int16_t>(z_bias + 512)},
            {400, 0, static_cast<std::int16_t>(z_bias + 512)},
        }};
        for (const auto& p : verts)
        {
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 33024U);
            push_u16(chunk, 33280U);
        }
        push_vif(0x05U, 0U, 0U);
        push_vif(0x6EU, 1U, 80U);
        push_u8(chunk, 0x80U);
        push_u8(chunk, 0x81U);
        push_u8(chunk, 0x02U);
        push_u8(chunk, 0x03U);
        push_vif(0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            AppendU32(chunk, 0U);

        std::vector<std::byte> file;
        push_u8(file, 1U);
        push_u8(file, 3U);
        push_u8(file, static_cast<std::uint8_t>(chunk.size() / 16U));
        push_u8(file, 4U);
        while ((file.size() % 16U) != 0U)
            push_u8(file, 0U);
        file.insert(file.end(), chunk.begin(), chunk.end());
        return file;
    };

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
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, i == 0U ? 0.0F : 0.1F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
    }

    // SKL containers require >= 10 records (4 header lines + >= 3 part/texture pairs);
    // pairs 0 & 2 share HERO_TEX_A and pair 1 uses HERO_TEX_B -> 2 distinct texture-grouped GPU parts.
    const std::string skl_text =
        "HERO_BON\r\n"
        "PRESET0\r\n"
        "HERO_BODY\r\n"
        "HUMANOID.SKEL\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX_A\r\n"
        "HERO_HEAD\r\n"
        "HERO_TEX_B\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX_A\r\n";
    std::vector<std::byte> skl_file;
    for (const char ch : skl_text)
        skl_file.push_back(static_cast<std::byte>(ch));

    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : "C001.VUM");
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");
    for (const std::string_view tag : {"SND:", "INL:", "NPC:", "WPN:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }
    AppendText(pop, "PLR:");
    AppendU32(pop, 1U);
    {
        const std::size_t rec_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 7401U);
        AppendU32(pop, 1U);
        AppendU32(pop, 0U);
        AppendText(pop, "PLAYER_START");
        pop.push_back(std::byte{0U});
        while (((pop.size() - rec_start) % 4U) != 0U)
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

    const std::array<HogMember, 2U> c0_members{{
        {.name = "C000.VUM", .payload = vum_alpha_on_opaque},
        {.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c1_members{{
        {.name = "C001.VUM", .payload = vum_opaque},
        {.name = "F001.COL", .payload = col_floor},
    }};
    const std::vector<HogMember> data_members{
        {.name = "C000.HOG", .payload = MakeHog(c0_members, 11U)},
        {.name = "C001.HOG", .payload = MakeHog(c1_members, 11U)},
        {.name = "HERO.SKL", .payload = skl_file},
        {.name = "HERO_BODY.SKM", .payload = make_skm(0)},
        {.name = "HERO_HEAD.SKM", .payload = make_skm(600)},
    };
    const std::vector<HogMember> tex_members{
        {.name = "M000.TDX", .payload = MakeDirect24Tdx8x8(0U)},
        {.name = "M001.TDX", .payload = MakeDirect24Tdx8x8(64U)},
        {.name = "HERO_TEX_A.TDX", .payload = MakeDirect24Tdx8x8(32U)},
        {.name = "HERO_TEX_B.TDX", .payload = MakeDirect24Tdx8x8(144U)},
    };
    const std::vector<HogMember> shared_members{
        {.name = "HUMANOID.SKEL", .payload = skel_file},
    };
    Check(WriteFileBytes(level_dir / "DATA.POP", pop) &&
              WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
              WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
              WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({})) &&
              WriteFileBytes(shared_dir / "COMMON.HOG", MakeHog(shared_members)),
        "Wave 23 synthetic level + multi-part actor fixture writes cleanly");

    const auto make_persisted_app = [&]() -> std::expected<omega::app::OmegaApp, std::string> {
        omega::persistence::SaveDatabaseLimits wide_limits{};
        wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        auto bootstrapped = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);
        if (!bootstrapped)
            return std::unexpected(std::string{"Wave 23 persistence bootstrap failed"});
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto config = omega::runtime::ParseConfigText("");
        if (!started || !config)
            return std::unexpected(std::string{"Wave 23 content/config start failed"});
        return Access::CreateNonSandbox(std::move(*config), settings, std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {},
            std::nullopt, std::nullopt,
            std::make_unique<omega::app::NativePersistence>(std::move(*bootstrapped)));
    };

    // Session 1: verify multi-part actor, opaque AlphaBlend->OpaqueCutout promotion,
    // lazy PcSaveSlotsPanel residency, and F6 disk quicksave to Slot 0.
    {
        auto created = make_persisted_app();
        Check(created.has_value(), "Wave 23 session 1 boots cleanly");
        if (!created)
            return;
        auto app = std::move(*created);
        Check(app.textured_level_scene_active() && Access::HasNonSandboxTacticalRuntime(app),
            "Wave 23 session 1 adopts textured level scene and tactical runtime");
        Check(app.NonSandboxVumBlendedBatchCount() == 0U,
            "opaque 24-bit TDX AlphaBlend VUM batch promotes to depth-writing OpaqueCutout");
        Check(app.NonSandboxIsoActorLoaded() &&
                  app.NonSandboxIsoActorPartCount() == 2U &&
                  app.NonSandboxIsoActorTextureCount() == 2U,
            "multi-part .SKL loads 2 distinct .SKM parts and 2 distinct .TDX textures");
        Check(!app.save_slots_panel_open(),
            "PcSaveSlotsPanel is closed at startup with zero GPU allocation");

        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 23 session 1 enters DiagnosticPlay cleanly");
        const auto& draws = Access::ActiveMeshDrawList(app).commands();
        Check(draws.size() >= 4U &&
                  draws[0U].blend_mode == omega::runtime::RenderMeshBlendMode::OpaqueCutout &&
                  draws[1U].blend_mode == omega::runtime::RenderMeshBlendMode::OpaqueCutout &&
                  draws[2U].texture.valid() && draws[3U].texture.valid() &&
                  draws[2U].texture != draws[3U].texture,
            "draw list promotes opaque AlphaBlend to OpaqueCutout and binds distinct per-part actor textures");
        if (draws.size() >= 3U)
        {
            // At yaw=0 (PLAYER_START identity basis -> aim_forward={0,+1,0}), retail ISO actor
            // local +X/+Y/+Z must align with world +X/+Y/+Z (not 180-deg reversed to -X/-Y).
            // Since draws[0] uses VP*Identity and draws[2] uses VP*M_actor, columns 0, 1, 2 of
            // draws[2].object_to_clip must match +columns 0, 1, 2 of draws[0].object_to_clip.
            const auto& env_m = draws[0U].object_to_clip.row_major;
            const auto& act_m = draws[2U].object_to_clip.row_major;
            float env_col1_norm_sq = 0.0F;
            float max_basis_err = 0.0F;
            for (std::size_t row = 0U; row < 4U; ++row)
            {
                const float e1 = env_m[row * 4U + 1U];
                env_col1_norm_sq += e1 * e1;
                for (std::size_t col = 0U; col < 3U; ++col)
                {
                    max_basis_err = std::max(
                        max_basis_err, std::fabs(act_m[row * 4U + col] - env_m[row * 4U + col]));
                }
            }
            Check(env_col1_norm_sq > 1.0e-6F && max_basis_err < 1.0e-4F,
                "ISO player actor draw transform maps local +Y forward at yaw=0 to world +Y (non-mirrored)");
        }

        const std::size_t tex_before_panel =
            Access::HostGpuSnapshot(app).textures.resident_slots;
        Check(app.OpenSaveSlotsPanel() && app.save_slots_panel_open() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == tex_before_panel + 1U,
            "OpenSaveSlotsPanel lazily allocates 1 RGBA8 texture");
        app.CloseSaveSlotsPanel();
        Check(!app.save_slots_panel_open() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == tex_before_panel,
            "CloseSaveSlotsPanel releases panel texture cleanly with zero leaks");

        // Move player and save via F6 (CaptureNonSandboxCheckpoint -> Disk Slot 0).
        Check(Access::SetNonSandboxAimForward(app, {0.8F, 0.48F, 0.36F}),
            "set a distinct angled look before capturing the mission");
        Access::SetNonSandboxPlayerPosition(app, omega::asset::Float3IR{.x = 9.5F, .y = -4.25F, .z = 4.0F});
        Check(app.CaptureNonSandboxCheckpoint().has_value(),
            "Wave 23 F6 CaptureNonSandboxCheckpoint writes disk Slot 0 QUICKSAVE");

        const std::size_t expected_released_textures =
            Access::LevelTextureCount(app) + app.NonSandboxIsoActorTextureCount();
        const std::size_t tex_before_release =
            Access::HostGpuSnapshot(app).textures.resident_slots;
        Access::ReleaseDiagnosticScene(app);
        Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                  Access::HostGpuSnapshot(app).textures.resident_slots +
                          expected_released_textures ==
                      tex_before_release,
            "Wave 23 session 1 teardown releases all multi-part actor meshes and textures cleanly");
    }

    // Session 2 (fresh OmegaApp on same SaveDatabase): verify cross-restart F7 load
    // from Disk Slot 0 and interactive F8 Save Slots modal (DOWN, ENTER, L, DEL, ESC).
    {
        auto created = make_persisted_app();
        Check(created.has_value(), "Wave 23 session 2 boots cleanly on persisted SaveDatabase");
        if (!created)
            return;
        auto app = std::move(*created);
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 23 session 2 enters DiagnosticPlay cleanly");

        Check(app.RestoreNonSandboxCheckpoint().has_value(),
            "fresh session F7 RestoreNonSandboxCheckpoint falls back to persisted Disk Slot 0");
        const auto* restored_session = Access::NonSandboxTacticalSession(app);
        Check(restored_session != nullptr &&
                  std::fabs(restored_session->character.position.x - 9.5F) < 0.05F &&
                  std::fabs(restored_session->character.position.y + 4.25F) < 0.05F,
            "cross-restart F7 restores persisted player coordinates accurately");
        const std::array<float, 3> saved_aim{0.8F, 0.48F, 0.36F};
        Check(Access::NonSandboxAimForward(app) == saved_aim,
            "a fresh session restores saved yaw and pitch instead of spawn yaw");
        Check(Access::SetNonSandboxAimForward(app, {0, -1, 0}) &&
                  app.RestoreNonSandboxCheckpoint() &&
                  Access::NonSandboxAimForward(app) == saved_aim,
            "the session copy retains the saved view after an intervening turn");

        const auto step_one = [&]() {
            Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
            return app.Run(1).has_value();
        };
        const auto tap = [&](const SDL_Scancode key) {
            return PushKey(key, true) && step_one() && PushKey(key, false) && step_one();
        };
        {
            const ScopedWindowFocusLossDisabled focus_guard;
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

            // F8 opens modal -> DOWN selects Slot 2 (index 1) -> ENTER saves Slot 2.
            Check(tap(SDL_SCANCODE_F8) && app.save_slots_panel_open(),
                "F8 opens PcSaveSlotsPanel in non-sandbox textured play");
            Check(tap(SDL_SCANCODE_DOWN) && tap(SDL_SCANCODE_RETURN),
                "DOWN + ENTER saves current tactical state to PC Save Slot 2");
            if (auto* db_check = Access::PersistenceDatabase(app))
            {
                const omega::persistence::PcSaveSlotStore store(*db_check);
                const auto saved_slot2 = store.ReadSlot(1U);
                Check(saved_slot2.has_value() && saved_slot2->has_value() &&
                          (*saved_slot2)->summary.occupied,
                    "DOWN + ENTER persists occupied PC Save Slot 2 record in SaveDatabase");
            }

            // Close, move player elsewhere, reopen, load Slot 2 via L, verify restore.
            Check(tap(SDL_SCANCODE_ESCAPE) && !app.save_slots_panel_open() &&
                      app.textured_level_scene_active(),
                "ESC closes PcSaveSlotsPanel while preserving DiagnosticPlay");
            Access::SetNonSandboxPlayerPosition(
                app, omega::asset::Float3IR{.x = -12.0F, .y = 11.0F, .z = 4.0F});
            Check(tap(SDL_SCANCODE_F8) && app.save_slots_panel_open() &&
                      tap(SDL_SCANCODE_DOWN) && tap(SDL_SCANCODE_L),
                "reopening F8 + DOWN + L loads PC Save Slot 2");
            const auto* slot2_session = Access::NonSandboxTacticalSession(app);
            Check(slot2_session != nullptr &&
                      std::fabs(slot2_session->character.position.x - 9.5F) < 0.05F &&
                      std::fabs(slot2_session->character.position.y + 4.25F) < 0.05F,
                "loading PC Save Slot 2 restores saved player coordinates");

            // DELETE clears Slot 2; verify cleared in SaveDatabase; F8 closes cleanly.
            Check(tap(SDL_SCANCODE_DELETE), "DELETE clears selected PC Save Slot 2");
            auto* db = Access::PersistenceDatabase(app);
            Check(db != nullptr, "Wave 23 session 2 exposes live SaveDatabase");
            if (db != nullptr)
            {
                const omega::persistence::PcSaveSlotStore store(*db);
                const auto read_slot2 = store.ReadSlot(1U);
                Check(read_slot2.has_value() && !read_slot2->has_value(),
                    "DELETE permanently erases PC Save Slot 2 from SaveDatabase");
            }
            Check(tap(SDL_SCANCODE_F8) && !app.save_slots_panel_open(),
                "F8 toggles PcSaveSlotsPanel closed cleanly");
        }
        Access::ReleaseDiagnosticScene(app);
        Check(!app.save_slots_panel_open() &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "Wave 23 session 2 tears down cleanly with zero leaked GPU resources");
    }
}

void TestWave25GraphicsPresetSwitchLivePage4AndActorShadows(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    using omega::app::AdjustPcControlsPage4Setting;
    using omega::app::PcControlRegion;
    using omega::app::PcControlsHitAt;
    using omega::app::ResetPcControlsPage4Setting;

    // 1. Pure Page 4/4 hit-testing, adjust/reset logic, and standard + WCAG high-contrast render.
    Check(PcControlsHitAt(40.0, 110.0, false, 3U).region == PcControlRegion::Row &&
              PcControlsHitAt(40.0, 110.0, false, 3U).action == 0U &&
              PcControlsHitAt(420.0, 112.0, false, 3U).region == PcControlRegion::Binding &&
              PcControlsHitAt(420.0, 112.0, false, 3U).action == 0U &&
              PcControlsHitAt(40.0, 315.0, false, 3U).region == PcControlRegion::Row &&
              PcControlsHitAt(40.0, 315.0, false, 3U).action == 6U &&
              PcControlsHitAt(40.0, 350.0, false, 3U).region == PcControlRegion::Row &&
              PcControlsHitAt(40.0, 350.0, false, 3U).action == 7U &&
              PcControlsHitAt(40.0, 366.0, false, 3U).region == PcControlRegion::None,
        "Page 4 hit-testing covers all 8 full-width graphics rows and value keycaps");

    auto gfx = omega::runtime::GraphicsSettings::MakeRetailPs2();
    gfx.pc_adapted_text = false;
    gfx.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
    Check(AdjustPcControlsPage4Setting(0U, gfx) &&
              gfx.preset == omega::runtime::RenderingPreset::EnhancedPc &&
              gfx.internal_scale_percent == 200U && gfx.enhanced_lighting &&
              gfx.actor_contact_shadows && gfx.anisotropic_filtering &&
              gfx.filmic_tonemap && !gfx.pc_adapted_text &&
              gfx.ui_style == omega::runtime::UiThemeStyle::VanillaDisc,
        "Page 4 row 0 toggles PS2 Classic -> Enhanced PC while preserving pc_adapted_text and ui_style");
    Check(AdjustPcControlsPage4Setting(1U, gfx) && gfx.internal_scale_percent == 100U &&
              AdjustPcControlsPage4Setting(2U, gfx) && !gfx.enhanced_lighting &&
              AdjustPcControlsPage4Setting(3U, gfx) && !gfx.actor_contact_shadows &&
              AdjustPcControlsPage4Setting(4U, gfx) && !gfx.anisotropic_filtering &&
              AdjustPcControlsPage4Setting(5U, gfx) && !gfx.filmic_tonemap &&
              AdjustPcControlsPage4Setting(6U, gfx) && gfx.pc_adapted_text &&
              AdjustPcControlsPage4Setting(7U, gfx) &&
              gfx.ui_style == omega::runtime::UiThemeStyle::CustomIpca &&
              AdjustPcControlsPage4Setting(7U, gfx) &&
              gfx.ui_style == omega::runtime::UiThemeStyle::VanillaDisc &&
              !AdjustPcControlsPage4Setting(8U, gfx) &&
              !ResetPcControlsPage4Setting(8U, gfx),
        "Page 4 rows 1..7 toggle individual graphics flags and reject index 8");
    for (std::size_t i = 0U; i < 8U; ++i)
        Check(ResetPcControlsPage4Setting(i, gfx), "Page 4 single-row reset succeeds");
    Check(gfx == omega::runtime::GraphicsSettings::MakeRetailPs2(),
        "ResetPcControlsPage4Setting restores exact PS2 Classic defaults");

    constexpr std::size_t kBytes = 640U * 448U * 4U;
    const auto glyph = [](const char ch) noexcept {
        return ch == ' ' ? std::array<std::uint8_t, 7U>{}
                         : std::array<std::uint8_t, 7U>{31U, 17U, 17U, 17U, 17U, 17U, 31U};
    };
    const auto profile = omega::runtime::DefaultInputBindingProfile();
    const omega::runtime::AccessibilitySettings a11y{};
    const auto enhanced_gfx = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    std::vector<std::byte> page3(kBytes, std::byte{0U});
    std::vector<std::byte> page4(kBytes, std::byte{0U});
    std::vector<std::byte> page4_hc(kBytes, std::byte{0U});
    omega::app::RasterizePcControls(page3, profile, 0U, false, false, "READY", glyph,
        false, false, {}, false, 2U, false, &a11y, &gfx);
    omega::app::RasterizePcControls(page4, profile, 0U, false, false, "READY", glyph,
        false, false, {}, false, 3U, false, &a11y, &enhanced_gfx);
    omega::app::RasterizePcControls(page4_hc, profile, 0U, false, false, "READY", glyph,
        false, false, {}, false, 3U, true, &a11y, &enhanced_gfx);
    Check(page4 != page3 && page4_hc != page4 &&
              page4_hc[0U] == std::byte{0U} && page4_hc[1U] == std::byte{0U} &&
              page4_hc[2U] == std::byte{0U} && page4_hc[3U] == std::byte{255U} &&
              ContainsRgbaPixel(page4_hc, 255U, 255U, 255U, 255U) &&
              ContainsRgbaPixel(page4_hc, 255U, 255U, 0U, 255U),
        "Page 4 rasterizes distinctly from Page 3 in both standard and WCAG high-contrast palettes");

    // 2. Live sandbox: F2 -> Page 4/4 -> preset toggle -> F8 Save -> cfg persistence -> INS instant toggle.
    const std::filesystem::path input_path = work_dir / "wave25_input_bindings.cfg";
    const std::filesystem::path cfg_path = work_dir / "wave25_openomega.cfg";
    Check(WriteFileText(cfg_path, "log.minimum_severity=warning\n"),
        "Wave 25 seed openomega.cfg writes cleanly");

    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "Wave 25 sandbox config parses");
    if (!config)
        return;

    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, input_path);
    Check(created.has_value(), "Wave 25 sandbox app boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Access::SetResolvedRuntimeConfigPath(app, cfg_path);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 25 sandbox enters DiagnosticPlay");

    const auto count_alpha_draws = [&]() noexcept -> std::size_t {
        std::size_t count = 0U;
        for (const auto& cmd : Access::ActiveMeshDrawList(app).commands())
        {
            if (cmd.blend_mode == omega::runtime::RenderMeshBlendMode::AlphaBlend)
                ++count;
        }
        return count;
    };

    const std::size_t baseline_meshes = Access::HostMeshSnapshot(app).resident_slots;
    const std::size_t baseline_textures = Access::HostGpuSnapshot(app).textures.resident_slots;
    const auto atm_classic = app.ActiveRenderAtmosphere();
    Check(app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeRetailPs2() &&
              atm_classic.enhanced_lighting_strength == 0.0F &&
              atm_classic.filmic_tonemap_strength == 0.0F &&
              atm_classic.internal_render_scale_percent == 100U &&
              !atm_classic.anisotropic_filtering &&
              count_alpha_draws() == 0U,
        "PS2 Classic startup defaults emit zero contact shadows and zero enhanced atmosphere overrides");

    const auto tap = [&](const SDL_Scancode key) {
        Check(PushKey(key, true) && PushKey(key, false), "Wave 25 key tap queues");
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
        Check(app.Run(1).has_value(), "Wave 25 frame advances cleanly");
    };

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // Open F2 and cycle 3x via ']' to Page 4/4 (index 3).
        tap(SDL_SCANCODE_F2);
        tap(SDL_SCANCODE_RIGHTBRACKET);
        tap(SDL_SCANCODE_RIGHTBRACKET);
        tap(SDL_SCANCODE_RIGHTBRACKET);
        Check(Access::PcControlsOpen(app) && Access::PcControlsPage(app) == 3U,
            "F2 + 3x RightBracket lands on Page 4/4 Graphics");

        // Row 0 (GRAPHICS PRESET): Return toggles draft to Enhanced PC without mutating live yet.
        tap(SDL_SCANCODE_RETURN);
        Check(app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeRetailPs2(),
            "Page 4 draft edit does not mutate live graphics settings before F8 Save");

        // F8 Save persists atomically to openomega.cfg and applies Enhanced PC + contact shadows live.
        tap(SDL_SCANCODE_F8);
        const auto atm_enhanced = app.ActiveRenderAtmosphere();
        const bool cam_pos_finite = std::isfinite(atm_enhanced.camera_world_position.x) &&
            std::isfinite(atm_enhanced.camera_world_position.y) &&
            std::isfinite(atm_enhanced.camera_world_position.z);
        Check(app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeEnhancedPc() &&
                  atm_enhanced.enhanced_lighting_strength == 1.0F &&
                  atm_enhanced.filmic_tonemap_strength == 1.0F &&
                  atm_enhanced.internal_render_scale_percent == 200U &&
                  atm_enhanced.anisotropic_filtering &&
                  cam_pos_finite &&
                  Access::HostMeshSnapshot(app).resident_slots == baseline_meshes + 1U &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == baseline_textures + 2U &&
                  Access::ActiveMeshDrawList(app).commands().empty(),
            "Page 4 F8 Save applies Enhanced PC atmosphere and lazy shadow mesh+texture while F2 modal stays open");

        // Verify persisted openomega.cfg reloads cleanly while preserving unrelated keys.
        omega::runtime::LaunchOptions reload_opts{};
        reload_opts.config_path = cfg_path;
        auto reloaded_cfg = omega::runtime::LoadRuntimeConfig(reload_opts);
        auto reloaded_settings = reloaded_cfg
            ? omega::runtime::ResolveRuntimeSettings(*reloaded_cfg)
            : std::unexpected(std::string{"config load failed"});
        Check(reloaded_settings.has_value() &&
                  reloaded_settings->graphics == omega::runtime::GraphicsSettings::MakeEnhancedPc() &&
                  reloaded_settings->minimum_log_severity == omega::runtime::LogSeverity::Warning,
            "Page 4 F8 Save persists GraphicsSettings atomically while preserving unrelated config keys");

        // ESC closes F2 panel (releasing panel texture; 3D draw list resumes with AlphaBlend contact shadows).
        tap(SDL_SCANCODE_ESCAPE);
        Check(!Access::PcControlsOpen(app) && app.sandbox_3d_active() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == baseline_textures + 1U &&
                  count_alpha_draws() >= 1U,
            "ESC closes Page 4 while keeping live Enhanced PC contact shadow texture and AlphaBlend draws");

        // INSERT in live gameplay toggles Enhanced PC -> PS2 Classic immediately (F12 stays screenshot).
        Check(PushKey(SDL_SCANCODE_INSERT, true), "Wave 25 INSERT press queues");
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        Check(app.Run(1).has_value(), "Wave 25 INSERT press step succeeds");
        Check(PushKey(SDL_SCANCODE_INSERT, false), "Wave 25 INSERT release queues");
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        Check(app.Run(1).has_value(), "Wave 25 INSERT release step succeeds");
        const auto atm_back_classic = app.ActiveRenderAtmosphere();
        Check(app.sandbox_3d_active() &&
                  app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeRetailPs2() &&
                  atm_back_classic.enhanced_lighting_strength == 0.0F &&
                  atm_back_classic.filmic_tonemap_strength == 0.0F &&
                  atm_back_classic.internal_render_scale_percent == 100U &&
                  !atm_back_classic.anisotropic_filtering &&
                  count_alpha_draws() == 0U &&
                  Access::HostMeshSnapshot(app).resident_slots == baseline_meshes &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == baseline_textures,
            "INSERT instant toggle reverts to PS2 Classic and frees lazy contact shadow GPU resources");

        // Second INSERT toggles back to Enhanced PC live without leaving gameplay.
        Check(PushKey(SDL_SCANCODE_INSERT, true), "Wave 25 second INSERT press queues");
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        Check(app.Run(1).has_value(), "Wave 25 second INSERT press step succeeds");
        Check(PushKey(SDL_SCANCODE_INSERT, false), "Wave 25 second INSERT release queues");
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        Check(app.Run(1).has_value(), "Wave 25 second INSERT release step succeeds");
        Check(app.sandbox_3d_active() &&
                  app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeEnhancedPc() &&
                  count_alpha_draws() >= 1U &&
                  Access::HostMeshSnapshot(app).resident_slots == baseline_meshes + 1U &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == baseline_textures + 1U,
            "second INSERT toggles back to Enhanced PC with live contact shadows re-created");
    }

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 25 teardown releases all sandbox and contact shadow meshes with zero leaks");
}

void TestWave26CrossLevelPcSaveResumeAndAgentVariant(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // 1. PcSaveSlotsViewData renders AGENT STYLE badge cleanly in standard & WCAG high-contrast modes.
    {
        constexpr std::size_t kBytes =
            static_cast<std::size_t>(omega::app::kSaveSlotsWidth) *
            omega::app::kSaveSlotsHeight * 4U;
        const auto glyph = [](const char ch) noexcept -> std::array<std::uint8_t, 7U> {
            if (ch == ' ')
                return {};
            const auto mask = static_cast<std::uint8_t>(
                1U + (static_cast<unsigned char>(ch) % 30U));
            return {31U, mask, 17U, mask, 17U, mask, 31U};
        };
        std::array<omega::persistence::PcSaveSlotSummary, omega::persistence::kMaxPcSaveSlots> slots{};
        std::vector<std::byte> img_v0(kBytes, std::byte{0U});
        std::vector<std::byte> img_v2(kBytes, std::byte{0U});
        std::vector<std::byte> img_hc(kBytes, std::byte{0U});
        omega::app::PcSaveSlotsViewData data{
            .slots = slots,
            .selected_slot = 2U,
            .status_line = "AGENT STYLE #1",
            .high_contrast = false,
            .active_agent_variant_index = 0U,
        };
        omega::app::RasterizePcSaveSlotsPanelRgba8(data, img_v0, glyph);
        data.active_agent_variant_index = 2U;
        data.status_line = "AGENT STYLE #3";
        omega::app::RasterizePcSaveSlotsPanelRgba8(data, img_v2, glyph);
        data.high_contrast = true;
        omega::app::RasterizePcSaveSlotsPanelRgba8(data, img_hc, glyph);
        Check(img_v0 != img_v2 && img_hc != img_v2 &&
                  img_hc[0U] == std::byte{0U} && img_hc[1U] == std::byte{0U} &&
                  img_hc[2U] == std::byte{0U} &&
                  ContainsRgbaPixel(img_hc, 255U, 255U, 255U, 255U) &&
                  ContainsRgbaPixel(img_hc, 255U, 255U, 0U, 255U),
            "PcSaveSlotsViewData renders AGENT STYLE badge distinctly in standard and WCAG high-contrast modes");
    }

    // 2. Mounted two-level (MINSK + ITALY) + shared ISO actor bundle fixture.
    const std::filesystem::path root = work_dir / "wave26_cross_level_save_root";
    const std::filesystem::path save_dir = work_dir / "wave26_cross_level_save_db";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", 2U, true, false) &&
              WriteMountedLevel(root, "ITALY", 3U, true, false),
        "Wave 26 two-level mounted fixture (MINSK + ITALY) writes cleanly");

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
    const std::array<std::array<std::int16_t, 3>, 4> pts{{
        {0, 0, 0},
        {256, 0, 0},
        {0, 0, 512},
        {256, 0, 512},
    }};
    for (const auto& p : pts)
    {
        push_u16(skm_chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
        push_u16(skm_chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
        push_u16(skm_chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
        push_u16(skm_chunk, 32768U);
        push_u16(skm_chunk, 32768U);
        push_u16(skm_chunk, 32768U);
        push_u16(skm_chunk, 32768U);
        push_u16(skm_chunk, 33024U);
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
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, i == 0U ? 0.0F : 0.1F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
    }

    const std::string skl_text =
        "HERO_BON\r\n"
        "PRESET0\r\n"
        "HERO_BODY\r\n"
        "HUMANOID.SKEL\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX_A\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX_A\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX_A\r\n";
    std::vector<std::byte> skl_file;
    for (const char ch : skl_text)
        skl_file.push_back(static_cast<std::byte>(ch));

    const std::vector<HogMember> shared_members{
        {.name = "HUMANOID.SKEL", .payload = skel_file},
        {.name = "HERO.SKL", .payload = skl_file},
        {.name = "HERO_BODY.SKM", .payload = skm_file},
        {.name = "HERO_TEX_A.TDX", .payload = MakeDirect24Tdx8x8(48U)},
    };
    Check(WriteFileBytes(root / "GAMEDATA" / "SHARED" / "COMMON.HOG", MakeHog(shared_members)),
        "Wave 26 shared ISO actor COMMON.HOG writes cleanly");

    omega::persistence::SaveDatabaseLimits wide_limits{};
    wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
    auto bootstrapped = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);
    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(bootstrapped.has_value() && started.has_value() && config.has_value(),
        "Wave 26 content and persistence start cleanly");
    if (!bootstrapped || !started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(*started),
        false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {},
        std::nullopt, std::nullopt,
        std::make_unique<omega::app::NativePersistence>(std::move(*bootstrapped)));
    Check(created.has_value(), "Wave 26 non-sandbox app boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value() &&
              Access::NonSandboxActiveLevelCode(app) == "MINSK" &&
              app.NonSandboxIsoActorLoaded() && app.active_agent_variant_index() == 0U,
        "Wave 26 starts on MINSK with ISO actor loaded at variant 0");

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap = [&](const SDL_Scancode key) {
        return PushKey(key, true) && step_one() && PushKey(key, false) && step_one();
    };

    // Move player on MINSK, cycle agent style twice via F8 Save Slots RIGHT input -> variant 2,
    // and persist to Slot 3 (index 2).
    Access::SetNonSandboxPlayerPosition(app, omega::asset::Float3IR{.x = 7.25F, .y = -3.5F, .z = 4.0F});
    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        Check(tap(SDL_SCANCODE_F8) && app.save_slots_panel_open(),
            "Wave 26 F8 opens PcSaveSlotsPanel");
        Check(tap(SDL_SCANCODE_RIGHT) && tap(SDL_SCANCODE_RIGHT) &&
                  app.active_agent_variant_index() == 2U,
            "RIGHT x2 in PcSaveSlotsPanel cycles live ISO agent variant to 2");
        Check(tap(SDL_SCANCODE_ESCAPE) && !app.save_slots_panel_open(),
            "ESC closes PcSaveSlotsPanel after variant cycling");
    }

    Check(app.SaveToPcSlot(2U, "MINSK_RUN").has_value(),
        "SaveToPcSlot writes Slot 3 on MINSK with agent_variant_index=2");
    if (auto* db = Access::PersistenceDatabase(app))
    {
        const omega::persistence::PcSaveSlotStore store(*db);
        const auto saved = store.ReadSlot(2U);
        Check(saved.has_value() && saved->has_value() &&
                  (*saved)->summary.level_code == "MINSK" &&
                  (*saved)->summary.agent_variant_index == 2U,
            "PcSaveSlotStore persists MINSK level_code and agent_variant_index=2 in Slot 3");
    }

    // Reset live variant back to 0 and deploy ITALY (leaving MINSK behind).
    Check(app.ApplyPlayerAgentVariantLive(0U) && app.active_agent_variant_index() == 0U,
        "ApplyPlayerAgentVariantLive resets variant back to 0");
    app.SelectPreviousBriefingScene();
    const auto deployed_italy = app.DeploySelectedBriefingLevel();
    Check(deployed_italy.has_value() && *deployed_italy == "ITALY" &&
              Access::NonSandboxActiveLevelCode(app) == "ITALY",
        "DeploySelectedBriefingLevel switches MINSK -> ITALY before cross-level load");

    // Load Slot 3 while on ITALY -> must auto-switch back to MINSK, restore variant=2 & coords!
    const auto loaded_cross = app.LoadFromPcSlot(2U);
    const auto* restored_session = Access::NonSandboxTacticalSession(app);
    Check(loaded_cross.has_value() &&
              Access::NonSandboxActiveLevelCode(app) == "MINSK" &&
              app.active_agent_variant_index() == 2U &&
              app.NonSandboxIsoActorLoaded() &&
              restored_session != nullptr &&
              std::fabs(restored_session->character.position.x - 7.25F) < 0.05F &&
              std::fabs(restored_session->character.position.y + 3.5F) < 0.05F,
        "LoadFromPcSlot auto-switches ITALY -> MINSK and restores agent_variant_index=2 and saved coordinates");

    // A valid record envelope with a malformed checkpoint must not replace the live actor.
    if (auto* db = Access::PersistenceDatabase(app))
    {
        omega::persistence::PcSaveSlotStore store(*db);
        omega::persistence::PcSaveSlotRecord bad{};
        bad.summary.occupied = true;
        bad.summary.label = "BAD SNAPSHOT";
        bad.summary.level_code = "MINSK";
        bad.summary.agent_variant_index = 0U;
        bad.checkpoint_blob = {std::byte{1U}};
        bad.summary.checkpoint_blob_bytes = 1U;
        Check(store.WriteSlot(3U, bad).has_value(), "seed malformed same-level checkpoint");
        const auto before = Access::HostGpuSnapshot(app);
        Check(!app.LoadFromPcSlot(3U) && app.active_agent_variant_index() == 2U &&
                  Access::HostGpuSnapshot(app) == before,
            "rejected same-level checkpoint preserves appearance and GPU state");
    }

    // Unknown level_code in a save slot must fail closed without altering active level.
    if (auto* db = Access::PersistenceDatabase(app))
    {
        omega::persistence::PcSaveSlotStore store(*db);
        omega::persistence::PcSaveSlotRecord bad_rec{};
        bad_rec.summary.slot_index = 4U;
        bad_rec.summary.occupied = true;
        bad_rec.summary.label = "UNKNOWN";
        bad_rec.summary.level_code = "NO_SUCH_LVL";
        bad_rec.checkpoint_blob = {std::byte{1U}};
        bad_rec.summary.checkpoint_blob_bytes = 1U;
        Check(store.WriteSlot(4U, bad_rec).has_value(),
            "seed unknown-level slot 5 for fail-closed check");
    }
    Check(!app.LoadFromPcSlot(4U).has_value() &&
              Access::NonSandboxActiveLevelCode(app) == "MINSK",
        "LoadFromPcSlot fails closed on unavailable level_code while preserving active level");

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 26 teardown releases all multi-level and variant actor GPU meshes with zero leaks");
}

void TestWave27WeaponsFlashlightPickupsHudDebriefAndFrontEndTurntable(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave27_full_stack_root";
    const std::filesystem::path level_dir = root / "GAMEDATA" / "MINSK";
    const std::filesystem::path shared_dir = root / "GAMEDATA" / "SHARED";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "ITALY", 2U, true, false),
        "Wave 27 root header + ITALY target level write cleanly");

    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(40.0F, 0.0F);
    const std::vector<std::byte> vum0 =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", -6.0F, -2.0F, -4.0F, 0.0F, false, 0U);
    const std::vector<std::byte> vum1 =
        MakeVumMaterialMatchedUsn1WithBlend("M001.TGA", 2.0F, 6.0F, -4.0F, 0.0F, false, 0U);

    auto push_u8 = [](std::vector<std::byte>& b, const std::uint8_t v) {
        b.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& b, const std::uint16_t v) {
        push_u8(b, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(b, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    auto make_skm_with_verts = [&](const std::size_t quad_count, const std::int16_t extent) {
        std::vector<std::byte> chunk;
        auto push_vif = [&](const std::uint8_t cmd, const std::uint8_t num, const std::uint16_t imm) {
            AppendU32(chunk, static_cast<std::uint32_t>(imm) |
                                 (static_cast<std::uint32_t>(num) << 16U) |
                                 (static_cast<std::uint32_t>(cmd) << 24U));
        };
        const std::uint16_t vcount = static_cast<std::uint16_t>(quad_count * 4U);
        push_vif(0x6CU, 1U, 117U);
        AppendF32(chunk, 0.0F);
        AppendF32(chunk, 1.0F);
        AppendF32(chunk, -1.0F);
        AppendF32(chunk, 16.0F);
        push_vif(0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
        push_u16(chunk, 0U);
        push_u16(chunk, vcount);
        push_u16(chunk, 140U);
        push_u16(chunk, 0U);
        push_u16(chunk, vcount);
        push_u16(chunk, vcount);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);
        push_vif(0x05U, 0U, 1U);
        push_vif(0x6DU, static_cast<std::uint8_t>(vcount * 2U), 0x4004U);
        for (std::size_t q = 0U; q < quad_count; ++q)
        {
            const std::int16_t yo = static_cast<std::int16_t>(q * 64);
            const std::array<std::array<std::int16_t, 3>, 4> pts{{
                {0, yo, 0},
                {extent, yo, 0},
                {0, yo, extent},
                {extent, yo, extent},
            }};
            for (const auto& p : pts)
            {
                push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
                push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
                push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
                push_u16(chunk, 32768U);
                push_u16(chunk, 32768U);
                push_u16(chunk, 32768U);
                push_u16(chunk, 32768U);
                push_u16(chunk, 33024U);
            }
        }
        push_vif(0x05U, 0U, 0U);
        push_vif(0x6EU, static_cast<std::uint8_t>(quad_count), 80U);
        for (std::size_t q = 0U; q < quad_count; ++q)
        {
            const std::uint8_t base = static_cast<std::uint8_t>(q * 4U);
            push_u8(chunk, static_cast<std::uint8_t>(0x80U | (base + 0U)));
            push_u8(chunk, static_cast<std::uint8_t>(0x80U | (base + 1U)));
            push_u8(chunk, static_cast<std::uint8_t>(base + 2U));
            push_u8(chunk, static_cast<std::uint8_t>(base + 3U));
        }
        push_vif(0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            AppendU32(chunk, 0U);
        std::vector<std::byte> file;
        push_u8(file, 1U);
        push_u8(file, 3U);
        push_u8(file, static_cast<std::uint8_t>(chunk.size() / 16U));
        push_u8(file, static_cast<std::uint8_t>(vcount));
        while ((file.size() % 16U) != 0U)
            push_u8(file, 0U);
        file.insert(file.end(), chunk.begin(), chunk.end());
        return file;
    };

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

    const std::string skl_text =
        "HERO_BON\r\n"
        "PRESET0\r\n"
        "HERO_BODY\r\n"
        "HUMANOID.SKEL\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX_A\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX_A\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX_A\r\n";
    std::vector<std::byte> skl_file;
    for (const char ch : skl_text)
        skl_file.push_back(static_cast<std::byte>(ch));

    // Sector-padded (2048 B) CRLF .SUB timed subtitle script with 2 cues.
    const std::string sub_text =
        "# Wave 27 synthetic subtitle script\r\n"
        "\r\n"
        "0:00:01 0:03:00 COMM BRIEF\r\n"
        "Move to target zone\r\n"
        "\r\n"
        "0:00:04 0:04:00 AGENT OK\r\n"
        "Proceeding to objective\r\n";
    std::vector<std::byte> sub_file(2048U, std::byte{0U});
    for (std::size_t i = 0U; i < sub_text.size(); ++i)
        sub_file[i] = static_cast<std::byte>(static_cast<unsigned char>(sub_text[i]));

    // Build MINSK DATA.POP with 2 TER cells, 1 PLR, 1 PNT light, and 2 INV pickups.
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : "C001.VUM");
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");
    for (const std::string_view tag : {"SND:", "INL:", "NPC:", "WPN:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }
    AppendText(pop, "PLR:");
    AppendU32(pop, 1U);
    {
        const std::size_t rec_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 7401U);
        AppendU32(pop, 1U);
        AppendU32(pop, 0U);
        AppendText(pop, "PLAYER_START");
        pop.push_back(std::byte{0U});
        while (((pop.size() - rec_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        constexpr std::array<float, 9U> kId3{
            1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        for (const float v : kId3)
            AppendF32(pop, v);
    }
    AppendText(pop, "SKY:");
    AppendU32(pop, 0U);
    AppendText(pop, "PNT:");
    AppendU32(pop, 1U);
    {
        std::vector<std::byte> pnt(88U, std::byte{0U});
        WriteU32(pnt, 0U, 101U);
        WriteF32(pnt, 8U, 0.0F);
        WriteF32(pnt, 12U, 10.0F);
        WriteF32(pnt, 16U, 4.0F);
        WriteF32(pnt, 24U, 0.4F);
        WriteF32(pnt, 28U, 0.6F);
        WriteF32(pnt, 32U, 0.9F);
        WriteF32(pnt, 44U, 2.0F);
        WriteF32(pnt, 48U, 20.0F);
        pop.insert(pop.end(), pnt.begin(), pnt.end());
    }
    for (const std::string_view tag : {"DIR:", "ENV:", "NOD:", "CAM:", "NIS:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }
    AppendText(pop, "INV:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        std::vector<std::byte> inv(84U, std::byte{0U});
        WriteU32(inv, 0U, 900U + i);
        WriteF32(inv, 8U, i == 0U ? 3.0F : 18.0F);
        WriteF32(inv, 12U, 0.0F);
        WriteF32(inv, 16U, 0.0F);
        WriteU32(inv, 24U, i);
        WriteU32(inv, 28U, 1U);
        pop.insert(pop.end(), inv.begin(), inv.end());
    }
    AppendText(pop, "BUG:");
    AppendU32(pop, 0U);

    const std::array<HogMember, 2U> c0_members{{
        {.name = "C000.VUM", .payload = vum0},
        {.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c1_members{{
        {.name = "C001.VUM", .payload = vum1},
        {.name = "F001.COL", .payload = col_floor},
    }};
    const std::vector<HogMember> data_members{
        {.name = "C000.HOG", .payload = MakeHog(c0_members, 11U)},
        {.name = "C001.HOG", .payload = MakeHog(c1_members, 11U)},
        {.name = "HERO.SKL", .payload = skl_file},
        {.name = "HERO_BODY.SKM", .payload = make_skm_with_verts(1U, 256)},
        {.name = "RIFLE.SKM", .payload = MakeWeaponStripSkm(1.10F, 0.12F, 0.18F)},
        {.name = "PISTOL.SKM", .payload = MakeWeaponStripSkm(0.65F, 0.09F, 0.15F)},
        {.name = "MINSK.SUB", .payload = sub_file},
    };
    const std::vector<HogMember> tex_members{
        {.name = "M000.TDX", .payload = MakeDirect24Tdx8x8(0U)},
        {.name = "M001.TDX", .payload = MakeDirect24Tdx8x8(64U)},
        {.name = "HERO_TEX_A.TDX", .payload = MakeDirect24Tdx8x8(32U)},
        {.name = "RIFLE.TDX", .payload = MakeDirect24Tdx8x8(120U)},
    };
    const std::vector<HogMember> shared_members{
        {.name = "HUMANOID.SKEL", .payload = skel_file},
    };
    Check(WriteFileBytes(level_dir / "DATA.POP", pop) &&
              WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
              WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
              WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({})) &&
              WriteFileBytes(shared_dir / "COMMON.HOG", MakeHog(shared_members)),
        "Wave 27 MINSK level + weapon .SKMs + .SUB + INV pickups fixture writes cleanly");

    omega::runtime::RuntimeSettings w27_settings = settings;
    w27_settings.accessibility.audio_cue_captions = true;
    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(started.has_value() && config.has_value(), "Wave 27 content starts cleanly");
    if (!started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), w27_settings, std::move(*started));
    Check(created.has_value(), "Wave 27 non-sandbox app boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 27 enters DiagnosticPlay cleanly");

    // (a) Verify 2 standalone ISO weapons + 2 .SUB cues + 2 INV pickups loaded and drawn.
    const std::size_t initial_draws = Access::ActiveMeshDrawList(app).commands().size();
    Check(app.LoadedPlayerWeaponCount() == 2U &&
              app.LoadedLevelSubtitleCount() == 2U &&
              app.NonSandboxPickupCount() == 2U &&
              initial_draws >= 6U,
        "Wave 27 loads 2 ISO weapon meshes, 2 .SUB cues, and renders player weapon + 2 INV pickups");

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w27_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap = [&](const SDL_Scancode key) {
        return PushKey(key, true) && step_one() && PushKey(key, false) && step_one();
    };

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // (a2) Tactical flashlight (H key) injects cool-white slot-0 beam into ActiveRenderAtmosphere.
        Check(!app.flashlight_enabled(), "flashlight starts OFF");
        Check(tap(SDL_SCANCODE_H) && app.flashlight_enabled(), "H key toggles flashlight ON");
        const auto atm_flash = app.ActiveRenderAtmosphere();
        Check(atm_flash.point_light_count >= 2U &&
                  std::fabs(atm_flash.point_lights[0U].color_rgb.z - 1.05F) < 0.01F,
            "flashlight injects cool-white beam into point_lights[0] while shifting POP light");

        // (a3) Weapon fire (F key) triggers warm muzzle flash point light.
        Check(PushKey(SDL_SCANCODE_F, true) && step_one(), "F key fires player weapon");
        const auto atm_muzzle = app.ActiveRenderAtmosphere();
        Check(atm_muzzle.point_light_count >= 3U &&
                  std::fabs(atm_muzzle.point_lights[1U].color_rgb.x - 1.0F) < 0.01F &&
                  std::fabs(atm_muzzle.point_lights[1U].color_rgb.y - 0.82F) < 0.01F,
            "player fire injects warm muzzle-flash dynamic point light alongside flashlight");
        Check(PushKey(SDL_SCANCODE_F, false) && step_one(), "F key releases cleanly");
        Check(tap(SDL_SCANCODE_H) && !app.flashlight_enabled(), "second H toggles flashlight OFF");

        // Let the brief 0.12s muzzle flash and 0.14s tracer decay cleanly before measuring
        // the pure Enhanced PC sky-dome + contact-shadow lazy mesh delta (+2 meshes).
        for (int decay = 0; decay < 9; ++decay)
            Check(step_one(), "brief combat FX decay step advances cleanly");

        // (a4) Enhanced PC sky dome + directional projected shadows toggle cleanly via INS.
        const std::size_t meshes_classic = Access::HostMeshSnapshot(app).resident_slots;
        Check(tap(SDL_SCANCODE_INSERT) &&
                  app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeEnhancedPc() &&
                  Access::HostMeshSnapshot(app).resident_slots == meshes_classic + 2U,
            "INS switches to Enhanced PC and lazily allocates sky dome + contact shadow meshes");
        Check(tap(SDL_SCANCODE_INSERT) &&
                  app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeRetailPs2() &&
                  Access::HostMeshSnapshot(app).resident_slots == meshes_classic,
            "second INS reverts to PS2 Classic and frees both sky dome + contact shadow meshes");

        // (b) Walk onto pickup 0 at (3.0, 0.0, 0.0) -> collects pickup and removes its 3D draw!
        Access::SetNonSandboxPlayerPosition(app, omega::asset::Float3IR{.x = 3.0F, .y = 0.0F, .z = 0.0F});
        for (int s = 0; s < 6; ++s)
            Check(step_one(), "Wave 27 step advances clock and pickup collection");
        Check(Access::NonSandboxCollectedPickups(app) >= 1U &&
                  Access::ActiveMeshDrawList(app).commands().size() + 1U == initial_draws,
            "collecting INV pickup increments collected_pickup_count and removes its 3D world mesh draw");

        // (d) Dynamic .SUB subtitle cues fed as mission clock advances past start_ms!
        Check(Access::NonSandboxSubtitleNextIndex(app) >= 2U,
            "dynamic .SUB cues feed SubtitleQueue as mission clock crosses cue start_ms");

        // (c) Non-sandbox live HUD strip (F3 toggle) + Mission Debrief ENTER next-level advance.
        Check(!app.telemetry_hud_enabled(), "non-sandbox HUD strip starts hidden");
        Check(tap(SDL_SCANCODE_F3) && app.telemetry_hud_enabled() &&
                  !Access::ActiveOverlayDrawList(app).commands().empty(),
            "F3 enables non-sandbox live compass/stealth HUD strip");
        Check(tap(SDL_SCANCODE_F3) && !app.telemetry_hud_enabled(),
            "second F3 disables non-sandbox HUD strip cleanly");

        // (e) CreateAgent seamless backdrop quad + 3D ISO turntable + variant cycling + clean release!
        Check(Access::ExerciseCreateAgentTurntable(app),
            "CreateAgent live 3D ISO turntable draws full-screen backdrop quad + 3D agent with 0 2D strips and releases cleanly");

        // (c2) Mission debrief -> ENTER advances MINSK -> ITALY automatically!
        Access::TriggerNonSandboxDebrief(app);
        Check(app.non_sandbox_debrief_open() &&
                  !Access::ActiveOverlayDrawList(app).commands().empty(),
            "mission debrief latches HUD debrief banner automatically");
        Check(tap(SDL_SCANCODE_RETURN) &&
                  Access::NonSandboxActiveLevelCode(app) == "ITALY",
            "ENTER during mission debrief advances non-sandbox play MINSK -> ITALY");
    }

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 27 teardown releases all weapon, pickup, sky dome, shadow, actor, and level GPU meshes with zero leaks");
}

void TestWave28PauseMenuMissionSelectEnhancedHudTracersFootstepsAndCreateDeploy(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave28_full_loop_root";
    const std::filesystem::path level_dir = root / "GAMEDATA" / "MINSK";
    const std::filesystem::path shared_dir = root / "GAMEDATA" / "SHARED";
    const std::filesystem::path save_dir = work_dir / "wave28_saves";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "ITALY", 2U, true, false),
        "Wave 28 root header + ITALY target level write cleanly");

    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(40.0F, 0.0F);
    const std::vector<std::byte> vum0 =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", -6.0F, -2.0F, -4.0F, 0.0F, false, 0U);
    const std::vector<std::byte> vum1 =
        MakeVumMaterialMatchedUsn1WithBlend("M001.TGA", 2.0F, 6.0F, -4.0F, 0.0F, false, 0U);

    // Build MINSK DATA.POP with 2 TER cells, 1 chest-high INL: cover box, 1 NPC, and 1 PLR.
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : "C001.VUM");
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");
    AppendText(pop, "SND:");
    AppendU32(pop, 0U);
    AppendText(pop, "INL:");
    AppendU32(pop, 1U);
    {
        AppendU32(pop, 7U);
        AppendU32(pop, 1U);
        AppendU32(pop, 2U);
        AppendF32(pop, 2.0F);
        AppendF32(pop, 4.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 4.0F);
        AppendF32(pop, 5.2F);
        AppendF32(pop, 1.5F);
    }
    AppendText(pop, "NPC:");
    AppendU32(pop, 1U);
    {
        const std::size_t npc_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 200U);
        AppendText(pop, "HERO");
        pop.push_back(std::byte{0U});
        while (((pop.size() - npc_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        // kParamsBytesBeforePosition = 12U (3 x u32)
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 10.0F);
        AppendF32(pop, 0.0F);
    }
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
    for (const std::string_view tag : {"SKY:", "PNT:", "DIR:", "ENV:", "NOD:", "CAM:", "NIS:", "INV:", "BUG:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }

    const std::array<HogMember, 2U> c0_members{{
        {.name = "C000.VUM", .payload = vum0},
        {.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c1_members{{
        {.name = "C001.VUM", .payload = vum1},
        {.name = "F001.COL", .payload = col_floor},
    }};
    const std::vector<HogMember> data_members{
        {.name = "C000.HOG", .payload = MakeHog(c0_members, 11U)},
        {.name = "C001.HOG", .payload = MakeHog(c1_members, 11U)},
    };
    const std::vector<HogMember> tex_members{
        {.name = "M000.TDX", .payload = MakeDirect24Tdx8x8(0U)},
        {.name = "M001.TDX", .payload = MakeDirect24Tdx8x8(64U)},
    };
    Check(WriteFileBytes(level_dir / "DATA.POP", pop) &&
              WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
              WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
              WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({})) &&
              WriteFileBytes(shared_dir / "COMMON.HOG", MakeHog({})),
        "Wave 28 MINSK fixture with INL cover box and NPC writes cleanly");

    omega::persistence::SaveDatabaseLimits wide_limits{};
    wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
    auto bootstrapped = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);
    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(bootstrapped.has_value() && started.has_value() && config.has_value(),
        "Wave 28 content and persistence bootstrap cleanly");
    if (!bootstrapped || !started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(*started),
        false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {},
        std::nullopt, std::nullopt,
        std::make_unique<omega::app::NativePersistence>(std::move(*bootstrapped)));
    Check(created.has_value(), "Wave 28 non-sandbox app boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value() &&
              Access::NonSandboxActiveLevelCode(app) == "MINSK" &&
              app.NonSandboxPopCoverBoxCount() >= 1U,
        "Wave 28 boots on MINSK with INL: cover box extracted into TacticalMissionWorld");

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap = [&](const SDL_Scancode key) {
        return PushKey(key, true) && step_one() && PushKey(key, false) && step_one();
    };

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // (a) Enhanced PC single-blit alpha_blend Authentic Tactical HUD, ground footsteps,
        //     non-sandbox tracers, additive muzzle-flash star, hit marker, and 0-leak PS2 Classic revert!
        const std::size_t meshes_classic = Access::HostMeshSnapshot(app).resident_slots;
        const std::size_t textures_classic = Access::HostGpuSnapshot(app).textures.resident_slots;
        Check(!app.enhanced_hud_active(), "Enhanced Tactical HUD starts inactive in PS2 Classic");
        Check(tap(SDL_SCANCODE_INSERT) &&
                  app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeEnhancedPc() &&
                  app.enhanced_hud_active() &&
                  Access::ActiveFrontEndDrawCommandCount(app) == 1U &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].alpha_blend,
            "INS switches to Enhanced PC and activates single-blit alpha_blend Enhanced Tactical HUD");

        // Ground footsteps while walking forward (W).
        Check(PushKey(SDL_SCANCODE_W, true), "Wave 28 W keydown enqueues");
        for (int s = 0; s < 8; ++s)
            Check(step_one(), "Wave 28 grounded walk step advances");
        Check(PushKey(SDL_SCANCODE_W, false) && step_one(), "Wave 28 W keyup processes");
        Check(app.NonSandboxFootstepsPlayed() >= 1U,
            "Wave 28 grounded movement plays alternating non-sandbox footsteps");

        // Align player 5m directly south (-Y) of the live NPC and fire F under Enhanced PC!
        const auto npc_pos = Access::FirstNonSandboxNpcPosition(app);
        Check(npc_pos.has_value(), "Wave 28 MINSK NPC is spawned in TacticalMissionWorld");
        if (npc_pos)
        {
            Access::SetNonSandboxPlayerPosition(app, omega::asset::Float3IR{
                .x = npc_pos->x, .y = npc_pos->y - 5.0F, .z = npc_pos->z});
        }
        Check(PushKey(SDL_SCANCODE_F, true) && step_one(), "Wave 28 F key fires at NPC");
        bool has_additive_flash = false;
        for (const auto& cmd : Access::ActiveMeshDrawList(app).commands())
        {
            if (cmd.blend_mode == omega::runtime::RenderMeshBlendMode::Additive)
                has_additive_flash = true;
        }
        Check(app.NonSandboxTracersSpawned() >= 1U &&
                  has_additive_flash &&
                  app.hit_marker_active(),
            "Wave 28 player shot spawns non-sandbox tracer beam, additive muzzle-flash star, and active hit marker");
        Check(Access::CrowdedFramePreservesShot(app),
            "a crowded mounted draw list preserves every tracer and the muzzle flash");
        Check(PushKey(SDL_SCANCODE_F, false) && step_one(), "Wave 28 F key releases cleanly");

        // Second INS reverts to PS2 Classic and frees Enhanced HUD, sky dome, shadow, tracer, and flash GPU resources with zero leaks!
        Check(tap(SDL_SCANCODE_INSERT) &&
                  app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeRetailPs2() &&
                  !app.enhanced_hud_active() &&
                  Access::HostMeshSnapshot(app).resident_slots == meshes_classic &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == textures_classic,
            "second INS reverts to PS2 Classic and frees Enhanced HUD, sky dome, shadow, tracer, and flash GPU resources with zero leaks");

        // (c) P Pause Menu + Mission Select deploying MINSK -> ITALY!
        Check(!app.pause_menu_open(), "Pause Menu starts closed");
        Check(tap(SDL_SCANCODE_P) && app.pause_menu_open(), "P key opens Pause Menu overlay");
        // Select MissionSelect (row 1) -> Enter -> step to ITALY -> Enter!
        Check(tap(SDL_SCANCODE_DOWN) && tap(SDL_SCANCODE_RETURN) && app.pause_menu_open(),
            "Pause Menu enters Mission Select list");
        Check(tap(SDL_SCANCODE_DOWN) && tap(SDL_SCANCODE_RETURN) &&
                  !app.pause_menu_open() &&
                  Access::NonSandboxActiveLevelCode(app) == "ITALY",
            "Mission Select deploys MINSK -> ITALY and closes Pause Menu cleanly");

        // (d) CreateAgent Save -> Deploy persists a PC Save Slot and transitions to live play!
        Check(Access::ExerciseCreateAgentSaveAndDeploy(app),
            "CreateAgent Save -> Deploy transitions cleanly to live DiagnosticPlay at variant 2");
        if (auto* db = Access::PersistenceDatabase(app))
        {
            const omega::persistence::PcSaveSlotStore store(*db);
            const auto slot0 = store.ReadSlot(0U);
            Check(slot0.has_value() && slot0->has_value() &&
                      (*slot0)->summary.occupied &&
                      (*slot0)->summary.agent_variant_index == 2U,
                "CreateAgent Save -> Deploy persists occupied PC Save Slot 0 with agent variant 2");
            if (slot0 && *slot0)
            {
                Check(Access::ExerciseCreationDeployKey(app, tap),
                    "F4 deploys the selected appearance through SDL");
                const auto via_key = store.ReadSlot(1U);
                Check(via_key && *via_key && (*via_key)->summary.occupied &&
                          (*via_key)->summary.agent_variant_index == 2U &&
                          (*via_key)->summary.agent_name == "ECHO-4" &&
                          (*via_key)->summary.label == "ECHO-4" &&
                          Access::ActivePcName(app) == "ECHO-4",
                    "F4 creates the next synthetic save with the selected appearance and name");
                Check(app.LoadFromPcSlot(0U) &&
                          Access::ActivePcName(app) == (*slot0)->summary.agent_name &&
                          app.LoadFromPcSlot(1U) && Access::ActivePcName(app) == "ECHO-4",
                    "switching slots restores the saved name without editing the profile");
                Check(app.SaveToPcSlot(2U, "CHECK").has_value(),
                    "named agent saves a new checkpoint");
                const auto saved_again = store.ReadSlot(2U);
                Check(saved_again && *saved_again && (*saved_again)->summary.label == "CHECK" &&
                          (*saved_again)->summary.agent_name == "ECHO-4",
                    "a separate checkpoint label preserves the loaded callsign");
                // This fixture deliberately has no actor materials. A request for a
                // different appearance must not claim success on the previous one.
                omega::persistence::PcSaveSlotStore writer(*db);
                auto other = **slot0;
                other.summary.agent_variant_index = 3U;
                other.summary.label = "OTHER";
                Check(writer.WriteSlot(1U, other).has_value(), "seed unavailable appearance");
                Check(!app.LoadFromPcSlot(1U) && app.active_agent_variant_index() == 2U &&
                          Access::ActivePcName(app) == "ECHO-4",
                    "same-level load rejects an unavailable requested appearance");
                other.checkpoint_blob.clear();
                other.summary.checkpoint_blob_bytes = 0U;
                Check(writer.WriteSlot(1U, other).has_value() && !Access::LaunchSavedAgent(app, 1U),
                    "summary-only load cannot silently reuse the previous appearance");

                for (std::size_t i = 2U; i < omega::persistence::kMaxPcSaveSlots; ++i)
                    Check(writer.WriteSlot(i, other).has_value(), "populate synthetic save catalog");
                const auto before = store.ListSlots();
                const auto saved_zero = store.ReadSlot(0U);
                Check(before && saved_zero && *saved_zero &&
                          !Access::ExerciseCreateAgentSaveAndDeploy(app),
                    "creation refuses a full save catalog");
                const auto after = store.ListSlots();
                const auto current_zero = store.ReadSlot(0U);
                Check(before && after && *before == *after && saved_zero && current_zero &&
                          *saved_zero == *current_zero,
                    "creation with no free slots preserves slot zero and all summaries");
                Check(writer.DeleteSlot(5U).value_or(false) &&
                          Access::ExerciseCreateAgentSaveAndDeploy(app),
                    "creation succeeds after freeing a nonzero slot");
                const auto reused = store.ReadSlot(5U);
                const auto first = store.ReadSlot(0U);
                Check(reused && *reused && (*reused)->summary.agent_variant_index == 2U &&
                          first && saved_zero && *first == *saved_zero,
                    "creation fills the available slot without touching the first record");
                const std::array damaged_catalog{
                    omega::persistence::SaveMutation::Put("pc_save_slot_7", 1U, {std::byte{0xFF}})};
                Check(db->Commit(damaged_catalog).has_value() && !store.ListSlots() &&
                          !Access::ExerciseCreateAgentSaveAndDeploy(app),
                    "an unreadable catalog blocks creation instead of selecting slot zero");
                const auto after_damage = store.ReadSlot(0U);
                Check(after_damage && saved_zero && *after_damage == *saved_zero,
                    "unreadable catalog preserves the existing first checkpoint");
            }
        }
    }

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 28 teardown leaves zero resident GPU meshes");
}

void TestWave29AuthenticHudAlphaOverlayArmorDangerAndSeamlessCreateAgent(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave29_authentic_hud_root";
    const std::filesystem::path level_dir = root / "GAMEDATA" / "MINSK";
    const std::filesystem::path shared_dir = root / "GAMEDATA" / "SHARED";
    const std::filesystem::path save_dir = work_dir / "wave29_saves";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "ITALY", 2U, true, false),
        "Wave 29 root header + ITALY target level write cleanly");

    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(40.0F, 0.0F);
    const std::vector<std::byte> vum0 =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", -6.0F, -2.0F, -4.0F, 0.0F, false, 0U);
    const std::vector<std::byte> vum1 =
        MakeVumMaterialMatchedUsn1WithBlend("M001.TGA", 2.0F, 6.0F, -4.0F, 0.0F, false, 0U);

    auto push_u8 = [](std::vector<std::byte>& b, const std::uint8_t v) {
        b.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& b, const std::uint16_t v) {
        push_u8(b, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(b, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    auto make_hero_skm = [&]() {
        std::vector<std::byte> chunk;
        auto push_vif = [&](const std::uint8_t cmd, const std::uint8_t num, const std::uint16_t imm) {
            AppendU32(chunk, static_cast<std::uint32_t>(imm) |
                                 (static_cast<std::uint32_t>(num) << 16U) |
                                 (static_cast<std::uint32_t>(cmd) << 24U));
        };
        constexpr std::uint16_t kVCount = 4U;
        push_vif(0x6CU, 1U, 117U);
        AppendF32(chunk, 0.0F);
        AppendF32(chunk, 1.0F);
        AppendF32(chunk, -1.0F);
        AppendF32(chunk, 16.0F);
        push_vif(0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
        push_u16(chunk, 0U);
        push_u16(chunk, kVCount);
        push_u16(chunk, 140U);
        push_u16(chunk, 0U);
        push_u16(chunk, kVCount);
        push_u16(chunk, kVCount);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);
        push_vif(0x05U, 0U, 1U);
        push_vif(0x6DU, static_cast<std::uint8_t>(kVCount * 2U), 0x4004U);
        constexpr std::array<std::array<std::int16_t, 3>, 4> kPts{{
            {0, 0, 0},
            {256, 0, 0},
            {0, 0, 256},
            {256, 0, 256},
        }};
        for (const auto& p : kPts)
        {
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 33024U);
        }
        push_vif(0x05U, 0U, 0U);
        push_vif(0x6EU, 1U, 80U);
        push_u8(chunk, 0x80U);
        push_u8(chunk, 0x81U);
        push_u8(chunk, 0x02U);
        push_u8(chunk, 0x03U);
        push_vif(0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            AppendU32(chunk, 0U);
        std::vector<std::byte> file;
        push_u8(file, 1U);
        push_u8(file, 3U);
        push_u8(file, static_cast<std::uint8_t>(chunk.size() / 16U));
        push_u8(file, static_cast<std::uint8_t>(kVCount));
        while ((file.size() % 16U) != 0U)
            push_u8(file, 0U);
        file.insert(file.end(), chunk.begin(), chunk.end());
        return file;
    };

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
    const std::string skl_text =
        "HERO_BON\r\n"
        "PRESET0\r\n"
        "HERO_BODY\r\n"
        "HUMANOID.SKEL\r\n"
        "HERO_BODY\r\n"
        "HERO_TEX_A\r\n";
    std::vector<std::byte> skl_file;
    for (const char ch : skl_text)
        skl_file.push_back(static_cast<std::byte>(ch));

    // Build MINSK DATA.POP with 2 TER cells, 1 NPC, 1 PLR, and 1 INV pickup.
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : "C001.VUM");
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
    AppendU32(pop, 1U);
    {
        const std::size_t npc_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 200U);
        AppendText(pop, "HERO");
        pop.push_back(std::byte{0U});
        while (((pop.size() - npc_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 12.0F);
        AppendF32(pop, 0.0F);
    }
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
    for (const std::string_view tag : {"SKY:", "PNT:", "DIR:", "ENV:", "NOD:", "CAM:", "NIS:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }
    AppendText(pop, "INV:");
    AppendU32(pop, 1U);
    {
        std::vector<std::byte> inv(84U, std::byte{0U});
        WriteU32(inv, 0U, 950U);
        WriteF32(inv, 8U, 6.0F);
        WriteF32(inv, 12U, 4.0F);
        WriteF32(inv, 16U, 0.0F);
        WriteU32(inv, 24U, 0U);
        WriteU32(inv, 28U, 1U);
        pop.insert(pop.end(), inv.begin(), inv.end());
    }
    AppendText(pop, "BUG:");
    AppendU32(pop, 0U);

    const std::array<HogMember, 2U> c0_members{{
        {.name = "C000.VUM", .payload = vum0},
        {.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c1_members{{
        {.name = "C001.VUM", .payload = vum1},
        {.name = "F001.COL", .payload = col_floor},
    }};
    const std::vector<HogMember> data_members{
        {.name = "C000.HOG", .payload = MakeHog(c0_members, 11U)},
        {.name = "C001.HOG", .payload = MakeHog(c1_members, 11U)},
        {.name = "HERO.SKL", .payload = skl_file},
        {.name = "HERO_BODY.SKM", .payload = make_hero_skm()},
    };
    const std::vector<HogMember> tex_members{
        {.name = "M000.TDX", .payload = MakeDirect24Tdx8x8(0U)},
        {.name = "M001.TDX", .payload = MakeDirect24Tdx8x8(64U)},
        {.name = "HERO_TEX_A.TDX", .payload = MakeDirect24Tdx8x8(32U)},
    };
    const std::vector<HogMember> shared_members{
        {.name = "HUMANOID.SKEL", .payload = skel_file},
    };
    Check(WriteFileBytes(level_dir / "DATA.POP", pop) &&
              WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
              WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
              WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({})) &&
              WriteFileBytes(shared_dir / "COMMON.HOG", MakeHog(shared_members)),
        "Wave 29 MINSK fixture with ISO actor, NPC, and INV pickup writes cleanly");

    omega::persistence::SaveDatabaseLimits wide_limits{};
    wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
    auto bootstrapped = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);
    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(bootstrapped.has_value() && started.has_value() && config.has_value(),
        "Wave 29 content and persistence bootstrap cleanly");
    if (!bootstrapped || !started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(*started),
        false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {},
        std::nullopt, std::nullopt,
        std::make_unique<omega::app::NativePersistence>(std::move(*bootstrapped)));
    Check(created.has_value(), "Wave 29 non-sandbox app boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value() &&
              Access::NonSandboxActiveLevelCode(app) == "MINSK" &&
              app.NonSandboxPlayerArmorPercent() == 100U &&
              app.NonSandboxDangerLevel() == 0.0F &&
              app.objective_banner_active(),
        "Wave 29 boots on MINSK with 100% armor, 0.0 danger, and initial objective banner active");

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap = [&](const SDL_Scancode key) {
        return PushKey(key, true) && step_one() && PushKey(key, false) && step_one();
    };

    // (b) Encode/ApplyTacticalWorldSnapshotBlob round-trip for player_armor & danger_level,
    //     backward-compatible v1 blob parsing, and fail-closed corrupt-tail rejection.
    {
        omega::app::TacticalWorldSnapshot src{};
        src.character.position = {.x = 4.0F, .y = 6.0F, .z = 0.0F};
        src.health.hitpoints = 82.0F;
        src.health.alive = true;
        src.active_pop_cover_box_index = 2U;
        src.player_armor = 63U;
        src.danger_level = 0.72F;
        const auto encoded = Access::EncodeTacticalWorldSnapshotBlob(src);
        Check(encoded.has_value() && encoded->size() > 8U,
            "Wave 29 EncodeTacticalWorldSnapshotBlob succeeds with armor/danger tail");
        if (encoded)
        {
            omega::app::TacticalWorldSnapshot dst{};
            dst.active_pop_cover_box_index = 5U;
            dst.active_cover_segment_index = 1U;
            Check(Access::ApplyTacticalWorldSnapshotBlob(*encoded, dst) &&
                      dst.player_armor == 63U &&
                      std::fabs(dst.danger_level - 0.72F) < 1.0e-5F &&
                      !dst.active_pop_cover_box_index.has_value() &&
                      !dst.active_cover_segment_index.has_value(),
                "Wave 29 ApplyTacticalWorldSnapshotBlob round-trips player_armor & danger_level and clears cover indices");

            // Legacy v1 blob (without 8-byte tail) must still parse cleanly with defaults.
            std::vector<std::byte> v1_blob(encoded->begin(), encoded->end() - 8);
            omega::app::TacticalWorldSnapshot v1_dst{};
            Check(Access::ApplyTacticalWorldSnapshotBlob(v1_blob, v1_dst) &&
                      v1_dst.player_armor == omega::app::kMaxMissionPlayerArmor &&
                      v1_dst.danger_level == 0.0F,
                "Wave 29 ApplyTacticalWorldSnapshotBlob remains backward-compatible with v1 blobs");

            // Corrupt tail (armor > 100) and truncated 4-byte tail must reject fail-closed.
            std::vector<std::byte> bad_armor = *encoded;
            const std::size_t tail_off = bad_armor.size() - 8U;
            bad_armor[tail_off + 0U] = std::byte{150U};
            bad_armor[tail_off + 1U] = std::byte{0U};
            bad_armor[tail_off + 2U] = std::byte{0U};
            bad_armor[tail_off + 3U] = std::byte{0U};
            omega::app::TacticalWorldSnapshot corrupt_dst{};
            corrupt_dst.player_armor = 44U;
            Check(!Access::ApplyTacticalWorldSnapshotBlob(bad_armor, corrupt_dst) &&
                      corrupt_dst.player_armor == 44U,
                "Wave 29 ApplyTacticalWorldSnapshotBlob rejects player_armor > 100 fail-closed");

            std::vector<std::byte> truncated_tail(encoded->begin(), encoded->end() - 4);
            Check(!Access::ApplyTacticalWorldSnapshotBlob(truncated_tail, corrupt_dst) &&
                      corrupt_dst.player_armor == 44U,
                "Wave 29 ApplyTacticalWorldSnapshotBlob rejects partial 4-byte tail fail-closed");
        }
    }

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // (a) Single-blit alpha_blend = true Enhanced HUD across INS EnhancedPc toggle +
        //     0-leak PS2 Classic revert + PS2 Classic F3 3-state cycle!
        const std::size_t meshes_classic = Access::HostMeshSnapshot(app).resident_slots;
        const std::size_t textures_classic = Access::HostGpuSnapshot(app).textures.resident_slots;
        Check(!app.enhanced_hud_active(), "Wave 29 HUD starts OFF in PS2 Classic");
        Check(tap(SDL_SCANCODE_INSERT) &&
                  app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeEnhancedPc() &&
                  app.enhanced_hud_active() &&
                  Access::ActiveFrontEndDrawCommandCount(app) == 1U &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].alpha_blend &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].filter_mode ==
                      omega::runtime::RenderTextureFilterMode::Linear,
            "Wave 29 INS activates 1-blit Linear alpha_blend=true Authentic Tactical HUD");

        // Hold T (target lock) while Enhanced HUD is active and verify HUD stays clean 1-blit.
        Check(PushKey(SDL_SCANCODE_T, true) && step_one() &&
                  app.enhanced_hud_active() &&
                  Access::ActiveFrontEndDrawCommandCount(app) == 1U &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].alpha_blend,
            "Wave 29 T target-lock refreshes 1-blit alpha_blend HUD cleanly");
        Check(PushKey(SDL_SCANCODE_T, false) && step_one(), "T target-lock releases cleanly");

        Check(tap(SDL_SCANCODE_INSERT) &&
                  app.active_graphics_settings() == omega::runtime::GraphicsSettings::MakeRetailPs2() &&
                  !app.enhanced_hud_active() &&
                  Access::HostMeshSnapshot(app).resident_slots == meshes_classic &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == textures_classic,
            "Wave 29 second INS reverts cleanly to PS2 Classic with zero GPU leaks");

        // PS2 Classic F3 cycle: Off -> Debug Telemetry -> Authentic HUD -> Off (0 leaks).
        Check(tap(SDL_SCANCODE_F3) && app.telemetry_hud_enabled() && !app.enhanced_hud_active(),
            "Wave 29 PS2 Classic F3 #1 enables Debug Telemetry Strip");
        Check(tap(SDL_SCANCODE_F3) && !app.telemetry_hud_enabled() && app.enhanced_hud_active() &&
                  Access::ActiveFrontEndDrawCommandCount(app) == 1U &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].alpha_blend,
            "Wave 29 PS2 Classic F3 #2 enables 1-blit alpha_blend Authentic HUD");
        Check(tap(SDL_SCANCODE_F3) && !app.telemetry_hud_enabled() && !app.enhanced_hud_active() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == textures_classic,
            "Wave 29 PS2 Classic F3 #3 returns to Off with zero texture leaks");

        // (c) P Pause Menu and F8 Save Slots submit alpha_blend = true Linear glass overlay
        //     ON TOP OF non-empty live 3D ActiveMeshDrawList!
        const std::size_t live_3d_draws = Access::ActiveMeshDrawList(app).commands().size();
        Check(live_3d_draws > 0U, "Wave 29 live 3D scene has active mesh draws");
        Check(tap(SDL_SCANCODE_P) && app.pause_menu_open() &&
                  Access::ActiveFrontEndDrawCommandCount(app) == 1U &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].alpha_blend &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].filter_mode ==
                      omega::runtime::RenderTextureFilterMode::Linear &&
                  Access::ActiveMeshDrawList(app).commands().size() == live_3d_draws,
            "Wave 29 P Pause Menu submits alpha_blend Linear glass overlay over live 3D mesh draws");
        Check(tap(SDL_SCANCODE_P) && !app.pause_menu_open(),
            "Wave 29 second P closes Pause Menu cleanly");

        Check(tap(SDL_SCANCODE_F8) && app.save_slots_panel_open() &&
                  Access::ActiveFrontEndDrawCommandCount(app) == 1U &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].alpha_blend &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].filter_mode ==
                      omega::runtime::RenderTextureFilterMode::Linear &&
                  Access::ActiveMeshDrawList(app).commands().size() == live_3d_draws,
            "Wave 29 F8 Save Slots submits alpha_blend Linear glass overlay over live 3D mesh draws");
        Check(tap(SDL_SCANCODE_F8) && !app.save_slots_panel_open(),
            "Wave 29 second F8 closes Save Slots cleanly");

        // (d) Seamless CreateAgent rendering retail_front_end_texture_ backdrop + 3D agent
        //     with CurrentFrontEndDrawList() empty, neutral atmosphere, and 0 GPU leaks.
        Check(Access::ExerciseCreateAgentTurntable(app),
            "Wave 29 CreateAgent renders seamless backdrop quad + 3D agent with 0 2D strips and 0 leaks");
    }

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 29 teardown releases all GPU meshes with zero leaks");
}

void TestWave30ModularCreateAgentGunBnkAndIpcaDebrief(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path level_dir = root / "GAMEDATA" / "MINSK";
    const std::filesystem::path shared_dir = root / "GAMEDATA" / "SHARED";
    const std::filesystem::path save_dir = work_dir / "wave30_saves";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "ITALY", 2U, true, false),
        "Wave 30 root header + ITALY target level write cleanly");

    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(40.0F, 0.0F);
    const std::vector<std::byte> vum0 =
        MakeVumMaterialMatchedUsn1WithBlend("M000.TGA", -6.0F, -2.0F, -4.0F, 0.0F, false, 0U);
    const std::vector<std::byte> vum1 =
        MakeVumMaterialMatchedUsn1WithBlend("M001.TGA", 2.0F, 6.0F, -4.0F, 0.0F, false, 0U);

    auto push_u8 = [](std::vector<std::byte>& b, const std::uint8_t v) {
        b.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& b, const std::uint16_t v) {
        push_u8(b, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(b, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };

    // Build bone-specific synthetic .SKM parts (vu1_mat_reg = 133 + 7 * bone_idx) so
    // GameDataService modular (body, head) assembly distinguishes torso (bone 5), arms (bone 17),
    // legs/feet (bone 12, min_z <= -2.8F), and modular head clusters (bone 14, max_z >= 1.75F).
    auto make_bone_skm = [&](const std::uint32_t bone_idx, const std::size_t quad_count,
                             const std::int16_t z_min_q8, const std::int16_t z_max_q8) {
        std::vector<std::byte> chunk;
        auto push_vif = [&](const std::uint8_t cmd, const std::uint8_t num, const std::uint16_t imm) {
            AppendU32(chunk, static_cast<std::uint32_t>(imm) |
                                 (static_cast<std::uint32_t>(num) << 16U) |
                                 (static_cast<std::uint32_t>(cmd) << 24U));
        };
        const auto vcount = static_cast<std::uint16_t>(quad_count * 4U);
        const auto vu1_reg = static_cast<std::uint16_t>(133U + 7U * bone_idx);
        push_vif(0x6CU, 1U, 117U);
        AppendF32(chunk, 0.0F);
        AppendF32(chunk, 1.0F);
        AppendF32(chunk, -1.0F);
        AppendF32(chunk, 16.0F);
        push_vif(0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
        push_u16(chunk, 0U);
        push_u16(chunk, vcount);
        push_u16(chunk, vu1_reg);
        push_u16(chunk, 0U);
        push_u16(chunk, vcount);
        push_u16(chunk, vcount);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);
        push_vif(0x05U, 0U, 1U);
        push_vif(0x6DU, static_cast<std::uint8_t>(vcount * 2U), 0x4004U);
        for (std::size_t q = 0U; q < quad_count; ++q)
        {
            const auto yo = static_cast<std::int16_t>(q * 32);
            const std::array<std::array<std::int16_t, 3>, 4> pts{{
                {-64, yo, z_min_q8},
                {64, yo, z_min_q8},
                {-64, yo, z_max_q8},
                {64, yo, z_max_q8},
            }};
            for (const auto& p : pts)
            {
                push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
                push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
                push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
                push_u16(chunk, 32768U);
                push_u16(chunk, 32768U);
                push_u16(chunk, 32768U);
                push_u16(chunk, 32768U);
                push_u16(chunk, 33024U);
            }
        }
        push_vif(0x05U, 0U, 0U);
        push_vif(0x6EU, static_cast<std::uint8_t>(quad_count), 80U);
        for (std::size_t q = 0U; q < quad_count; ++q)
        {
            const auto base = static_cast<std::uint8_t>(q * 4U);
            push_u8(chunk, static_cast<std::uint8_t>(0x80U | (base + 0U)));
            push_u8(chunk, static_cast<std::uint8_t>(0x80U | (base + 1U)));
            push_u8(chunk, static_cast<std::uint8_t>(base + 2U));
            push_u8(chunk, static_cast<std::uint8_t>(base + 3U));
        }
        push_vif(0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            AppendU32(chunk, 0U);
        std::vector<std::byte> file;
        push_u8(file, 1U);
        push_u8(file, 3U);
        push_u8(file, static_cast<std::uint8_t>(chunk.size() / 16U));
        push_u8(file, static_cast<std::uint8_t>(vcount));
        while ((file.size() % 16U) != 0U)
            push_u8(file, 0U);
        file.insert(file.end(), chunk.begin(), chunk.end());
        return file;
    };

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
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
        AppendF32(skel_file, 0.0F);
    }

    auto make_skl_bytes = [](const std::string_view torso_stem, const std::string_view head_stem) {
        std::string txt =
            "HERO_BON\r\n"
            "PRESET0\r\n"
            "TORSO_A\r\n"
            "HUMANOID.SKEL\r\n";
        txt += std::string(torso_stem) + "\r\nHERO_TEX_A\r\n";
        txt += "ARMS_MOD\r\nHERO_TEX_A\r\n";
        txt += "LEGS_MOD\r\nHERO_TEX_A\r\n";
        txt += std::string(head_stem) + "\r\nHERO_TEX_B\r\n";
        std::vector<std::byte> out;
        out.reserve(txt.size());
        for (const char ch : txt)
            out.push_back(static_cast<std::byte>(ch));
        return out;
    };

    // Synthetic clean-room .GUN rig builder (4 joints * 32 B + 16 B trailer = 144 B).
    auto make_synthetic_gun = [](const float barrel_span) {
        std::vector<std::byte> gun;
        gun.reserve(144U);
        for (std::uint32_t j = 0U; j < 4U; ++j)
        {
            AppendF32(gun, 0.0F);
            AppendF32(gun, 0.0F);
            AppendF32(gun, 0.0F);
            AppendF32(gun, 1.0F);
            AppendF32(gun, 0.0F);
            AppendF32(gun, barrel_span * (static_cast<float>(j) / 3.0F));
            AppendF32(gun, 0.0F);
            AppendU32(gun, j == 0U ? 0U : (j - 1U));
        }
        AppendF32(gun, 0.0F);
        AppendF32(gun, 0.0F);
        AppendF32(gun, 0.0F);
        AppendU32(gun, 3U);
        return gun;
    };

    // Synthetic clean-room .BNK sound bank builder (7 distinct short PS2 SPU2 ADPCM combat/UI cues).
    auto make_synthetic_bnk = [&]() {
        constexpr std::array<std::size_t, 7U> kClipBlockCounts{{6U, 8U, 10U, 12U, 14U, 16U, 18U}};
        std::vector<std::byte> payload;
        for (std::size_t ci = 0U; ci < kClipBlockCounts.size(); ++ci)
        {
            const std::size_t blocks = kClipBlockCounts[ci];
            const auto shift = static_cast<std::uint8_t>(2U + (ci % 4U));
            const auto nibble_pair =
                static_cast<std::uint8_t>(((2U + (ci % 5U)) & 0x0FU) | (0x0CU << 4U));
            for (std::size_t b = 0U; b < blocks; ++b)
            {
                push_u8(payload, shift); // predictor 0, shift 2..5
                push_u8(payload, (b + 1U == blocks) ? 0x01U : 0x00U); // end flag on final block
                for (std::size_t k = 0U; k < 14U; ++k)
                    push_u8(payload, nibble_pair);
            }
        }
        std::vector<std::byte> bnk;
        bnk.reserve(36U + payload.size());
        AppendU32(bnk, 3U); // version
        AppendU32(bnk, 2U); // type
        AppendU32(bnk, 24U); // outer header bytes
        AppendU32(bnk, 12U); // table_bytes
        AppendU32(bnk, 36U); // payload_offset = 24 + 12
        AppendU32(bnk, static_cast<std::uint32_t>(payload.size()));
        AppendText(bnk, "SBNK");
        AppendU32(bnk, 3U); // inner_version
        AppendU32(bnk, 12U); // inner_table_bytes
        bnk.insert(bnk.end(), payload.begin(), payload.end());
        return bnk;
    };

    // Build MINSK DATA.POP with ENV: near-zero fog_near=1.0, fog_far=200.0 (to verify Track D
    // hyperbolic foreground floor), 1 NPC, and 1 PLR.
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : "C001.VUM");
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");
    for (const std::string_view tag : {"SND:", "INL:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }
    AppendText(pop, "NPC:");
    AppendU32(pop, 1U);
    {
        const std::size_t npc_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 200U);
        AppendText(pop, "AGENT_A");
        pop.push_back(std::byte{0U});
        while (((pop.size() - npc_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 12.0F);
        AppendF32(pop, 0.0F);
    }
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
    for (const std::string_view tag : {"SKY:", "PNT:", "DIR:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }
    AppendText(pop, "ENV:");
    AppendU32(pop, 1U);
    {
        std::vector<std::byte> env(76U, std::byte{0U});
        WriteU32(env, 0U, 1U);
        WriteF32(env, 8U, 0.25F);
        WriteF32(env, 12U, 0.25F);
        WriteF32(env, 16U, 0.30F);
        WriteF32(env, 28U, 1.0F); // near-zero fog_near -> floored to 18.0F
        WriteF32(env, 32U, 200.0F); // fog_far
        WriteF32(env, 36U, 0.08F);
        WriteF32(env, 40U, 0.12F);
        WriteF32(env, 44U, 0.18F);
        pop.insert(pop.end(), env.begin(), env.end());
    }
    for (const std::string_view tag : {"NOD:", "CAM:", "NIS:", "INV:", "BUG:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }

    const std::array<HogMember, 2U> c0_members{{
        {.name = "C000.VUM", .payload = vum0},
        {.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c1_members{{
        {.name = "C001.VUM", .payload = vum1},
        {.name = "F001.COL", .payload = col_floor},
    }};
    const std::vector<HogMember> data_members{
        {.name = "C000.HOG", .payload = MakeHog(c0_members, 11U)},
        {.name = "C001.HOG", .payload = MakeHog(c1_members, 11U)},
        {.name = "CARBINE_SYN.GUN", .payload = make_synthetic_gun(2.40F)},
        {.name = "PISTOL_SYN.GUN", .payload = make_synthetic_gun(1.40F)},
        {.name = "COMBAT_SYN.BNK", .payload = make_synthetic_bnk()},
    };
    const std::vector<HogMember> tex_members{
        {.name = "M000.TDX", .payload = MakeDirect24Tdx8x8(0U)},
        {.name = "M001.TDX", .payload = MakeDirect24Tdx8x8(64U)},
    };
    const std::vector<HogMember> shared_members{
        {.name = "HUMANOID.SKEL", .payload = skel_file},
        {.name = "AGENT_A.SKL", .payload = make_skl_bytes("TORSO_A", "HEAD_A")},
        {.name = "AGENT_B.SKL", .payload = make_skl_bytes("TORSO_B", "HEAD_B")},
        {.name = "TORSO_A.SKM", .payload = make_bone_skm(5U, 1U, 0, 320)},
        {.name = "TORSO_B.SKM", .payload = make_bone_skm(5U, 3U, 0, 320)},
        {.name = "ARMS_MOD.SKM", .payload = make_bone_skm(17U, 1U, 64, 320)},
        {.name = "LEGS_MOD.SKM", .payload = make_bone_skm(12U, 1U, -768, 0)},
        {.name = "HEAD_A.SKM", .payload = make_bone_skm(14U, 1U, 448, 560)},
        {.name = "HEAD_B.SKM", .payload = make_bone_skm(14U, 2U, 448, 580)},
        {.name = "HERO_TEX_A.TDX", .payload = MakeDirect24Tdx8x8(28U)},
        {.name = "HERO_TEX_B.TDX", .payload = MakeDirect24Tdx8x8(112U)},
    };
    Check(WriteFileBytes(level_dir / "DATA.POP", pop) &&
              WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
              WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
              WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({})) &&
              WriteFileBytes(shared_dir / "COMMON.HOG", MakeHog(shared_members)),
        "Wave 30 modular SKL/SKM + .GUN + .BNK + hyperbolic fog MINSK fixture writes cleanly");

    omega::persistence::SaveDatabaseLimits wide_limits{};
    wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
    auto bootstrapped = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);
    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto config = omega::runtime::ParseConfigText("");
    Check(bootstrapped.has_value() && started.has_value() && config.has_value(),
        "Wave 30 content and persistence bootstrap cleanly");
    if (!bootstrapped || !started || !config)
        return;

    auto created = Access::CreateNonSandbox(std::move(*config), settings, std::move(*started),
        false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {},
        std::nullopt, std::nullopt,
        std::make_unique<omega::app::NativePersistence>(std::move(*bootstrapped)));
    Check(created.has_value(), "Wave 30 non-sandbox app boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value() &&
              Access::NonSandboxActiveLevelCode(app) == "MINSK",
        "Wave 30 enters DiagnosticPlay on MINSK cleanly");

    // 1. Track D: Verify near-zero POP fog_near=1.0 is safely floored to 18.0 and fog_max_strength=0.82.
    {
        const auto atm = app.ActiveRenderAtmosphere();
        Check(std::fabs(atm.fog_near - 18.0F) < 1.0e-3F &&
                  std::fabs(atm.fog_far - 200.0F) < 1.0e-3F &&
                  std::fabs(atm.fog_max_strength - 0.82F) < 1.0e-3F,
            "Wave 30 BuildPopRenderAtmosphere floors near-zero fog_near to 18.0F and calibrates fog_max_strength=0.82F");
    }

    // 2. Track B: Verify .GUN weapon curves applied to Primary & Sidearm and .BNK audio cues wired!
    {
        const auto* sess = Access::NonSandboxTacticalSession(app);
        Check(app.NonSandboxWeaponCurvesApplied() &&
                  app.NonSandboxBnkAudioCuesLoaded() == 7U &&
                  sess != nullptr,
            "Wave 30 InitializeNonSandboxTacticalRuntime applies .GUN weapon curves and loads 7 .BNK combat/UI cues");
        if (sess != nullptr)
        {
            const auto prim = omega::gameplay::GetEquippedItem(
                sess->loadout, omega::gameplay::LoadoutSlot::Primary);
            const auto side = omega::gameplay::GetEquippedItem(
                sess->loadout, omega::gameplay::LoadoutSlot::Sidearm);
            Check(prim.has_value() && side.has_value() &&
                      prim->spec.item_id == omega::app::kTacticalPrimaryItemId &&
                      prim->spec.magazine_capacity == 30U &&
                      std::fabs(prim->spec.base_damage - 23.0F) < 1.0e-3F &&
                      std::fabs(prim->spec.fire_interval_seconds - 0.13F) < 1.0e-3F &&
                      std::fabs(prim->spec.effective_range - 360.0F) < 1.0e-3F &&
                      side->spec.item_id == omega::app::kTacticalSidearmItemId &&
                      side->spec.magazine_capacity == 15U &&
                      std::fabs(side->spec.base_damage - 18.0F) < 1.0e-3F &&
                      std::fabs(side->spec.fire_interval_seconds - 0.24F) < 1.0e-3F &&
                      std::fabs(side->spec.effective_range - 240.0F) < 1.0e-3F,
                "Wave 30 Primary (carbine 2.40m) and Sidearm (pistol 1.40m) specs match decoded .GUN curves");
        }

        {
            omega::app::TacticalGameplaySession session{};
            session.Initialize({0, 0, omega::app::kMissionPlayerColliderRadius});
            omega::app::TacticalMissionWorld world;
            world.AddPatrolNpc({60, 60, 2}, {60, 70, 2});
            world.ConfigureDefaultMissionGraph({0, 0, 0}, {80, 0, 0});
            auto initial = world.CaptureCheckpoint(session);
            static_cast<void>(world.StepWorld(session, {.step_ms = 16U}, {0, 1, 0}, false));
            auto advanced = world.CaptureCheckpoint(session);
            advanced.mounted_aim = std::array<float, 3>{0.8F, 0.48F, 0.36F};
            auto& guard = advanced.npcs.front();
            guard.character.velocity = {2, 3, 4};
            guard.character.grounded = false;
            guard.facing = {0, -1, 0};
            guard.patrol_to_b = false;
            guard.ai.last_seen_player_pos = {5, 6, 7};
            guard.ai.has_last_seen = true;
            guard.ai.timer = 0.3F;
            guard.weapon.aim_seconds = 0.8F;
            guard.weapon.cooldown_seconds = 0.514F;
            const auto bytes = Access::EncodeTacticalWorldSnapshotBlob(advanced);
            auto loaded = initial;
            Check(advanced.active_checkpoint_mask == 1U && bytes &&
                      Access::ApplyTacticalWorldSnapshotBlob(*bytes, loaded) &&
                      loaded.mission_checkpoint == advanced.mission_checkpoint &&
                      loaded.mounted_aim == advanced.mounted_aim &&
                      loaded.triggers == advanced.triggers && loaded.npcs == advanced.npcs &&
                      world.RestoreCheckpoint(session, loaded) &&
                      world.active_objective_stage_label() == "NEUTRALIZE",
                "disk mission graph and triggered zone restore before the first tick");
            if (bytes && !bytes->empty())
            {
                auto truncated = *bytes;
                truncated.pop_back();
                const auto prior = loaded;
                Check(!Access::ApplyTacticalWorldSnapshotBlob(truncated, loaded) && loaded == prior,
                    "truncated mounted view and mission data cannot replace a valid snapshot");

                // OOTAC01 has a 78-byte header through item_count, 16 bytes per
                // item, a count, and a 20-byte base record for our one guard.
                const std::size_t count_at = 78U + 16U * advanced.loadout.count;
                const std::size_t id_at = count_at + 4U + 20U;
                constexpr std::size_t extension_size = 66U;
                Check(bytes->size() >= id_at + extension_size && (*bytes)[8] == std::byte{3},
                    "mounted slots write the v3 NPC extension");
                if (bytes->size() >= id_at + extension_size)
                {
                    for (const auto offset : {count_at, id_at, id_at + 16U})
                    {
                        auto corrupt = *bytes;
                        corrupt[offset] = std::byte{255};
                        Check(!Access::ApplyTacticalWorldSnapshotBlob(corrupt, loaded) &&
                                  loaded == prior,
                            "invalid NPC count, ID or grounded flag cannot alter a snapshot");
                    }
                    // Strip the single extension to reconstruct the v2 wire layout.
                    auto v2 = *bytes;
                    v2[8] = std::byte{2};
                    v2.erase(v2.begin() + static_cast<std::ptrdiff_t>(id_at),
                        v2.begin() + static_cast<std::ptrdiff_t>(id_at + extension_size));
                    auto fresh = initial;
                    Check(Access::ApplyTacticalWorldSnapshotBlob(v2, fresh) &&
                              Access::ApplyTacticalWorldSnapshotBlob(v2, loaded) &&
                              loaded.npcs == fresh.npcs && loaded.npcs.front().patrol_to_b &&
                              loaded.npcs.front().weapon.cooldown_seconds == 0.0F &&
                              loaded.mounted_aim == advanced.mounted_aim &&
                              loaded.mission_checkpoint == advanced.mission_checkpoint,
                        "v2 restores graph and view without inheriting live patrol or weapon state");
                }
            }
            auto covered = advanced;
            auto& sentry = covered.npcs.front();
            sentry.cover_box_index = 0;
            sentry.in_cover = true;
            sentry.peeking_from_cover = true;
            sentry.cover_cycle_seconds = 0.25F;
            sentry.burst_shots_remaining = 1U;
            const auto cover_bytes = Access::EncodeTacticalWorldSnapshotBlob(covered);
            Check(cover_bytes && Access::ApplyTacticalWorldSnapshotBlob(*cover_bytes, loaded) &&
                      loaded.npcs == covered.npcs && !world.RestoreCheckpoint(session, loaded),
                "NPC cover and burst survive disk, but the destination must contain that cover");
            sentry.weapon.cooldown_seconds = -1.0F;
            Check(!Access::EncodeTacticalWorldSnapshotBlob(covered),
                "invalid NPC timers cannot enter a mounted save");
            advanced.mounted_aim = std::array<float, 3>{0, 0, 0};
            Check(!Access::EncodeTacticalWorldSnapshotBlob(advanced),
                "zero-length mounted view is rejected");
            auto legacy = initial;
            Check(world.RestoreLegacyObjectives(legacy, 1U) &&
                      legacy.triggers.front().triggered && legacy.active_checkpoint_mask == 1U &&
                      world.RestoreLegacyObjectives(legacy, 0U) &&
                      !legacy.triggers.front().triggered && legacy.active_checkpoint_mask == 0U &&
                      !world.RestoreLegacyObjectives(legacy, 2U),
                "legacy masks advance or rewind triggers and reject missing prerequisite bits");
        }

        // Verify OOTAC01 optional Wave 30 telemetry tail round-trip + fail-closed validation.
        omega::app::TacticalWorldSnapshot tel_src{};
        tel_src.health.hitpoints = 76.0F;
        tel_src.health.alive = true;
        tel_src.player_armor = 85U;
        tel_src.danger_level = 0.4F;
        tel_src.fire_cooldown_seconds = 0.11F;
        tel_src.shots_hit = 9U;
        tel_src.npcs_neutralized = 4U;
        tel_src.total_damage_taken = 31.5F;
        const auto tel_blob = Access::EncodeTacticalWorldSnapshotBlob(tel_src);
        omega::app::TacticalWorldSnapshot tel_dst{};
        Check(tel_blob.has_value() &&
                  Access::ApplyTacticalWorldSnapshotBlob(*tel_blob, tel_dst) &&
                  std::fabs(tel_dst.fire_cooldown_seconds - 0.11F) < 1.0e-5F &&
                  tel_dst.shots_hit == 9U &&
                  tel_dst.npcs_neutralized == 4U &&
                  std::fabs(tel_dst.total_damage_taken - 31.5F) < 1.0e-4F,
            "Wave 30 OOTAC01 snapshot round-trips combat telemetry tail cleanly");

        // Regression check (Pass 2):
        // (a) Reloading a save where an NPC was defeated while the live world currently has that
        //     NPC in active INL: cover must clear all 5 NPC cover/burst fields and pass
        //     TacticalMissionWorld::RestoreCheckpoint without tripping IsValidNpcEntry.
        // (b) Reloading a zero-telemetry (8-byte tail) or legacy v1 (0-byte tail) snapshot onto a
        //     dirty live snapshot must reset omitted telemetry/armor/danger fields to clean defaults.
        {
            omega::app::TacticalGameplaySession reg_sess{};
            reg_sess.Initialize({0.0F, 0.0F, 0.0F});
            omega::app::TacticalMissionWorld reg_world{};
            reg_world.AddPatrolNpc({0.0F, 12.0F, 0.0F}, {0.0F, 18.0F, 0.0F}, 100.0F);
            reg_world.ConfigureDefaultMissionGraph({0.0F, 8.0F, 0.0F}, {0.0F, 24.0F, 0.0F});

            // Save snapshot: NPC defeated, zero combat telemetry (omits 16-byte Wave 30 tail).
            omega::app::TacticalWorldSnapshot saved_snap = reg_world.CaptureCheckpoint(reg_sess);
            Check(!saved_snap.npcs.empty(), "regression world captures 1 patrol NPC");
            if (!saved_snap.npcs.empty())
            {
                saved_snap.npcs[0U].health.hitpoints = 0.0F;
                saved_snap.npcs[0U].health.alive = false;
                saved_snap.npcs[0U].defeated = true;
            }
            saved_snap.player_armor = 72U;
            saved_snap.danger_level = 0.35F;
            saved_snap.fire_cooldown_seconds = 0.0F;
            saved_snap.shots_hit = 0U;
            saved_snap.npcs_neutralized = 0U;
            saved_snap.total_damage_taken = 0.0F;
            const auto zero_tel_blob = Access::EncodeTacticalWorldSnapshotBlob(saved_snap);
            Check(zero_tel_blob.has_value() && zero_tel_blob->size() > 8U,
                "zero-telemetry defeated-NPC snapshot encodes cleanly with 8-byte Wave 29 tail");
            if (zero_tel_blob)
            {
                // Dirty live snapshot: NPC currently alive & peeking in cover + non-zero live telemetry!
                omega::app::TacticalWorldSnapshot dirty_live = reg_world.CaptureCheckpoint(reg_sess);
                if (!dirty_live.npcs.empty())
                {
                    dirty_live.npcs[0U].cover_box_index = 0;
                    dirty_live.npcs[0U].in_cover = true;
                    dirty_live.npcs[0U].peeking_from_cover = true;
                    dirty_live.npcs[0U].cover_cycle_seconds = 1.65F;
                    dirty_live.npcs[0U].burst_shots_remaining = 2U;
                }
                dirty_live.player_armor = 15U;
                dirty_live.danger_level = 0.92F;
                dirty_live.fire_cooldown_seconds = 0.22F;
                dirty_live.shots_hit = 14U;
                dirty_live.npcs_neutralized = 3U;
                dirty_live.total_damage_taken = 58.0F;

                Check(Access::ApplyTacticalWorldSnapshotBlob(*zero_tel_blob, dirty_live) &&
                          !dirty_live.npcs.empty() &&
                          dirty_live.npcs[0U].defeated &&
                          dirty_live.npcs[0U].cover_box_index == -1 &&
                          !dirty_live.npcs[0U].in_cover &&
                          !dirty_live.npcs[0U].peeking_from_cover &&
                          dirty_live.npcs[0U].cover_cycle_seconds == 0.0F &&
                          dirty_live.npcs[0U].burst_shots_remaining == 0U &&
                          dirty_live.player_armor == 72U &&
                          std::fabs(dirty_live.danger_level - 0.35F) < 1.0e-5F &&
                          dirty_live.fire_cooldown_seconds == 0.0F &&
                          dirty_live.shots_hit == 0U &&
                          dirty_live.npcs_neutralized == 0U &&
                          dirty_live.total_damage_taken == 0.0F &&
                          reg_world.RestoreCheckpoint(reg_sess, dirty_live),
                    "ApplyTacticalWorldSnapshotBlob clears stale NPC cover & stale live telemetry and passes RestoreCheckpoint");

                // Legacy v1 blob (0-byte tail) onto dirty live snapshot must also reset armor=100, danger=0, telemetry=0.
                const std::vector<std::byte> legacy_v1(
                    zero_tel_blob->begin(), zero_tel_blob->end() - 8);
                dirty_live.player_armor = 19U;
                dirty_live.danger_level = 0.88F;
                dirty_live.fire_cooldown_seconds = 0.19F;
                dirty_live.shots_hit = 11U;
                dirty_live.npcs_neutralized = 2U;
                dirty_live.total_damage_taken = 42.0F;
                Check(Access::ApplyTacticalWorldSnapshotBlob(legacy_v1, dirty_live) &&
                          dirty_live.player_armor == omega::app::kMaxMissionPlayerArmor &&
                          dirty_live.danger_level == 0.0F &&
                          dirty_live.fire_cooldown_seconds == 0.0F &&
                          dirty_live.shots_hit == 0U &&
                          dirty_live.npcs_neutralized == 0U &&
                          dirty_live.total_damage_taken == 0.0F &&
                          reg_world.RestoreCheckpoint(reg_sess, dirty_live),
                    "legacy v1 OOTAC01 blob resets stale live armor, danger, and Wave 30 telemetry cleanly");
            }
        }
    }

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap = [&](const SDL_Scancode key) {
        return PushKey(key, true) && step_one() && PushKey(key, false) && step_one();
    };

    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // Fire weapon & switch slot -> exercises .BNK audio cues and cadence cooldown!
        const std::uint64_t audio_before = Access::NonSandboxAudioEnqueued(app);
        Check(tap(SDL_SCANCODE_F) && tap(SDL_SCANCODE_2) && tap(SDL_SCANCODE_1) &&
                  Access::NonSandboxAudioEnqueued(app) > audio_before,
            "Wave 30 firing and switching weapon slots enqueues .BNK combat & UI switch audio cues");

        // 3. Track A: Modular (body, head) cycling in CreateAgent + live 3D head swap + OOSLOT02 round-trip!
        Check(Access::ExerciseModularCreateAgentShortcutsAndTurntable(app, tap),
            "Wave 30 CreateAgent Q/E body & R/H head shortcuts swap modular 3D turntable parts with 0 leaks");

        const std::uint32_t base_tris = app.NonSandboxIsoActorTriangles();
        const std::uint32_t packed_b0_h1 = omega::content::PackAgentVariant(0U, 1U);
        Check(app.ApplyPlayerAgentVariantLive(packed_b0_h1) &&
                  app.active_agent_variant_index() == packed_b0_h1 &&
                  app.NonSandboxIsoActorTriangles() != base_tris,
            "Wave 30 ApplyPlayerAgentVariantLive(body=0, head=1) swaps live in-mission head geometry");

        // Open F8 PcSaveSlotsPanel, step body right -> (body=1, head=1), verify upper head byte preserved!
        Check(tap(SDL_SCANCODE_F8) && app.save_slots_panel_open(),
            "Wave 30 F8 opens PcSaveSlotsPanel");
        Check(tap(SDL_SCANCODE_RIGHT) &&
                  omega::content::UnpackAgentBodyVariant(app.active_agent_variant_index()) == 1U &&
                  omega::content::UnpackAgentHeadVariant(app.active_agent_variant_index()) == 1U,
            "Wave 30 PcSaveSlotsPanel L/R body step preserves packed upper head byte (head=1)");
        Check(tap(SDL_SCANCODE_ESCAPE) && !app.save_slots_panel_open(),
            "Wave 30 ESC closes PcSaveSlotsPanel");

        const std::uint32_t saved_modular = app.active_agent_variant_index();
        Check(app.SaveToPcSlot(5U, "MODULAR_OP").has_value(),
            "Wave 30 SaveToPcSlot persists packed modular (body=1, head=1) variant to Slot 6");
        Check(app.ApplyPlayerAgentVariantLive(0U) && app.active_agent_variant_index() == 0U,
            "Wave 30 resets live variant to (0, 0) before OOSLOT02 reload");
        Check(app.LoadFromPcSlot(5U).has_value() &&
                  app.active_agent_variant_index() == saved_modular &&
                  omega::content::UnpackAgentBodyVariant(app.active_agent_variant_index()) == 1U &&
                  omega::content::UnpackAgentHeadVariant(app.active_agent_variant_index()) == 1U,
            "Wave 30 LoadFromPcSlot restores full packed modular (body=1, head=1) from OOSLOT02 without truncation");

        // 4. Track C: IPCA PcDebriefPanel lazy allocation, alpha_blend=true presentation over live 3D,
        //    R replay,ENTER next-mission advance, ESC close to front-end, and 0-leak GPU release!
        const std::size_t baseline_tex = Access::HostGpuSnapshot(app).textures.resident_slots;
        const std::size_t live_3d_cmds = Access::ActiveMeshDrawList(app).commands().size();
        Check(!app.non_sandbox_debrief_open() && !app.pc_debrief_panel_active() && live_3d_cmds > 0U,
            "Wave 30 PcDebriefPanel is unallocated (0 startup GPU overhead) before mission completion");

        Access::TriggerNonSandboxDebrief(app);
        const auto debrief_px = Access::PcDebriefPixels(app);
        Check(app.non_sandbox_debrief_open() &&
                  app.pc_debrief_panel_active() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == baseline_tex + 1U &&
                  Access::ActiveFrontEndDrawCommandCount(app) == 1U &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].alpha_blend &&
                  Access::ActiveFrontEndDrawList(app).commands()[0U].filter_mode ==
                      omega::runtime::RenderTextureFilterMode::Linear &&
                  Access::ActiveMeshDrawList(app).commands().size() == live_3d_cmds &&
                  debrief_px.size() == 640U * 448U * 4U &&
                  debrief_px[3U] < 255U,
            "Wave 30 mission completion lazily allocates 640x448 translucent IPCA PcDebriefPanel with alpha_blend=true over live 3D");

        // Press R during debrief -> replays MINSK cleanly and immediately frees debrief GPU texture!
        Check(tap(SDL_SCANCODE_R) &&
                  Access::NonSandboxActiveLevelCode(app) == "MINSK" &&
                  !app.non_sandbox_debrief_open() &&
                  !app.pc_debrief_panel_active() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == baseline_tex,
            "Wave 30 R during debrief replays current level cleanly and releases PcDebriefPanel with 0 texture leaks");

        // Trigger debrief again -> press ENTER -> advances MINSK -> ITALY and frees debrief GPU texture!
        Access::TriggerNonSandboxDebrief(app);
        Check(app.pc_debrief_panel_active(),
            "Wave 30 PcDebriefPanel re-opens cleanly for ENTER advance check");
        Check(tap(SDL_SCANCODE_RETURN) &&
                  Access::NonSandboxActiveLevelCode(app) == "ITALY" &&
                  !app.non_sandbox_debrief_open() &&
                  !app.pc_debrief_panel_active(),
            "Wave 30 ENTER during debrief advances MINSK -> ITALY and releases PcDebriefPanel");

        // Trigger debrief on ITALY -> press ESC -> closes debrief to front-end and frees debrief GPU texture!
        const std::size_t italy_baseline_tex = Access::HostGpuSnapshot(app).textures.resident_slots;
        Access::TriggerNonSandboxDebrief(app);
        Check(app.pc_debrief_panel_active() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == italy_baseline_tex + 1U,
            "Wave 30 PcDebriefPanel allocates +1 texture on ITALY debrief");
        Check(tap(SDL_SCANCODE_ESCAPE) &&
                  !app.non_sandbox_debrief_open() &&
                  !app.pc_debrief_panel_active() &&
                  app.front_end_state().mode != omega::app::FrontEndMode::DiagnosticPlay &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == italy_baseline_tex,
            "Wave 30 ESC during debrief returns to front-end and releases PcDebriefPanel with 0 texture leaks");
    }

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 30 teardown releases all GPU meshes with zero leaks");
}

class ScopedProcessEnvVar final
{
public:
    ScopedProcessEnvVar(const char* const name, const char* const value) noexcept
        : name_(name != nullptr ? name : "")
    {
        if (name_.empty())
            return;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
        if (const char* const cur = std::getenv(name_.c_str()))
            prior_.emplace(cur);
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        SetRaw(value);
    }

    ~ScopedProcessEnvVar() noexcept
    {
        if (!name_.empty())
            SetRaw(prior_.has_value() ? prior_->c_str() : nullptr);
    }

    ScopedProcessEnvVar(const ScopedProcessEnvVar&) = delete;
    ScopedProcessEnvVar& operator=(const ScopedProcessEnvVar&) = delete;

private:
    void SetRaw(const char* const value) const noexcept
    {
#if defined(_WIN32)
        static_cast<void>(_putenv_s(name_.c_str(), value != nullptr ? value : ""));
#else
        if (value != nullptr && value[0] != '\0')
            static_cast<void>(setenv(name_.c_str(), value, 1));
        else
            static_cast<void>(unsetenv(name_.c_str()));
#endif
    }

    std::string name_{};
    std::optional<std::string> prior_{};
};

void TestWave30LowAlphaConePreservationAndIpcaPreviewSeam(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // 1. Low-opacity PS2 CLUT ramp (max_alpha == 40 < 64, white-to-black cone gradient)
    //    MUST preserve 0..40 alpha and remain AlphaBlend (not clobbered to 255 / OpaqueCutout),
    //    while all-zero alpha (max_alpha == 0) non-blank RGB still rescues to 255 and blank
    //    all-zero layers stay suppressed.
    const auto make_indexed8_cone_storage =
        [](const bool zero_alpha, const bool zero_rgb) -> omega::asset::TextureStorageIR {
        omega::asset::TexturePaletteStorageIR pal{};
        pal.width = 16U;
        pal.height = 16U;
        pal.entries.resize(256U,
            std::array<std::byte, 4U>{std::byte{0U}, std::byte{0U}, std::byte{0U}, std::byte{0U}});
        // Entries 0..3 stay unswapped under Ps2Csm1BlockSwap:
        // raw PS2 GS alphas 20, 18, 10, 0 -> Ps2GsDoubleClamped RGBA8 alphas 40, 36, 20, 0.
        const std::array<std::uint8_t, 4U> lumas{{238U, 160U, 64U, 0U}};
        const std::array<std::uint8_t, 4U> raw_alphas{{20U, 18U, 10U, 0U}};
        for (std::size_t i = 0U; i < 4U; ++i)
        {
            const std::uint8_t luma = zero_rgb ? 0U : lumas[i];
            const std::uint8_t raw_a = zero_alpha ? 0U : raw_alphas[i];
            pal.entries[i] = {
                static_cast<std::byte>(luma),
                static_cast<std::byte>(luma),
                static_cast<std::byte>(luma),
                static_cast<std::byte>(raw_a),
            };
        }

        omega::asset::TextureStoragePlaneIR base_plane{};
        base_plane.width = 4U;
        base_plane.height = 4U;
        base_plane.element_encoding = omega::asset::TextureTransferElementEncoding::Packed8;
        base_plane.bytes.resize(16U);
        for (std::size_t y = 0U; y < 4U; ++y)
        {
            for (std::size_t x = 0U; x < 4U; ++x)
                base_plane.bytes[y * 4U + x] = static_cast<std::byte>(y);
        }

        omega::asset::TextureStoragePlaneIR mip_plane{};
        mip_plane.width = 2U;
        mip_plane.height = 2U;
        mip_plane.element_encoding = omega::asset::TextureTransferElementEncoding::Packed8;
        mip_plane.bytes = {std::byte{0U}, std::byte{1U}, std::byte{2U}, std::byte{3U}};

        omega::asset::TextureStorageBlockIR block{};
        block.planes.push_back(std::move(base_plane));
        block.planes.push_back(std::move(mip_plane));
        block.palette = std::move(pal);

        omega::asset::TextureStorageIR storage{};
        storage.width = 4U;
        storage.height = 4U;
        storage.sample_encoding = omega::asset::TextureSampleEncoding::Indexed8;
        storage.blocks.push_back(std::move(block));
        return storage;
    };

    {
        const auto soft_cone =
            Access::ExpandSandboxTextureRgba8(make_indexed8_cone_storage(false, false), true);
        Check(soft_cone.has_value() && soft_cone->rgba8_pixels.size() == 64U,
            "low-alpha volumetric cone Indexed8 texture expands cleanly");
        if (soft_cone)
        {
            std::uint8_t min_a = 255U;
            std::uint8_t max_a = 0U;
            for (std::size_t a = 3U; a < soft_cone->rgba8_pixels.size(); a += 4U)
            {
                min_a = std::min(min_a, soft_cone->rgba8_pixels[a]);
                max_a = std::max(max_a, soft_cone->rgba8_pixels[a]);
            }
            const auto resolved = omega::content::ResolveEffectiveVumBlendHint(
                omega::retail::VumBlendHint::AlphaBlend, &*soft_cone);
            Check(min_a == 0U && max_a == 40U &&
                      soft_cone->rgba8_pixels[3U] == 40U &&
                      soft_cone->rgba8_pixels[19U] == 36U &&
                      soft_cone->rgba8_pixels[35U] == 20U &&
                      soft_cone->rgba8_pixels[51U] == 0U &&
                      !omega::content::IsOpaqueOrBinaryCutoutRgba8Texture(*soft_cone) &&
                      resolved == omega::retail::VumBlendHint::AlphaBlend,
                "soft translucent max_alpha==40 PS2 CLUT cone preserves 0..40 alpha and stays AlphaBlend");
        }

        const auto zero_alpha_rescued =
            Access::ExpandSandboxTextureRgba8(make_indexed8_cone_storage(true, false), true);
        Check(zero_alpha_rescued.has_value() && zero_alpha_rescued->rgba8_pixels.size() == 64U,
            "all-zero-alpha non-blank Indexed8 texture expands cleanly");
        if (zero_alpha_rescued)
        {
            bool all_opaque = true;
            for (std::size_t a = 3U; a < zero_alpha_rescued->rgba8_pixels.size(); a += 4U)
                all_opaque = all_opaque && (zero_alpha_rescued->rgba8_pixels[a] == 255U);
            const auto resolved = omega::content::ResolveEffectiveVumBlendHint(
                omega::retail::VumBlendHint::AlphaBlend, &*zero_alpha_rescued);
            Check(all_opaque && resolved == omega::retail::VumBlendHint::OpaqueCutout,
                "all-zero max_alpha==0 non-blank texture still rescues alpha to 255 and promotes to OpaqueCutout");
        }

        const auto blank_layer =
            Access::ExpandSandboxTextureRgba8(make_indexed8_cone_storage(true, true), true);
        Check(!blank_layer.has_value(),
            "completely blank RGB==0 alpha==0 mounted layer stays marked blank_layer");
    }

    // 2. DeveloperDiagnostics-gated OPENOMEGA_PREVIEW_IPCA_VIEW seam:
    using Mode = omega::app::OmegaApp::IpcaPreviewViewMode;
    static_assert(omega::app::OmegaApp::ParseIpcaPreviewViewSpec("") == Mode::None);
    static_assert(omega::app::OmegaApp::ParseIpcaPreviewViewSpec("tactical_title") ==
                  Mode::TacticalTitle);
    static_assert(omega::app::OmegaApp::ParseIpcaPreviewViewSpec("tactical_briefing") ==
                  Mode::TacticalBriefing);
    static_assert(omega::app::OmegaApp::ParseIpcaPreviewViewSpec("debrief") == Mode::Debrief);
    static_assert(omega::app::OmegaApp::ParseIpcaPreviewViewSpec("level_details") ==
                  Mode::LevelDetails);
    static_assert(omega::app::OmegaApp::ParseIpcaPreviewViewSpec("movies") == Mode::Movies);
    static_assert(omega::app::OmegaApp::ParseIpcaPreviewViewSpec("unknown_view") == Mode::None);

    // 2a. tactical_title & level_details lazy 960x540 / 640x448 Linear preview + 0-leak teardown.
    {
        const ScopedProcessEnvVar env_guard("OPENOMEGA_PREVIEW_IPCA_VIEW", "tactical_title");
        auto cfg = omega::runtime::ParseConfigText("");
        Check(cfg.has_value(), "IPCA preview title config parses");
        if (cfg)
        {
            auto created = Access::CreateNonSandbox(
                std::move(*cfg), settings, omega::runtime::ContentStartupState{});
            Check(created.has_value(), "IPCA preview title app boots cleanly");
            if (created)
            {
                auto app = std::move(*created);
                const std::size_t base_tex = Access::HostGpuSnapshot(app).textures.resident_slots;
                Check(!app.ipca_preview_panel_active(),
                    "IPCA preview panel is lazily unallocated before first rendered frame");
                Check(app.Run(1).has_value() &&
                          app.ipca_preview_panel_active() &&
                          Access::IpcaPreviewDimensions(app) ==
                              std::pair<std::uint32_t, std::uint32_t>{960U, 540U} &&
                          Access::HostGpuSnapshot(app).textures.resident_slots == base_tex + 1U &&
                          Access::ActiveFrontEndDrawCommandCount(app) == 1U &&
                          Access::ActiveFrontEndDrawList(app).commands()[0U].filter_mode ==
                              omega::runtime::RenderTextureFilterMode::Linear &&
                          !Access::ActiveFrontEndDrawList(app).commands()[0U].alpha_blend &&
                          Access::ActiveMeshDrawList(app).commands().empty(),
                    "OPENOMEGA_PREVIEW_IPCA_VIEW=tactical_title uploads 960x540 Linear full-screen preview");
                Access::ReleaseDiagnosticScene(app);
                Check(!app.ipca_preview_panel_active() &&
                          Access::HostGpuSnapshot(app).textures.resident_slots == base_tex,
                    "ReleaseDiagnosticScene frees lazy 960x540 IPCA preview texture with 0 leaks");
            }
        }
    }

    // 2b. debrief on mounted non-sandbox textured level scene opens PcDebriefPanel (alpha_blend=true)
    //     directly over the live 3D scene and tears down with 0 leaks.
    {
        const std::filesystem::path root = work_dir / "wave30_ipca_preview_debrief_root";
        Check(WriteMountedRootHeader(root) &&
                  WriteMountedLevel(root, "MINSK", 2U, true, false) &&
                  WriteMountedLevel(root, "ITALY", 2U, true, false),
            "IPCA debrief preview 2-level fixture writes cleanly");
        const ScopedProcessEnvVar env_guard("OPENOMEGA_PREVIEW_IPCA_VIEW", "debrief");
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(started.has_value() && cfg.has_value(),
            "IPCA debrief preview content starts cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateNonSandbox(
                std::move(*cfg), settings, std::move(*started));
            Check(created.has_value(), "IPCA debrief preview app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                const std::size_t base_tex = Access::HostGpuSnapshot(app).textures.resident_slots;
                Check(app.non_sandbox_debrief_open() && !app.pc_debrief_panel_active(),
                    "OPENOMEGA_PREVIEW_IPCA_VIEW=debrief opens non-sandbox debrief with lazy texture before Run");
                Check(app.Run(1).has_value() &&
                          app.front_end_state().mode == omega::app::FrontEndMode::DiagnosticPlay &&
                          app.pc_debrief_panel_active() &&
                          !app.ipca_preview_panel_active() &&
                          Access::HostGpuSnapshot(app).textures.resident_slots == base_tex + 1U &&
                          Access::ActiveFrontEndDrawCommandCount(app) == 1U &&
                          Access::ActiveFrontEndDrawList(app).commands()[0U].alpha_blend &&
                          !Access::ActiveMeshDrawList(app).commands().empty(),
                    "OPENOMEGA_PREVIEW_IPCA_VIEW=debrief composites translucent 640x448 PcDebriefPanel over live 3D scene");
                Access::ReleaseDiagnosticScene(app);
                Check(!app.pc_debrief_panel_active() &&
                          Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "OPENOMEGA_PREVIEW_IPCA_VIEW=debrief teardown releases all GPU resources with 0 leaks");
            }
        }

        // Also verify level_details & movies on mounted content lazily upload 640x448 and release cleanly.
        for (const char* const view_name : {"level_details", "movies"})
        {
            const ScopedProcessEnvVar sub_env("OPENOMEGA_PREVIEW_IPCA_VIEW", view_name);
            auto sub_started = omega::runtime::StartContent(opts);
            auto sub_cfg = omega::runtime::ParseConfigText("");
            Check(sub_started.has_value() && sub_cfg.has_value(),
                "IPCA 640x448 preview startup and config parse succeed");
            if (sub_started && sub_cfg)
            {
                auto sub_created = Access::CreateNonSandbox(
                    std::move(*sub_cfg), settings, std::move(*sub_started));
                Check(sub_created.has_value(), "IPCA 640x448 preview app creates cleanly");
                if (sub_created)
                {
                    auto app = std::move(*sub_created);
                    const std::size_t base_tex =
                        Access::HostGpuSnapshot(app).textures.resident_slots;
                    Check(app.Run(1).has_value() &&
                              app.ipca_preview_panel_active() &&
                              Access::IpcaPreviewDimensions(app) ==
                                  std::pair<std::uint32_t, std::uint32_t>{640U, 448U} &&
                              Access::HostGpuSnapshot(app).textures.resident_slots ==
                                  base_tex + 1U &&
                              Access::ActiveMeshDrawList(app).commands().empty(),
                        "OPENOMEGA_PREVIEW_IPCA_VIEW uploads 640x448 level_details/movies preview");
                    Access::ReleaseDiagnosticScene(app);
                    Check(!app.ipca_preview_panel_active() &&
                              Access::HostMeshSnapshot(app).resident_slots == 0U,
                        "OPENOMEGA_PREVIEW_IPCA_VIEW 640x448 preview tears down with 0 leaks");
                }
            }
        }
    }
}

[[nodiscard]] std::vector<std::byte> MakeVumGlassOrReflectiveUsn1(
    const std::string_view base_tex_name,
    const std::optional<std::string_view> refl_tex_name,
    const float min_x, const float max_x, const float min_y, const float max_y,
    const std::uint32_t pass0_alpha_low, const std::uint32_t pass0_fix,
    const std::uint32_t pass1_alpha_low, const std::uint32_t pass1_fix)
{
    constexpr std::string_view kUnusedName = "UNUSED.TGA";
    std::size_t raw_names_bytes = (kUnusedName.size() + 1U) + (base_tex_name.size() + 1U);
    if (refl_tex_name.has_value())
        raw_names_bytes += refl_tex_name->size() + 1U;
    const std::uint32_t name_count = refl_tex_name.has_value() ? 3U : 2U;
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
    const std::uint32_t payload_b = payload_a + 256U;

    auto append_vif_code = [](std::vector<std::byte>& out,
                              const std::uint8_t cmd,
                              const std::uint8_t num,
                              const std::uint16_t immediate) {
        out.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(immediate & 0xFFU)));
        out.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((immediate >> 8U) & 0xFFU)));
        out.push_back(static_cast<std::byte>(num));
        out.push_back(static_cast<std::byte>(cmd));
    };
    auto append_u16 = [](std::vector<std::byte>& out, const std::uint16_t value) {
        out.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(value & 0xFFU)));
        out.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((value >> 8U) & 0xFFU)));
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

    append_vif_code(final_payload, 0x6CU, 6U, 0U);
    AppendF32(final_payload, min_x);
    AppendF32(final_payload, min_y);
    AppendF32(final_payload, 0.0F);
    AppendF32(final_payload, 1.0F);
    AppendF32(final_payload, max_x);
    AppendF32(final_payload, max_y);
    AppendF32(final_payload, 1.0F);
    AppendF32(final_payload, 1.0F);
    for (int slot = 0; slot < 12; ++slot)
        AppendU32(final_payload, 2U);
    AppendU32(final_payload, 0x8004U);
    AppendU32(final_payload, (std::uint32_t{1U} << 21U) | (std::uint32_t{1U} << 20U));
    AppendU32(final_payload, 0U);
    AppendU32(final_payload, 0U);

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
    final_payload.resize(final_payload.size() + 32U, std::byte{0U});

    const std::uint32_t primary_end =
        payload_b + static_cast<std::uint32_t>(final_payload.size());
    std::vector<std::byte> bytes(primary_end + 16U, std::byte{0U});
    WriteText(bytes, 0U, "VUMS");
    WriteU32(bytes, 4U, 2U);
    WriteU32(bytes, 12U, 3U);
    WriteU32(bytes, 16U, 1U);
    WriteU32(bytes, 20U, name_count);
    WriteU32(bytes, 24U, 2U);
    WriteU32(bytes, 28U, 1U);
    WriteU32(bytes, 80U, names_end);
    WriteU32(bytes, 84U, materials_end);
    WriteU32(bytes, 88U, primary_end);
    WriteU32(bytes, 92U, payload_a);
    WriteU32(bytes, 96U, payload_b);

    std::size_t name_cursor = 112U;
    WriteText(bytes, name_cursor, kUnusedName);
    name_cursor += kUnusedName.size() + 1U;
    WriteText(bytes, name_cursor, base_tex_name);
    name_cursor += base_tex_name.size() + 1U;
    if (refl_tex_name.has_value())
        WriteText(bytes, name_cursor, *refl_tex_name);

    constexpr std::uint32_t kInactive = 0xFFFFFFFFU;
    WriteText(bytes, first_material, "MTRL");
    WriteU32(bytes, first_material + 56U, 0U);
    WriteU32(bytes, first_material + 60U, kInactive);
    WriteU32(bytes, first_material + 64U, kInactive);
    WriteU32(bytes, first_material + 68U, kInactive);
    WriteU32(bytes, first_material + 72U, 2U);
    WriteU32(bytes, first_material + 76U, kInactive);
    WriteU32(bytes, first_material + 80U, kInactive);
    WriteU32(bytes, first_material + 84U, kInactive);
    WriteU32(bytes, first_material + 88U, 1U);

    WriteText(bytes, second_material, "MTRL");
    WriteU32(bytes, second_material + 56U, 1U);
    WriteU32(bytes, second_material + 60U, refl_tex_name.has_value() ? 2U : kInactive);
    WriteU32(bytes, second_material + 64U, kInactive);
    WriteU32(bytes, second_material + 68U, kInactive);
    WriteU32(bytes, second_material + 72U, 2U);
    WriteU32(bytes, second_material + 76U, refl_tex_name.has_value() ? 11U : kInactive);
    WriteU32(bytes, second_material + 80U, kInactive);
    WriteU32(bytes, second_material + 84U, kInactive);
    WriteU32(bytes, second_material + 88U, refl_tex_name.has_value() ? 2U : 1U);

    WriteU32(bytes, metadata_t + 8U, metadata_q);
    WriteU32(bytes, metadata_t + 12U, 1U);
    WriteU32(bytes, metadata_q + 4U, payload_a);
    if (pass0_alpha_low != 0U)
    {
        WriteU32(bytes, payload_a + 0x20U, pass0_alpha_low);
        WriteU32(bytes, payload_a + 0x24U, pass0_fix);
        WriteU32(bytes, payload_a + 0x28U, 0x42U);
        WriteU32(bytes, payload_a + 0x2CU, 0U);
    }
    if (pass1_alpha_low != 0U)
    {
        WriteU32(bytes, payload_a + 0x30U, pass1_alpha_low);
        WriteU32(bytes, payload_a + 0x34U, pass1_fix);
        WriteU32(bytes, payload_a + 0x38U, 0x42U);
        WriteU32(bytes, payload_a + 0x3CU, 0U);
    }
    WriteU32(bytes, payload_a + 0x74U, payload_b + 16U);
    WriteU32(bytes, metadata_q + 12U, primary_end - 28U);
    WriteU32(bytes, metadata_p, primary_end - 24U);
    WriteU32(bytes, payload_a + 0xF4U, primary_end - 16U);
    WriteU32(bytes, metadata_p + 8U, primary_end - 8U);
    WriteU32(bytes, metadata_p + 12U, primary_end - 4U);
    std::copy(final_payload.begin(), final_payload.end(),
        bytes.begin() + static_cast<std::ptrdiff_t>(payload_b));
    std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(primary_end), bytes.end(),
        std::byte{0xA5U});
    return bytes;
}

void TestCreateAgentFraming()
{
    using Frame = omega::app::CreateAgentFraming;
    using Point = omega::asset::Float3IR;
    Frame empty;
    Check(!empty.Projection(), "empty preview has no projection");
    Check(!empty.Include(std::array{Point{Frame::kDistance, 0.0F, 1.0F}}),
        "a pose reaching the eye is rejected");
    Frame invalid;
    Check(!invalid.Include(std::array{Point{0.0F, 0.0F, std::numeric_limits<float>::infinity()}}),
        "nonfinite pose height cannot produce a preview");

    // Exercise tall, short and wide poses with an offset foot and head.
    for (const auto& pose : std::array{
             std::array{Point{0.35F, 0.15F, 0.0F}, Point{-0.15F, 0.0F, 5.25F},
                 Point{0.93F, 0.2F, 2.0F}},
             std::array{Point{0.3F, 0.1F, 0.0F}, Point{0.1F, -0.12F, 4.15F},
                 Point{-0.7F, 0.0F, 2.0F}},
             std::array{Point{0.5F, -0.4F, 0.0F}, Point{0.4F, -0.1F, 4.75F},
                 Point{-2.8F, 0.5F, 3.0F}}})
    {
        Frame fit;
        Check(fit.Include(std::span{pose}.first(1)) &&
                  fit.Include(std::span{pose}.subspan(1)), "preview includes multiple groups");
        const auto projection = fit.Projection();
        Check(projection.has_value(), "finite preview pose has a projection");
        if (!projection)
            continue;
        const auto& m = projection->row_major;
        Check(std::abs(320.0F * m[0] - 224.0F * m[5]) < 0.001F,
            "preview uses square pixels on the menu canvas");
        bool inside = true;
        float top = 448.0F;
        float bottom = 0.0F;
        float widest = 0.0F;
        for (int step = 0; step < 360; ++step)
        {
            const float angle = static_cast<float>(step) * (3.14159265F / 180.0F);
            const float c = std::cos(angle);
            const float s = std::sin(angle);
            for (const auto& p : pose)
            {
                const float x = c * p.x + s * p.y;
                const float depth = Frame::kDistance - s * p.x + c * p.y;
                const float px = 320.0F * (1.0F + m[2] + m[0] * x / depth);
                const float py = 224.0F * (1.0F - m[6] - m[5] * (p.z - Frame::kEyeHeight) / depth);
                const float clip_z = m[10] + m[11] / depth;
                inside &= omega::app::OmegaApp::CreateAgentTurntableRectContains(px, py) &&
                          clip_z > 0.0F && clip_z < 0.999F;
                top = std::min(top, py);
                bottom = std::max(bottom, py);
                widest = std::max(widest, std::abs(px - 448.0F));
            }
        }
        Check(inside && top >= 79.99F && bottom <= 404.01F && bottom >= 403.9F &&
                  widest <= 96.01F && (top < 80.1F || widest > 95.9F),
            "full yaw stays clear of labels and footer and uses the available height or width");
    }
}

void TestMountedDrawBudget()
{
    using namespace omega::app::mounted_draw;
    using Point = omega::asset::Float3IR;
    const auto opacity = [](Point feet, float height = 5.26F) {
        return ForegroundOpacity({0, 0, 5}, {0, 8, 3.2F}, feet, height);
    };
    Check(opacity({0, 2, 0}) < 0.1F && opacity({0, 2, 0}) > 0.0F &&
              opacity({1.35F, 2, 0}) > opacity({0, 2, 0}) &&
              opacity({1.35F, 2, 0}) < 1.0F && opacity({0, 7, 0}) < 1.0F,
        "a foreground actor fades gradually at the edge of the follow view");
    Check(opacity({0, 8, 0}) == 1.0F && opacity({0, 12, 0}) == 1.0F &&
              opacity({0, -2, 0}) == 1.0F && opacity({2, 2, 0}) == 1.0F &&
              opacity({0, 2, 8}) == 1.0F && opacity({0, 2, 0}, 2.0F) == 1.0F &&
              opacity({NAN, 2, 0}) == 1.0F && ForegroundOpacity({}, {}, {}, 5) == 1.0F,
        "actors outside the camera corridor and invalid views retain their material opacity");
    constexpr std::size_t capacity = omega::runtime::kMaximumRenderMeshDrawsPerFrame;
    constexpr std::size_t largest = std::numeric_limits<std::size_t>::max();
    Check(CanFitActor(capacity - 7U, 4U, true, 2U) &&
              CanFitActor(capacity - 6U, 4U, false, 2U) &&
              CanFitActor(0U, capacity, false, 0U),
        "a complete actor fits exactly when its parts, optional weapon and reserve fit");
    Check(!CanFitActor(capacity - 6U, 4U, true, 2U) &&
              !CanFitActor(capacity - 5U, 4U, false, 2U) &&
              CanFitActor(capacity - 4U, 4U, false, 0U) &&
              !CanFitActor(capacity - 4U, 4U, true, 0U),
        "an actor cannot consume reserved draws or leave its equipped weapon without room");
    Check(!CanFitActor(0U, 0U, false, 0U) &&
              !CanFitActor(0U, 0U, true, 0U) &&
              !CanFitActor(capacity, 1U, false, 0U) &&
              !CanFitActor(capacity + 1U, 1U, false, 0U) &&
              !CanFitActor(0U, 1U, false, capacity + 1U),
        "empty actors and draw counts beyond capacity are rejected");
    Check(!CanFitActor(largest, 1U, false, 0U) &&
              !CanFitActor(0U, largest, true, 0U) &&
              !CanFitActor(0U, 1U, false, largest) &&
              !CanFitActor(largest, largest, true, largest),
        "maximum-size inputs cannot wrap the actor capacity calculation");

    const std::array<Point, 4> points{{
        {-0.4F, 0.2F, 0.3F}, {0.6F, -0.5F, 0.8F},
        {0.1F, 0.7F, 0.2F}, {-0.2F, 0.1F, 0.4F},
    }};
    const auto measured = MeasureBatch(points);
    Check(measured.minimum == Point{-0.4F, -0.5F, 0.2F} &&
              measured.maximum == Point{0.6F, 0.7F, 0.8F},
        "batch bounds include each position across all three axes");
    const auto identity = omega::asset::kIdentityMatrix4x4IR;
    Check(Visible(measured, identity), "a measured actor wholly inside the clip volume remains visible");
    const BatchBounds centered{{-0.2F, -0.2F, 0.2F}, {0.2F, 0.2F, 0.8F}};
    for (const std::size_t axis : {0U, 1U, 2U})
    {
        for (const float direction : {-1.0F, 1.0F})
        {
            auto transform = identity;
            transform.row_major[axis * 4U + 3U] = 3.0F * direction;
            Check(!Visible(centered, transform),
                "an actor completely beyond any one of the six clip planes is culled");
        }
    }
    Check(Visible(BatchBounds{{0.8F, -0.2F, 0.2F}, {1.2F, 0.2F, 0.8F}}, identity) &&
              Visible(BatchBounds{{-0.2F, -0.2F, -0.1F}, {0.2F, 0.2F, 0.1F}}, identity) &&
              Visible(BatchBounds{{1.0F, 0.0F, 0.5F}, {1.0F, 0.0F, 0.5F}}, identity),
        "partly clipped actors and zero-size bounds touching a plane remain visible");
    auto outside_transform = identity;
    outside_transform.row_major[3U] = 10.0F;
    omega::runtime::RenderMeshDrawCommand weapon{};
    weapon.object_to_clip = outside_transform;
    Check(!VisibleActor(centered, outside_transform, centered, &weapon, &outside_transform) &&
              !VisibleActor(centered, outside_transform, {}, nullptr, nullptr),
        "a whole actor group outside the clip volume needs no commands");
    Check(VisibleActor(centered, identity, centered, &weapon, &outside_transform) &&
              VisibleActor(centered, outside_transform, centered, &weapon, &identity),
        "either the body or its contact shadow can keep the group visible");
    weapon.object_to_clip = identity;
    Check(VisibleActor(centered, outside_transform, centered, &weapon, nullptr),
        "the held mesh can enter the view while the body is offscreen");
    weapon.object_to_clip = outside_transform;
    Check(VisibleActor({}, outside_transform, centered, &weapon, nullptr) &&
              VisibleActor(centered, outside_transform, {}, &weapon, nullptr),
        "unknown pose or weapon bounds retain the group");
    const std::array<Point, 1> nonfinite{{{NAN, 0.0F, 0.5F}}};
    const std::array<Point, 2> partially_nonfinite{{{0.0F, 0.0F, 0.5F}, {0.0F, INFINITY, 0.5F}}};
    Check(Visible(MeasureBatch({}), outside_transform) &&
              Visible(MeasureBatch(nonfinite), outside_transform) &&
              Visible(MeasureBatch(partially_nonfinite), outside_transform) &&
              Visible(BatchBounds{{NAN, 0.0F, 0.0F}, {1.0F, 1.0F, 1.0F}}, outside_transform) &&
              Visible(BatchBounds{{1.0F, 0.0F, 0.0F}, {-1.0F, 1.0F, 1.0F}}, outside_transform),
        "empty, nonfinite and inverted bounds stay conservatively visible even off screen");
    auto invalid_transform = outside_transform;
    invalid_transform.row_major[0U] = INFINITY;
    Check(Visible(centered, invalid_transform),
        "nonfinite transforms preserve the actor instead of culling it");
}

void TestSupportHand()
{
    using namespace omega::app::support_hand;
    Check(BlendWeight(false, true, 0.25F) == 0.25F &&
              BlendWeight(true, false, 0.25F) == 0.75F &&
              BlendWeight(true, true, 0.25F) == 1.0F &&
              BlendWeight(true, false, 1.0F) == 0.0F &&
              BlendWeight(false, false, 0.5F) == 0.0F,
        "support follows aim entry, stance changes and aim release");
    {
        const auto hand = omega::asset::kIdentityMatrix4x4IR;
        auto weapon = hand;
        weapon.row_major[3] = -2.0F;
        const omega::asset::Matrix4x4IR turned{
            .row_major = {0, -1, 0, 2, 1, 0, 0, 3, 0, 0, 1, -1, 0, 0, 0, 1}};
        const auto yawed = Cradle(turned, turned, 1.0F);
        Check(yawed && Length(Sub(yawed->Rotate({0, -1, 0}), {0, 0, 1})) < 0.0001F &&
                  Length(Sub(yawed->Rotate({-1, 0, 0}), {0, 1, 0})) < 0.0001F,
            "support orientation follows rotated weapon axes instead of world axes");
        const auto full = Cradle(hand, weapon, 1.0F);
        const auto partial = Cradle(hand, weapon, 0.5F);
        Check(full && partial && !Cradle(hand, weapon, 0.0F) &&
                  !Cradle(hand, weapon, NAN) && !Cradle({}, weapon, 1.0F),
            "support wrist rotation requires two frames and positive crouch weight");
        if (full && partial)
        {
            const Point fingers{-1, 0, 0}, across{0, 1, 0};
            Check(Length(Sub(full->Rotate(fingers), {0, 0, 1})) < 0.0001F &&
                      Length(Sub(full->Rotate(across), {1, 0, 0})) < 0.0001F &&
                      Length(Sub(partial->Rotate(partial->Rotate(fingers)), full->Rotate(fingers))) < 0.0001F &&
                      std::fabs(Length(full->Rotate(Sub(fingers, across))) -
                          Length(Sub(fingers, across))) < 0.0001F,
                "crouch turns the fingers across the fore-end without distorting the hand");
        }
    }
    std::array<Point, 4> barrel{{
        {2.0F, 0.1F, 0.2F}, {2.0F, 0.3F, -0.2F},
        {1.95F, 0.2F, 0.1F}, {0.0F, -1.0F, -2.0F}}};
    const auto rim = MeasureMuzzle(barrel, 2.0F);
    std::swap(barrel[0], barrel[1]);
    const auto swapped = MeasureMuzzle(barrel, 2.0F);
    Check(rim && swapped && rim->center == swapped->center && rim->radius == swapped->radius &&
              std::fabs(rim->center.y - 0.2F) < 0.001F && rim->center.z == 0.0F &&
              rim->radius >= Length(Sub(barrel[0], rim->center)) &&
              !MeasureMuzzle({}, 2.0F) && !MeasureMuzzle(barrel, 3.0F),
        "the terminal section encloses both edges independently of rim vertex order");
    const float flat = MuzzleForwardLimit(2, 0, 3, 4.5F, 0, 0, 0.05F);
    const float leaning = MuzzleForwardLimit(2, 0, 3, 4.5F, 0, 0.1F, 0.05F);
    Check(std::fabs(flat - 1.88F) < 0.001F && leaning < flat - 0.15F &&
              std::fabs(leaning - MuzzleForwardLimit(2, 0, 4.5F, 3, 0, -0.1F, 0.05F)) < 0.001F &&
              MuzzleForwardLimit(2, 0, 3, 4.5F, 0, -0.1F, 0.05F) <= flat &&
              std::fabs(MuzzleForwardLimit(2, 0.5F, 3, 3, 0.75F, 0, 0.2F) - 2.125F) < 0.001F,
        "the wall limit covers the animated height span and projects wide tips onto oblique walls");
    const Point pivot{0.05F, -0.1F, 1.1F}, tip{0.2F, 3, 2.2F};
    Check(!TurnRifle(pivot, tip, 4, 0, 1) && !TurnRifle(pivot, tip, 1, 0, 0) &&
              !TurnRifle(pivot, pivot, 1, 0, 1) && !TurnRifle(pivot, tip, NAN, 0, 1),
        "no clearance correction in open space or for invalid inputs");
    for (const float lateral : {-0.65F, 0.0F, 0.65F})
    {
        const auto turn = TurnRifle(pivot, tip, 1.5F, lateral, 1);
        const auto entering = TurnRifle(pivot, tip, 1.5F, lateral, 0.5F);
        Check(turn && entering, "a close wall produces a torso turn");
        if (turn && entering)
        {
            const auto radial = Sub(tip, pivot);
            const auto moved = Add(pivot, turn->Rotate(radial));
            const auto partial = Add(pivot, entering->Rotate(radial));
            Check(std::fabs(moved.y + lateral * moved.x - 1.5F) < 0.001F &&
                      partial.y + lateral * partial.x > 1.5F &&
                      std::fabs(Length(Sub(moved, pivot)) - Length(radial)) < 0.001F &&
                      std::fabs(moved.z - tip.z) < 0.001F &&
                      (lateral == 0 || lateral * moved.x < 0),
                "a blended turn clears either wall angle without losing muzzle height or reach");
        }
    }
    const Point before{0.001F, 3, 2}, after{-0.001F, 3, 2};
    const auto first = TurnRifle({}, before, 1.5F, 0, 1);
    const auto held = TurnRifle({}, after, 1.5F, 0, 1, first ? first->axis.z : 0.0F);
    const auto fresh = TurnRifle({}, after, 1.5F, 0, 1);
    Check(first && held && fresh && first->axis.z * fresh->axis.z < 0.0F &&
              Length(Sub(first->Rotate(before), held->Rotate(after))) < 0.005F &&
              !TurnRifle({}, after, 4, 0, 1, held->axis.z),
        "wall contact retains the chosen side across center and releases in open space");
    const Point offset_tip{1, 3, 2};
    const auto edge = TurnRifle({}, offset_tip, 2.999F, 0, 1, 0.1F, 0.016F);
    Check(edge.has_value(), "the retained turn remains active up to the edge of the wall");
    if (edge)
    {
        float prior = edge->axis.z;
        for (int step = 0; step < 9; ++step)
        {
            const auto unwind = TurnRifle({}, offset_tip, 3.0F, 0, 1, prior, 0.016F);
            const float next = unwind ? unwind->axis.z : 0.0F;
            Check(next >= 0.0F && next <= prior &&
                      std::asin(prior) - std::asin(next) <= 0.1601F,
                "leaving a wall smoothly unwinds the retained side without flipping");
            prior = next;
        }
        Check(prior == 0.0F, "the side lock fully releases after backing away");
    }
    // Rotate the elbow around the fixed shoulder-to-wrist axis. Each
    // horizontal example needs more than the cap to point toward gravity.
    for (const auto& arm : std::array<std::array<Point, 3>, 3>{{
             {{{1, 2, 3}, {2, 3, 3}, {1, 4, 3}}},
             {{{-2, 1, 4}, {-1, 0, 4}, {0, 1, 4}}},
             {{{1, 2, 3}, {2, 3, 2.6F}, {1, 4, 3}}},
         }})
    {
        const auto s = arm[0], e = arm[1], w = arm[2];
        const auto full = TuckElbow(s, e, w, 1.0F);
        const auto partial = TuckElbow(s, e, w, 0.5F);
        Check(full && partial, "a bent horizontal or lowered arm can tuck toward gravity");
        if (!full || !partial)
            continue;
        const auto rotate = [&](const Bend& bend, Point point) {
            return Add(s, bend.Rotate(Sub(point, s)));
        };
        const auto tucked = rotate(*full, e), halfway = rotate(*partial, e);
        const auto axis = Scale(Sub(w, s), 1.0F / Length(Sub(w, s)));
        const auto along = Scale(axis, Dot(Sub(e, s), axis));
        const auto radial = Sub(Sub(e, s), along);
        const auto turned_radial = Sub(Sub(tucked, s), along);
        const auto half_radial = Sub(Sub(halfway, s), along);
        const auto angle = [&](Point p) {
            return std::acos(std::clamp(Dot(radial, p) / (Length(radial) * Length(p)),
                -1.0F, 1.0F));
        };
        Check(tucked.z < halfway.z && halfway.z < e.z &&
                  std::fabs(angle(turned_radial) - 0.58F) < 0.001F &&
                  std::fabs(angle(half_radial) - 0.29F) < 0.001F,
            "elbow tucking follows gravity with the full angular cap and half-weight blend");
        Check(Length(Sub(rotate(*full, w), w)) < 0.0001F &&
                  rotate(*full, s) == s &&
                  std::fabs(Length(Sub(tucked, s)) - Length(Sub(e, s))) < 0.0001F &&
                  std::fabs(Length(Sub(w, tucked)) - Length(Sub(w, e))) < 0.0001F,
            "tucking preserves both arm lengths and keeps the shoulder and weapon wrist fixed");
    }
    const Point tuck_shoulder{0, 0, 0}, tuck_elbow{1, 1, 0}, tuck_wrist{0, 2, 0};
    Check(!TuckElbow(tuck_shoulder, tuck_elbow, tuck_wrist, 0) &&
              !TuckElbow(tuck_shoulder, tuck_elbow, tuck_wrist, -0.1F) &&
              !TuckElbow(tuck_shoulder, tuck_elbow, tuck_wrist, NAN) &&
              !TuckElbow(tuck_shoulder, tuck_elbow, tuck_wrist, INFINITY) &&
              !TuckElbow(tuck_shoulder, tuck_elbow, tuck_shoulder, 1) &&
              !TuckElbow(tuck_shoulder, {0, 1, 0}, tuck_wrist, 1) &&
              !TuckElbow(tuck_shoulder, {1, 0, 1}, {0, 0, 2}, 1),
        "zero weight, invalid weights, collapsed, straight and vertical arm axes bypass tucking");
    for (const auto bad : {NAN, INFINITY, -INFINITY})
    {
        Check(!TuckElbow({bad, 0, 0}, tuck_elbow, tuck_wrist, 1) &&
                  !TuckElbow(tuck_shoulder, {1, bad, 0}, tuck_wrist, 1) &&
                  !TuckElbow(tuck_shoulder, tuck_elbow, {0, 2, bad}, 1),
            "nonfinite shoulder, elbow and wrist inputs cannot produce a tuck");
    }
    const std::array<Point, 4> sleeve{{
        {0.8F, 0.20F, -0.18F}, {1.4F, 0.20F, -0.18F},
        {0.8F, 0.40F, 0.02F}, {1.4F, 0.40F, 0.02F},
    }};
    const std::array<std::uint32_t, 6> faces{0, 1, 2, 2, 1, 3};
    const auto rest = ForeEnd(sleeve, faces);
    Check(rest && std::fabs(rest->y - 0.135F) < 0.0001F &&
              std::fabs(rest->z + 0.08F) < 0.0001F,
        "fore-end uses the lower edge and lateral center in wrist coordinates");
    auto short_mesh = sleeve;
    for (auto& p : short_mesh)
        p.x *= 0.5F;
    Check(!ForeEnd(short_mesh, faces) && !ForeEnd(sleeve, std::span{faces}.first<5>()) &&
              !ForeEnd(sleeve, std::array<std::uint32_t, 3>{0, 1, 99}),
        "short, incomplete and invalid surfaces provide no support correction");

    const Point shoulder{0, 0, 0}, elbow{1, 0, 0}, wrist{1, 1, 0};
    const Point shift{0, 0.12F, -0.21F};
    const auto limited = Approach(shoulder, elbow, wrist, {0.7F, 0, 0});
    Check(limited && limited->shift.x > 0.48F && limited->shift.x <= 0.5F &&
              !Approach(shoulder, shoulder, wrist, shift),
        "a transition retains reachable displacement and rejects degenerate arms");
    const auto result = Solve(shoulder, elbow, wrist, shift);
    Check(result.has_value(), "reachable support pose solves");
    if (result)
    {
        const Arm arm{shoulder, elbow, *result};
        const auto move = [&](Point p, std::uint32_t joint) {
            Point normal{0, 0, 1};
            arm.Apply(p, normal, omega::asset::SkinInfluenceIR{
                .joint_indices = {joint}, .weights = {1.0F}, .used_influences = 1U});
            Check(std::fabs(Length(normal) - 1.0F) < 0.0001F,
                "corrected authored normal remains unit length");
            return p;
        };
        const Point target = Add(wrist, shift);
        Check(std::fabs(Length(Sub(result->elbow, shoulder)) - 1.0F) < 0.0001F &&
                  std::fabs(Length(Sub(target, result->elbow)) - 1.0F) < 0.0001F &&
                  Length(Sub(move(elbow, 13), move(elbow, 17))) < 0.0001F &&
                  Length(Sub(move(wrist, 17), target)) < 0.0001F &&
                  Length(Sub(move(wrist, 19), target)) < 0.0001F,
            "both support segments retain length and meet at the elbow and wrist");
        Point seam = elbow;
        Point normal{0, 0, 1};
        arm.Apply(seam, normal, omega::asset::SkinInfluenceIR{
            .joint_indices = {13U, 17U}, .weights = {0.4F, 0.6F}, .used_influences = 2U});
        Check(Length(Sub(seam, result->elbow)) < 0.0001F &&
                  std::fabs(Length(normal) - 1.0F) < 0.0001F,
            "a shared elbow vertex follows its two weighted segments");
        Check(move(shoulder, 13) == shoulder && move(wrist, 20) == wrist &&
                  move(elbow, 18) == elbow,
            "the support shoulder, opposite wrist and trigger forearm stay fixed");
    }
    Check(!Solve(shoulder, elbow, wrist, {1, 0, 0}) &&
              !Solve(shoulder, shoulder, wrist, shift) &&
              !Solve(shoulder, elbow, wrist, {NAN, 0, 0}) &&
              !Solve(shoulder, elbow, {2, 0, 0}, {0.1F, 0, 0}),
        "invalid, excessive or unreachable adjustments preserve the authored pose");
}

void TestMountedWristAttachment()
{
    using Actor = omega::app::OmegaApp::UploadedIsoActorGpu;
    using Item = omega::app::OmegaApp::UploadedIsoWeaponGpu;
    using Point = omega::asset::Float3IR;
    constexpr Point low{0.10F, -0.15F, -0.12F};
    constexpr Point high{1.50F, 0.25F, 0.02F};
    Check(Item::UsesWristSpace(true, low, high) &&
              Item::UsesWristSpace(true, {-0.60F, -0.15F, -0.12F}, high),
        "forward standalone rigs can have a stock extending behind the wrist");
    Check(!Item::UsesWristSpace(false, low, high) &&
              !Item::UsesWristSpace(true, {2.0F, -0.15F, -0.12F}, {3.4F, 0.25F, 0.02F}) &&
              !Item::UsesWristSpace(true, low, {0.20F, 1.25F, 0.02F}) &&
              !Item::UsesWristSpace(true, low, {8.0F, 0.25F, 0.02F}) &&
              !Item::UsesWristSpace(true, low, {1.50F, 0.25F, -0.12F}) &&
              !Item::UsesWristSpace(true, low, {std::numeric_limits<float>::infinity(), 0.25F, 0.02F}),
        "unmatched, translated, off-axis, oversized or invalid meshes retain the preview transform");

    Actor actor{};
    actor.hand_unit_scale = 0.75F;
    actor.hand_grip_transform = omega::asset::Matrix4x4IR{.row_major = {
        0.0F, -1.0F, 0.0F, 2.0F,
        1.0F,  0.0F, 0.0F, 3.0F,
        0.0F,  0.0F, 1.0F, 4.0F,
        0.0F,  0.0F, 0.0F, 1.0F,
    }};
    const auto wrist = actor.GripFor(true);
    Check(wrist.row_major == std::array<float, 16U>{
              0.0F, -0.75F, 0.0F, 2.0F,
              0.75F, 0.0F, 0.0F, 3.0F,
              0.0F, 0.0F, 0.75F, 4.0F,
              0.0F, 0.0F, 0.0F, 1.0F} &&
              actor.GripFor(false).row_major == actor.hand_grip_transform->row_major,
        "rotated wrist scales the item once, preserving the animated origin and fallback basis");
    actor.hand_grip_transform->row_major[7U] = -2.0F;
    Check(actor.GripFor(true).row_major[7U] == -2.0F &&
              actor.GripFor(true).row_major[4U] == 0.75F,
        "subsequent poses retain scale without accumulating it");
}

void TestWave31SmoothActorNormalsVumGlassReflectionsCoverHudAndPill(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // 1. Smooth .SKM Actor Normals: verify both authored `part_normals` linear-blend skinning
    //    and 1e-4f position-welded smooth normal fallback across split-index VU1 seam vertices.
    {
        omega::content::LoadedSkinnedActorBundle split_seam_bundle{};
        // Two angled triangles meeting at seam x=0 with DUPLICATED vertex indices (1 & 3 at (0,0,0),
        // 2 & 4 at (0,1,0)), modeling a VU1 sub-chunk / UV seam without authored normals.
        split_seam_bundle.model.mesh.positions = {
            {.x = -1.0F, .y = 0.0F, .z = -0.5F}, // 0
            {.x = 0.0F, .y = 0.0F, .z = 0.0F},   // 1 (seam A0)
            {.x = 0.0F, .y = 1.0F, .z = 0.0F},   // 2 (seam A1)
            {.x = 0.0F, .y = 0.0F, .z = 0.0F},   // 3 (seam B0, duplicate of 1)
            {.x = 0.0F, .y = 1.0F, .z = 0.0F},   // 4 (seam B1, duplicate of 2)
            {.x = 1.0F, .y = 0.0F, .z = -0.5F},  // 5
        };
        split_seam_bundle.model.mesh.triangle_indices = {0U, 1U, 2U, 3U, 5U, 4U};
        const auto welded_normals = Access::EvaluateSkinnedActorNormals(split_seam_bundle);
        Check(welded_normals.size() == 6U,
            "Wave 31 split-seam actor normal evaluation produces 6 unit normals");
        if (welded_normals.size() == 6U)
        {
            const auto& n1 = welded_normals[1U];
            const auto& n3 = welded_normals[3U];
            const float len1 = std::sqrt(n1.x * n1.x + n1.y * n1.y + n1.z * n1.z);
            const float dot13 = n1.x * n3.x + n1.y * n3.y + n1.z * n3.z;
            Check(std::fabs(len1 - 1.0F) < 1.0e-4F &&
                      std::fabs(dot13 - 1.0F) < 1.0e-4F &&
                      std::fabs(n1.x) < 1.0e-4F,
                "Wave 31 1e-4f position welding produces identical smooth unit normals across duplicated VU1 seam vertices");
        }

        // Authored part_normals rotated by a 90-degree Z joint in skin_palette.
        omega::content::LoadedSkinnedActorBundle skinned_norm_bundle = split_seam_bundle;
        skinned_norm_bundle.part_normals.assign(
            6U, omega::asset::Float3IR{.x = 1.0F, .y = 0.0F, .z = 0.0F});
        omega::asset::JointIR root_joint{};
        root_joint.name = "root";
        root_joint.local_bind_transform = omega::asset::kIdentityMatrix4x4IR;
        skinned_norm_bundle.model.skeleton.emplace();
        skinned_norm_bundle.model.skeleton->joints.push_back(root_joint);
        omega::asset::SkinInfluenceIR inf{};
        inf.used_influences = 1U;
        inf.joint_indices[0U] = 0U;
        inf.weights[0U] = 1.0F;
        skinned_norm_bundle.model.skin_influences.emplace(6U, inf);

        omega::asset::CookedAnimationClipIR rot_clip{};
        rot_clip.clip_name = "idle";
        rot_clip.duration_seconds = 1.0F;
        omega::asset::CookedAnimationTrackIR track{};
        track.joint_index = 0U;
        omega::asset::CookedAnimationKeyframeIR kf{};
        kf.time_seconds = 0.0F;
        kf.translation = {0.0F, 0.0F, 0.0F};
        // +90 deg around +Z: q = (0, 0, sin(pi/4), cos(pi/4)) rotates +X -> +Y!
        kf.rotation_xyzw = {0.0F, 0.0F, 0.70710678F, 0.70710678F};
        kf.scale = {1.0F, 1.0F, 1.0F};
        track.keyframes.push_back(kf);
        rot_clip.tracks.push_back(std::move(track));

        const auto rotated_normals =
            Access::EvaluateSkinnedActorNormals(skinned_norm_bundle, &rot_clip, 0.0F);
        Check(rotated_normals.size() == 6U &&
                  std::fabs(rotated_normals[0U].x) < 1.0e-3F &&
                  std::fabs(rotated_normals[0U].y - 1.0F) < 1.0e-3F,
            "Wave 31 skin_palette linear 3x3 basis rotates authored .SKM part_normals (+X -> +Y)");
    }

    // 2. VUM 0x64 Fixed-Alpha Glass + [2, 11] Specular Reflection Overlay + NPC Cover Crouch
    //    + Attached NPC Weapon + INV: Pickup Feedback + Stage/Diamond HUD Dirty Hash!
    const std::filesystem::path root = work_dir / "wave31_glass_refl_cover_hud_root";
    const std::filesystem::path level_dir = root / "GAMEDATA" / "MINSK";
    const std::filesystem::path shared_dir = root / "GAMEDATA" / "SHARED";
    Check(WriteMountedRootHeader(root), "Wave 31 root header writes cleanly");

    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(48.0F, 0.0F);
    // Cell 0: 0x64 fixed-alpha glass (FIX = 64 -> opacity_alpha = 128, stays AlphaBlend on opaque TDX!).
    const std::vector<std::byte> vum_glass = MakeVumGlassOrReflectiveUsn1(
        "M000.TGA", std::nullopt, -8.0F, -2.0F, 8.0F, 14.0F, 0x64U, 64U, 0U, 0U);
    // Cell 1: 2-layer [2, 11] reflective surface (Pass 0 = 0x44 OpaqueCutout + Pass 1 = 0x68 FIX=32 -> alpha=64 Additive spherical reflection!).
    const std::vector<std::byte> vum_reflective = MakeVumGlassOrReflectiveUsn1(
        "M001.TGA", "REFL0.TGA", 2.0F, 8.0F, 8.0F, 14.0F, 0x44U, 0U, 0x68U, 32U);

    auto push_u8 = [](std::vector<std::byte>& b, const std::uint8_t v) {
        b.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& b, const std::uint16_t v) {
        push_u8(b, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(b, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    auto make_skm_quads = [&](const std::size_t quad_count, const std::int16_t extent,
                                const std::uint16_t joint = 1U) {
        std::vector<std::byte> chunk;
        auto push_vif = [&](const std::uint8_t cmd, const std::uint8_t num, const std::uint16_t imm) {
            AppendU32(chunk, static_cast<std::uint32_t>(imm) |
                                 (static_cast<std::uint32_t>(num) << 16U) |
                                 (static_cast<std::uint32_t>(cmd) << 24U));
        };
        const std::uint16_t vcount = static_cast<std::uint16_t>(quad_count * 4U);
        push_vif(0x6CU, 1U, 117U);
        AppendF32(chunk, 0.0F);
        AppendF32(chunk, 1.0F);
        AppendF32(chunk, -1.0F);
        AppendF32(chunk, 16.0F);
        push_vif(0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
        push_u16(chunk, 0U);
        push_u16(chunk, vcount);
        push_u16(chunk, static_cast<std::uint16_t>(133U + joint * 7U));
        push_u16(chunk, 0U);
        push_u16(chunk, vcount);
        push_u16(chunk, vcount);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);
        push_vif(0x05U, 0U, 1U);
        push_vif(0x6DU, static_cast<std::uint8_t>(vcount * 2U), 0x4004U);
        for (std::size_t q = 0U; q < quad_count; ++q)
        {
            const std::int16_t yo = static_cast<std::int16_t>(q * 64);
            const std::array<std::array<std::int16_t, 3U>, 4U> pts{{
                {0, yo, 0},
                {extent, yo, 0},
                {0, yo, extent},
                {extent, yo, extent},
            }};
            for (const auto& p : pts)
            {
                push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
                push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
                push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
                push_u16(chunk, 32768U);
                push_u16(chunk, 32512U); // normal -Y (256)
                push_u16(chunk, 32768U);
                push_u16(chunk, 33024U);
                push_u16(chunk, 33280U);
            }
        }
        push_vif(0x05U, 0U, 0U);
        push_vif(0x6EU, static_cast<std::uint8_t>(quad_count), 80U);
        for (std::size_t q = 0U; q < quad_count; ++q)
        {
            const std::uint8_t base = static_cast<std::uint8_t>(q * 4U);
            push_u8(chunk, static_cast<std::uint8_t>(0x80U | (base + 0U)));
            push_u8(chunk, static_cast<std::uint8_t>(0x80U | (base + 1U)));
            push_u8(chunk, static_cast<std::uint8_t>(base + 2U));
            push_u8(chunk, static_cast<std::uint8_t>(base + 3U));
        }
        push_vif(0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            AppendU32(chunk, 0U);
        std::vector<std::byte> file;
        push_u8(file, 1U);
        push_u8(file, 3U);
        push_u8(file, static_cast<std::uint8_t>(chunk.size() / 16U));
        push_u8(file, static_cast<std::uint8_t>(vcount));
        while ((file.size() % 16U) != 0U)
            push_u8(file, 0U);
        file.insert(file.end(), chunk.begin(), chunk.end());
        return file;
    };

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

    const std::string skl_text =
        "HERO_BON\r\nPRESET0\r\nHERO_BODY\r\nHUMANOID.SKEL\r\n"
        "HERO_BODY\r\nHERO_TEX\r\nHERO_BODY\r\nHERO_TEX\r\nHERO_BODY\r\nHERO_TEX\r\n";
    std::vector<std::byte> skl_file;
    for (const char ch : skl_text)
        skl_file.push_back(static_cast<std::byte>(ch));

    // Build DATA.POP with TER:, INL: cover box, NPC:, WPN:, PLR:, and INV: supply pickup!
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : "C001.VUM");
        pop.push_back(std::byte{0U});
        while ((pop.size() % 4U) != 0U)
            pop.push_back(std::byte{0U});
    }
    AppendText(pop, "GOB:");
    AppendText(pop, "SND:");
    AppendU32(pop, 0U);

    // INL: 1 cover box near NPC at y = 14.5..15.8.
    AppendText(pop, "INL:");
    AppendU32(pop, 1U);
    {
        AppendU32(pop, 7U);
        AppendU32(pop, 1U);
        AppendU32(pop, 2U);
        AppendF32(pop, -1.5F);
        AppendF32(pop, 14.5F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 1.5F);
        AppendF32(pop, 15.8F);
        AppendF32(pop, 1.5F);
    }

    // NPC: 1 guard behind cover at (0.0, 16.5, 0.0).
    AppendText(pop, "NPC:");
    AppendU32(pop, 1U);
    {
        const std::size_t npc_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 200U);
        AppendText(pop, "HERO");
        pop.push_back(std::byte{0U});
        while (((pop.size() - npc_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 16.5F);
        AppendF32(pop, 0.0F);
    }

    AppendText(pop, "WPN:");
    AppendU32(pop, 0U);

    // PLR: player start at (0.0, 0.0, 0.0).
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

    for (const std::string_view tag : {"SKY:", "PNT:", "DIR:", "ENV:", "NOD:", "CAM:", "NIS:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }

    // INV: 1 supply pickup at (4.0, 0.0, 0.0).
    AppendText(pop, "INV:");
    AppendU32(pop, 1U);
    {
        std::vector<std::byte> inv(84U, std::byte{0U});
        WriteU32(inv, 0U, 950U);
        WriteF32(inv, 8U, 4.0F);
        WriteF32(inv, 12U, 0.0F);
        WriteF32(inv, 16U, 0.0F);
        WriteU32(inv, 24U, 0U);
        WriteU32(inv, 28U, 1U);
        pop.insert(pop.end(), inv.begin(), inv.end());
    }
    AppendText(pop, "BUG:");
    AppendU32(pop, 0U);

    const std::array<HogMember, 2U> c0_members{{
        {.name = "C000.VUM", .payload = vum_glass},
        {.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c1_members{{
        {.name = "C001.VUM", .payload = vum_reflective},
        {.name = "F001.COL", .payload = col_floor},
    }};
    const std::vector<HogMember> data_members{
        {.name = "C000.HOG", .payload = MakeHog(c0_members, 11U)},
        {.name = "C001.HOG", .payload = MakeHog(c1_members, 11U)},
        {.name = "HERO.SKL", .payload = skl_file},
        {.name = "HERO_BODY.SKM", .payload = make_skm_quads(1U, 256)},
        {.name = "RIFLE.SKM", .payload = MakeWeaponStripSkm(1.10F, 0.12F, 0.18F)},
    };
    const std::vector<HogMember> tex_members{
        {.name = "M000.TDX", .payload = MakeDirect24Tdx8x8(40U)},
        {.name = "M001.TDX", .payload = MakeDirect24Tdx8x8(96U)},
        {.name = "REFL0.TDX", .payload = MakeDirect24Tdx8x8(180U)},
        {.name = "HERO_TEX.TDX", .payload = MakeDirect24Tdx8x8(64U)},
        {.name = "RIFLE.TDX", .payload = MakeDirect24Tdx8x8(120U)},
    };
    const std::vector<HogMember> shared_members{
        {.name = "HUMANOID.SKEL", .payload = skel_file},
    };
    Check(WriteFileBytes(level_dir / "DATA.POP", pop) &&
              WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
              WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
              WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({})) &&
              WriteFileBytes(shared_dir / "COMMON.HOG", MakeHog(shared_members)),
        "Wave 31 synthetic glass + reflection + cover + pickup fixture writes cleanly");

    // A separate synthetic mount puts the hair group first, ahead of
    // three depth-writing groups. Exercise the actual upload and draws.
    {
        const auto hair_root = work_dir / "creation_hair";
        const auto front = hair_root / "GAMEDATA" / "FRONTEND";
        constexpr std::string_view manifest =
            "NONE_BON\r\nPRESET\r\nNONE_SHADOW\r\nMALE.SKEL\r\n"
            "1HAIR_TEST\r\n1HAIR_A\r\nFACE\r\nSKIN\r\nARM\r\nSHIRT\r\n"
            "ARM\r\nSHIRT\r\nTORSO\r\nSHIRT\r\nTORSO\r\nSHIRT\r\n"
            "LEG\r\nPANTS\r\nLEG\r\nPANTS\r\nLEG\r\nPANTS\r\n";
        const std::vector<HogMember> parts{
            {"MALE.SKEL", skel_file}, {"1HAIR_TEST.SKM", make_skm_quads(1U, 512, 14U)},
            {"FACE.SKM", make_skm_quads(1U, 512, 14U)}, {"ARM.SKM", make_skm_quads(1U, 256, 17U)},
            {"TORSO.SKM", make_skm_quads(1U, 256, 2U)}, {"LEG.SKM", make_skm_quads(1U, 256, 12U)},
            {"1HAIR_A.TDX", MakeTranslucent32Tdx8x8(50U, 48U)},
            {"SKIN.TDX", MakeDirect24Tdx8x8(70U)}, {"SHIRT.TDX", MakeDirect24Tdx8x8(90U)},
            {"PANTS.TDX", MakeDirect24Tdx8x8(110U)},
        };
        const auto level = hair_root / "GAMEDATA" / "MINSK";
        Check(WriteMountedRootHeader(hair_root) &&
                  WriteFileBytes(level / "DATA.POP", pop) &&
                  WriteFileBytes(level / "DATA.HOG", MakeHog(data_members)) &&
                  WriteFileBytes(level / "TEX.HOG", MakeHog(tex_members)) &&
                  WriteFileBytes(level / "MAPTEX.HOG", MakeHog({})) &&
                  WriteFileBytes(hair_root / "GAMEDATA/SHARED/COMMON.HOG", MakeHog(shared_members)) &&
                  WriteFileText(front / "MALE.SKL", manifest) &&
                  WriteFileBytes(front / "PARTS.HOG", MakeHog(parts)),
            "synthetic creation hair mount writes cleanly");
        omega::runtime::LaunchOptions launch{};
        launch.data_root = hair_root;
        launch.level_code = "MINSK";
        auto content = omega::runtime::StartContent(launch);
        auto config = omega::runtime::ParseConfigText("");
        Check(content && config, "creation hair mount opens");
        if (content && config)
        {
            auto hair_settings = settings;
            hair_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
            auto run = Access::CreateNonSandbox(
                std::move(*config), hair_settings, std::move(*content));
            Check(run && run->Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay),
                "creation hair scene starts");
            if (run)
            {
                const auto hair_last = [&]() {
                    std::size_t count = 0U;
                    for (const auto& cmd : Access::ActiveMeshDrawList(*run).commands())
                    {
                        // The NPC starts behind the player on the same sightline.
                        // A later opaque draw could overwrite the blended hair.
                        if (count == 4U && cmd.blend_mode == omega::runtime::RenderMeshBlendMode::OpaqueCutout)
                            return false;
                        if (!Access::MatchesNonSandboxPlayerActorMesh(*run, cmd.mesh))
                            continue;
                        ++count;
                        const auto expected = count == 4U ? omega::runtime::RenderMeshBlendMode::AlphaBlend
                                                          : omega::runtime::RenderMeshBlendMode::OpaqueCutout;
                        if (!cmd.texture.valid() || cmd.blend_mode != expected)
                            return false;
                    }
                    return count == 4U;
                };
                Check(hair_last(), "creation hair draws after the depth-writing player groups");
                Check(Access::ExerciseCreateAgentTurntable(*run, true),
                    "turntable draws only hair with alpha blending and releases resources");
                Access::ReleaseDiagnosticScene(*run);
                Check(Access::HostMeshSnapshot(*run).resident_slots == 0U,
                    "creation hair scene releases all meshes");
            }
        }
    }

    omega::runtime::RuntimeSettings w31_settings = settings;
    w31_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w31_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("");
    Check(started.has_value() && cfg.has_value(), "Wave 31 content starts cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w31_settings, std::move(*started));
    Check(created.has_value(), "Wave 31 app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 31 enters DiagnosticPlay cleanly");

    // Verify VUM 0x64 fixed-alpha glass (AlphaBlend, alpha == 128) & [2, 11] spherical reflection
    // overlay (Additive, spherical_reflection_uv == true, alpha == 64), plus attached player + NPC weapons!
    {
        const auto& cmds = Access::ActiveMeshDrawList(app).commands();
        bool saw_fixed_glass = false;
        bool saw_spherical_refl = false;
        std::size_t weapon_draws = 0U;
        bool actor_world_origin_ok = false;
        for (const auto& c : cmds)
        {
            if (c.blend_mode == omega::runtime::RenderMeshBlendMode::AlphaBlend &&
                c.color.alpha == 128U && !c.spherical_reflection_uv)
            {
                saw_fixed_glass = true;
            }
            if (c.blend_mode == omega::runtime::RenderMeshBlendMode::Additive &&
                c.spherical_reflection_uv && c.color.alpha == 64U)
            {
                saw_spherical_refl = true;
            }
            if (std::fabs(c.world_origin.y - 16.5F) < 0.25F &&
                std::isfinite(c.normal_yaw_radians))
            {
                actor_world_origin_ok = true;
            }
            if (app.LoadedPlayerWeaponCount() > 0U &&
                std::fabs(c.world_origin.z) > 0.01F &&
                !c.spherical_reflection_uv)
            {
                ++weapon_draws;
            }
        }
        Check(saw_fixed_glass,
            "Wave 31 0x64 (FIX=64) VUM glass batch preserves AlphaBlend with draw.color.alpha == 128");
        Check(saw_spherical_refl && Access::VumReflectionBatchCount(app) == 1U,
            "Wave 31 [2, 11] (FIX=32) VUM reflection pass emits 1 Additive draw with spherical_reflection_uv and alpha == 64");
        Check(actor_world_origin_ok && app.LoadedPlayerWeaponCount() >= 1U && weapon_draws >= 2U,
            "Wave 31 actor and weapon draws populate finite world_origin + normal_yaw_radians and attach weapon to both player and alive NPC");
    }

    // Verify NPC cover-crouch z_scale (0.68F while hiding vs 1.0F when peeking_from_cover)!
    {
        auto find_npc_clip = [&]() -> std::optional<omega::asset::Matrix4x4IR> {
            for (const auto& c : Access::ActiveMeshDrawList(app).commands())
            {
                if (std::fabs(c.world_origin.y - 16.5F) < 0.25F)
                    return c.object_to_clip;
            }
            return std::nullopt;
        };
        const auto standing_clip = find_npc_clip();
        Check(Access::SetNonSandboxNpcCoverState(app, 0U, 0, true, false),
            "Wave 31 sets NPC into hiding cover state");
        const auto crouching_clip = find_npc_clip();
        Check(Access::SetNonSandboxNpcCoverState(app, 0U, 0, true, true),
            "Wave 31 sets NPC into peeking_from_cover state");
        const auto peeking_clip = find_npc_clip();
        Check(standing_clip.has_value() && crouching_clip.has_value() && peeking_clip.has_value() &&
                  *crouching_clip != *standing_clip &&
                  *peeking_clip == *standing_clip,
            "Wave 31 hiding NPC crouches at z_scale=0.68F behind INL: cover and pops back to 1.0F when peeking_from_cover");
    }

    // Verify Enhanced HUD stage label + projected objective diamond dirty-hash sensitivity!
    {
        Access::RefreshEnhancedHudDirect(app);
        const auto hash_initial = Access::EnhancedHudStateHash(app);
        // Move player laterally so projected objective diamond X/clamping shifts on screen.
        Access::SetNonSandboxPlayerPosition(
            app, omega::asset::Float3IR{.x = 12.0F, .y = 0.0F, .z = 0.0F});
        Access::RefreshEnhancedHudDirect(app);
        const auto hash_shifted = Access::EnhancedHudStateHash(app);
        Check(hash_initial.has_value() && hash_shifted.has_value() &&
                  *hash_initial != *hash_shifted,
            "Wave 31 EnhancedTacticalHud dirty hash updates when projected objective diamond position shifts");
    }

    // Verify INV: pickup_collected plays audio cue, pulses objective banner, and pushes SUPPLY ACQUIRED caption!
    {
        Access::SetObjectiveBannerSeconds(app, 0.0F);
        const std::uint64_t audio_before = Access::NonSandboxAudioEnqueued(app);
        Access::SetNonSandboxPlayerPosition(
            app, omega::asset::Float3IR{.x = 4.0F, .y = 0.0F, .z = 0.0F});
        Access::SetNextRunElapsedOverride(app, w31_settings.frame.simulation_step);
        Check(app.Run(1).has_value(), "Wave 31 pickup collection step runs cleanly");
        Check(Access::NonSandboxCollectedPickups(app) == 1U &&
                  Access::NonSandboxAudioEnqueued(app) > audio_before &&
                  Access::ObjectiveBannerSeconds(app) >= 3.0F &&
                  Access::HasCaptionStripTexture(app),
            "Wave 31 collecting INV: pickup enqueues audio cue, pulses objective banner, and publishes SUPPLY ACQUIRED caption");
    }

    // A second HUD refresh against the submitted camera must not move the
    // marker. Projecting before the final simulation step leaves it one turn behind.
    {
        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        const auto before = Access::EnhancedHudStateHash(app);
        const auto initial = Access::NonSandboxAimForward(app);
        Access::SetNextRunElapsedOverride(app, w31_settings.frame.simulation_step * 2);
        Check(PushKey(SDL_SCANCODE_L, true) && app.Run(1).has_value(),
            "Two-step mounted turn completes");
        const auto rendered = Access::EnhancedHudStateHash(app);
        const auto turned = Access::NonSandboxAimForward(app);
        Access::RefreshEnhancedHudDirect(app);
        Check(before && rendered && *rendered != *before && initial != turned &&
                  Access::EnhancedHudStateHash(app) == rendered,
            "The rendered HUD already uses the final turned camera");
        Access::SetNextRunElapsedOverride(app, w31_settings.frame.simulation_step);
        Check(PushKey(SDL_SCANCODE_L, false) && app.Run(1).has_value(),
            "Mounted turn releases");
    }

    // Verify CreateAgent modular "BODY X/12  //  HEAD Y/12" pill 0-leak teardown!
    Check(Access::ExerciseCreateAgentTurntable(app),
        "Wave 31 CreateAgent turntable renders translucent BODY/HEAD pill at {348,56,264,20} and releases with 0 GPU leaks");

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 31 teardown releases all GPU meshes with zero leaks");
}

[[nodiscard]] std::vector<std::byte> MakeVerticalWallCol(
    const float wall_y, const float half_width_x, const float wall_height_z,
    const float base_z = 0.0F)
{
    std::vector<std::byte> bytes(208U, std::byte{0U});
    bytes[0U] = std::byte{'C'};
    bytes[1U] = std::byte{'O'};
    bytes[2U] = std::byte{'L'};
    bytes[3U] = std::byte{5U};
    WriteU32(bytes, 4U, 0U);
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

    WriteF32(bytes, 48U, -half_width_x);
    WriteF32(bytes, 52U, wall_y);
    WriteF32(bytes, 56U, base_z);
    WriteF32(bytes, 60U, 1.0F);
    WriteF32(bytes, 64U, half_width_x);
    WriteF32(bytes, 68U, wall_y);
    WriteF32(bytes, 72U, wall_height_z);
    WriteF32(bytes, 76U, 1.0F);
    WriteU32(bytes, 80U, 2U);
    WriteU32(bytes, 84U, 192U);

    WriteU16(bytes, 100U, 0U);
    WriteU16(bytes, 102U, 1U);
    WriteU16(bytes, 104U, 2U);
    WriteU16(bytes, 116U, 0U);
    WriteU16(bytes, 118U, 2U);
    WriteU16(bytes, 120U, 3U);

    auto write_vtx = [&](const std::size_t off, const float x, const float y, const float z) {
        WriteF32(bytes, off, x);
        WriteF32(bytes, off + 4U, y);
        WriteF32(bytes, off + 8U, z);
        WriteF32(bytes, off + 12U, 1.0F);
    };
    write_vtx(128U, -half_width_x, wall_y, base_z);
    write_vtx(144U, half_width_x, wall_y, base_z);
    write_vtx(160U, half_width_x, wall_y, wall_height_z);
    write_vtx(176U, -half_width_x, wall_y, wall_height_z);

    WriteU32(bytes, 192U, 0U);
    WriteU32(bytes, 196U, 1U);
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeVumThreeLayerMicroDetailUsn1(
    const std::string_view base_tex_name,
    const std::string_view add_tex_name,
    const std::string_view sub_tex_name,
    const float min_x, const float max_x, const float min_y, const float max_y,
    const std::uint32_t add_fix, const std::uint32_t sub_fix)
{
    constexpr std::string_view kUnusedName = "UNUSED.TGA";
    const std::size_t raw_names_bytes =
        (kUnusedName.size() + 1U) + (base_tex_name.size() + 1U) +
        (add_tex_name.size() + 1U) + (sub_tex_name.size() + 1U);
    constexpr std::uint32_t kNameCount = 4U;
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
    const std::uint32_t payload_b = payload_a + 256U;

    auto append_vif_code = [](std::vector<std::byte>& out,
                              const std::uint8_t cmd,
                              const std::uint8_t num,
                              const std::uint16_t immediate) {
        out.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(immediate & 0xFFU)));
        out.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((immediate >> 8U) & 0xFFU)));
        out.push_back(static_cast<std::byte>(num));
        out.push_back(static_cast<std::byte>(cmd));
    };
    auto append_u16 = [](std::vector<std::byte>& out, const std::uint16_t value) {
        out.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(value & 0xFFU)));
        out.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((value >> 8U) & 0xFFU)));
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

    append_vif_code(final_payload, 0x6CU, 6U, 0U);
    AppendF32(final_payload, min_x);
    AppendF32(final_payload, min_y);
    AppendF32(final_payload, 0.0F);
    AppendF32(final_payload, 1.0F);
    AppendF32(final_payload, max_x);
    AppendF32(final_payload, max_y);
    AppendF32(final_payload, 1.0F);
    AppendF32(final_payload, 1.0F);
    for (int slot = 0; slot < 12; ++slot)
        AppendU32(final_payload, 2U);
    AppendU32(final_payload, 0x8004U);
    AppendU32(final_payload, (std::uint32_t{1U} << 21U) | (std::uint32_t{1U} << 20U));
    AppendU32(final_payload, 0U);
    AppendU32(final_payload, 0U);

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
    final_payload.resize(final_payload.size() + 32U, std::byte{0U});

    const std::uint32_t primary_end =
        payload_b + static_cast<std::uint32_t>(final_payload.size());
    std::vector<std::byte> bytes(primary_end + 16U, std::byte{0U});
    WriteText(bytes, 0U, "VUMS");
    WriteU32(bytes, 4U, 2U);
    WriteU32(bytes, 12U, 3U);
    WriteU32(bytes, 16U, 1U);
    WriteU32(bytes, 20U, kNameCount);
    WriteU32(bytes, 24U, 2U);
    WriteU32(bytes, 28U, 1U);
    WriteU32(bytes, 80U, names_end);
    WriteU32(bytes, 84U, materials_end);
    WriteU32(bytes, 88U, primary_end);
    WriteU32(bytes, 92U, payload_a);
    WriteU32(bytes, 96U, payload_b);

    std::size_t name_cursor = 112U;
    WriteText(bytes, name_cursor, kUnusedName);
    name_cursor += kUnusedName.size() + 1U;
    WriteText(bytes, name_cursor, base_tex_name);
    name_cursor += base_tex_name.size() + 1U;
    WriteText(bytes, name_cursor, add_tex_name);
    name_cursor += add_tex_name.size() + 1U;
    WriteText(bytes, name_cursor, sub_tex_name);

    constexpr std::uint32_t kInactive = 0xFFFFFFFFU;
    WriteText(bytes, first_material, "MTRL");
    WriteU32(bytes, first_material + 56U, 0U);
    WriteU32(bytes, first_material + 60U, kInactive);
    WriteU32(bytes, first_material + 64U, kInactive);
    WriteU32(bytes, first_material + 68U, kInactive);
    WriteU32(bytes, first_material + 72U, 2U);
    WriteU32(bytes, first_material + 76U, kInactive);
    WriteU32(bytes, first_material + 80U, kInactive);
    WriteU32(bytes, first_material + 84U, kInactive);
    WriteU32(bytes, first_material + 88U, 1U);

    // 3-layer [2, 12, 14] road micro-detail material (+0x68 Additive, -0x62 Subtractive).
    WriteText(bytes, second_material, "MTRL");
    WriteU32(bytes, second_material + 56U, 1U);
    WriteU32(bytes, second_material + 60U, 2U);
    WriteU32(bytes, second_material + 64U, 3U);
    WriteU32(bytes, second_material + 68U, kInactive);
    WriteU32(bytes, second_material + 72U, 2U);
    WriteU32(bytes, second_material + 76U, 12U);
    WriteU32(bytes, second_material + 80U, 14U);
    WriteU32(bytes, second_material + 84U, kInactive);
    WriteU32(bytes, second_material + 88U, 3U);

    WriteU32(bytes, metadata_t + 8U, metadata_q);
    WriteU32(bytes, metadata_t + 12U, 1U);
    WriteU32(bytes, metadata_q + 4U, payload_a);
    // Pass 0: 0x44 base, Pass 1: 0x68 (+FIX), Pass 2: 0x62 (-FIX).
    WriteU32(bytes, payload_a + 0x20U, 0x44U);
    WriteU32(bytes, payload_a + 0x24U, 0U);
    WriteU32(bytes, payload_a + 0x28U, 0x42U);
    WriteU32(bytes, payload_a + 0x2CU, 0U);

    WriteU32(bytes, payload_a + 0x30U, 0x68U);
    WriteU32(bytes, payload_a + 0x34U, add_fix);
    WriteU32(bytes, payload_a + 0x38U, 0x42U);
    WriteU32(bytes, payload_a + 0x3CU, 0U);

    WriteU32(bytes, payload_a + 0x40U, 0x62U);
    WriteU32(bytes, payload_a + 0x44U, sub_fix);
    WriteU32(bytes, payload_a + 0x48U, 0x42U);
    WriteU32(bytes, payload_a + 0x4CU, 0U);

    WriteU32(bytes, payload_a + 0x74U, payload_b + 16U);
    WriteU32(bytes, metadata_q + 12U, primary_end - 28U);
    WriteU32(bytes, metadata_p, primary_end - 24U);
    WriteU32(bytes, payload_a + 0xF4U, primary_end - 16U);
    WriteU32(bytes, metadata_p + 8U, primary_end - 8U);
    WriteU32(bytes, metadata_p + 12U, primary_end - 4U);
    std::copy(final_payload.begin(), final_payload.end(),
        bytes.begin() + static_cast<std::ptrdiff_t>(payload_b));
    std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(primary_end), bytes.end(),
        std::byte{0xA5U});
    return bytes;
}

void TestWave32SpringArmMicroDetailWeaponSwapNpcStaggerPauseDossierAndCoopPeer(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave32_full_tracks_abcd_root";
    const std::filesystem::path level_dir = root / "GAMEDATA" / "YEMEN1";
    const std::filesystem::path shared_dir = root / "GAMEDATA" / "SHARED";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "ITALY", 2U, true, false),
        "Wave 32 root header + secondary ITALY level write cleanly");

    // Cell 0: walkable floor + 3-layer [2, 12, 14] (+0x68 FIX=24 -> alpha=48, -0x62 FIX=16 -> alpha=32) road micro-detail.
    // Cell 1: vertical .COL wall at y = -3.6F directly behind player spawn (0, 0, 0) facing +Y!
    const std::vector<std::byte> col_floor = MakeWalkableFloorCol(48.0F, 0.0F);
    const std::vector<std::byte> col_rear_wall = MakeVerticalWallCol(-3.6F, 12.0F, 12.0F);
    const std::vector<std::byte> vum_road = MakeVumThreeLayerMicroDetailUsn1(
        "M000.TGA", "DET_ADD.TGA", "DET_SUB.TGA", -8.0F, 8.0F, -2.0F, 18.0F, 24U, 16U);
    const std::vector<std::byte> vum_wall = MakeVumMaterialMatchedUsn1WithBlend(
        "M001.TGA", -8.0F, 8.0F, -4.0F, -3.5F, false, 0U);

    auto push_u8 = [](std::vector<std::byte>& b, const std::uint8_t v) {
        b.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& b, const std::uint16_t v) {
        push_u8(b, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(b, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };

    auto make_actor_skm = [&](const std::int16_t extent) {
        std::vector<std::byte> chunk;
        auto push_vif = [&](const std::uint8_t cmd, const std::uint8_t num,
                            const std::uint16_t imm) {
            AppendU32(chunk, static_cast<std::uint32_t>(imm) |
                                 (static_cast<std::uint32_t>(num) << 16U) |
                                 (static_cast<std::uint32_t>(cmd) << 24U));
        };
        push_vif(0x6CU, 1U, 117U);
        AppendF32(chunk, 0.0F);
        AppendF32(chunk, 1.0F);
        AppendF32(chunk, -1.0F);
        AppendF32(chunk, 16.0F);
        push_vif(0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
        push_u16(chunk, 0U);
        push_u16(chunk, 4U);
        push_u16(chunk, 140U); // bone 1
        push_u16(chunk, 0U);
        push_u16(chunk, 4U);
        push_u16(chunk, 4U);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);
        push_vif(0x05U, 0U, 1U);
        push_vif(0x6DU, 8U, 0x4004U);
        const std::array<std::array<std::int16_t, 3U>, 4U> pts{{
            {0, 0, 0},
            {extent, 0, 0},
            {0, 0, extent},
            {extent, 0, extent},
        }};
        for (const auto& p : pts)
        {
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[0]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[1]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(p[2]) + 32768));
            push_u16(chunk, 32768U);
            push_u16(chunk, 32512U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 33024U);
            push_u16(chunk, 33280U);
        }
        push_vif(0x05U, 0U, 0U);
        push_vif(0x6EU, 1U, 80U);
        push_u8(chunk, 0x80U);
        push_u8(chunk, 0x81U);
        push_u8(chunk, 0x02U);
        push_u8(chunk, 0x03U);
        push_vif(0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            AppendU32(chunk, 0U);
        std::vector<std::byte> file;
        push_u8(file, 1U);
        push_u8(file, 3U);
        push_u8(file, static_cast<std::uint8_t>(chunk.size() / 16U));
        push_u8(file, 4U);
        while ((file.size() % 16U) != 0U)
            push_u8(file, 0U);
        file.insert(file.end(), chunk.begin(), chunk.end());
        return file;
    };

    auto make_synthetic_gun = [](const float barrel_span) {
        std::vector<std::byte> gun;
        gun.reserve(144U);
        for (std::uint32_t j = 0U; j < 4U; ++j)
        {
            AppendF32(gun, 0.0F);
            AppendF32(gun, 0.0F);
            AppendF32(gun, 0.0F);
            AppendF32(gun, 1.0F);
            AppendF32(gun, 0.0F);
            AppendF32(gun, barrel_span * (static_cast<float>(j) / 3.0F));
            AppendF32(gun, 0.0F);
            AppendU32(gun, j == 0U ? 0U : (j - 1U));
        }
        AppendF32(gun, 0.0F);
        AppendF32(gun, 0.0F);
        AppendF32(gun, 0.0F);
        AppendU32(gun, 3U);
        return gun;
    };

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

    auto make_ska = [&](const float z_delta, const float rot_sin) {
        std::vector<std::byte> ska(112U, std::byte{0U});
        WriteU32(ska, 0U, 3U);
        WriteU32(ska, 4U, 2U);
        WriteU32(ska, 8U, 88U);
        WriteU32(ska, 12U, std::bit_cast<std::uint32_t>(0.50F)); // 2 frames -> 0.50s period
        WriteU32(ska, 16U, 1U);
        WriteU32(ska, 32U, 0x1FFFFFU);
        for (int f = 0; f < 2; ++f)
        {
            AppendF32(ska, 0.0F);
            AppendF32(ska, 0.0F);
            AppendF32(ska, f == 0 ? 0.0F : z_delta);
            AppendF32(ska, 0.0F);
            for (int b = 0; b < 21; ++b)
            {
                const float s = f == 0 ? 0.0F : rot_sin;
                const float c = f == 0 ? 1.0F : std::sqrt(std::max(0.0F, 1.0F - s * s));
                AppendF32(ska, 0.0F);
                AppendF32(ska, 0.0F);
                AppendF32(ska, s);
                AppendF32(ska, c);
            }
        }
        return ska;
    };

    auto make_skl = [](const std::string_view part_stem, const std::string_view tex_stem) {
        std::string txt;
        txt += "HERO_BON\r\nPRESET0\r\n";
        txt += part_stem;
        txt += "\r\nHUMANOID.SKEL\r\n";
        for (int p = 0; p < 3; ++p)
        {
            txt += part_stem;
            txt += "\r\n";
            txt += tex_stem;
            txt += "\r\n";
        }
        std::vector<std::byte> out;
        for (const char ch : txt)
            out.push_back(static_cast<std::byte>(ch));
        return out;
    };

    // Build YEMEN1 DATA.POP: daylight SKY: + ENV: (fog_rgb = 0.58, 0.66, 0.78),
    // 3 NPCs sharing 1 model ("alpha_guard.mdl") so multi-bucket staggered pose slots engage,
    // and 1 PLR at (0, 0, 0) facing +Y (with vertical wall right behind at y = -3.6F).
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendText(pop, "TER:");
    AppendU32(pop, 2U);
    for (std::uint32_t i = 0U; i < 2U; ++i)
    {
        AppendU32(pop, 4U);
        AppendU32(pop, 10U * (i + 1U));
        AppendText(pop, i == 0U ? "C000.VUM" : "C001.VUM");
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
    AppendU32(pop, 3U);
    const auto append_npc = [&](const std::uint32_t uid, const float x, const float y) {
        const std::size_t rec_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, uid);
        AppendText(pop, "alpha_guard.mdl");
        pop.push_back(std::byte{0U});
        while (((pop.size() - rec_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendU32(pop, 0xFFFFFF00U);
        AppendU32(pop, 200U);
        AppendU32(pop, 100U);
        AppendF32(pop, x);
        AppendF32(pop, y);
        AppendF32(pop, 0.0F);
    };
    append_npc(0x4101U, -5.0F, 15.0F);
    append_npc(0x4102U, 0.0F, 15.0F);
    append_npc(0x4103U, 5.0F, 15.0F);

    AppendText(pop, "WPN:");
    AppendU32(pop, 0U);

    AppendText(pop, "PLR:");
    AppendU32(pop, 1U);
    {
        const std::size_t plr_start = pop.size();
        AppendU32(pop, 12U);
        AppendU32(pop, 7501U);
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

    AppendText(pop, "SKY:");
    AppendU32(pop, 1U);
    {
        AppendU32(pop, 1U);
        AppendU32(pop, 0x77U);
        const std::size_t name_start = pop.size();
        AppendText(pop, "sky_daylight");
        pop.push_back(std::byte{0U});
        while (((pop.size() - name_start) % 4U) != 0U)
            pop.push_back(std::byte{0U});
        AppendF32(pop, 25.0F);
        AppendF32(pop, 0.0F);
        AppendU32(pop, 0U);
        AppendU32(pop, 0xFFFFFF00U);
    }

    AppendText(pop, "PNT:");
    AppendU32(pop, 0U);
    AppendText(pop, "DIR:");
    AppendU32(pop, 0U);

    // Daylight ENV: fog_rgb = (0.58, 0.66, 0.78) (fog_luma > 0.64 -> full daylight sky dome!).
    AppendText(pop, "ENV:");
    AppendU32(pop, 1U);
    AppendU32(pop, 511U);
    AppendU32(pop, 7U);
    AppendF32(pop, 0.42F);
    AppendF32(pop, 0.46F);
    AppendF32(pop, 0.50F);
    AppendU32(pop, 0U);
    AppendF32(pop, 0.5F);
    AppendF32(pop, 60.0F);
    AppendF32(pop, 320.0F);
    AppendF32(pop, 0.58F);
    AppendF32(pop, 0.66F);
    AppendF32(pop, 0.78F);
    for (int w = 12; w <= 18; ++w)
        AppendU32(pop, 0U);

    for (const std::string_view tag : {"NOD:", "CAM:", "NIS:", "INV:", "BUG:"})
    {
        AppendText(pop, tag);
        AppendU32(pop, 0U);
    }

    const std::array<HogMember, 2U> c0_members{{
        {.name = "C000.VUM", .payload = vum_road},
        {.name = "F000.COL", .payload = col_floor},
    }};
    const std::array<HogMember, 2U> c1_members{{
        {.name = "C001.VUM", .payload = vum_wall},
        {.name = "F001.COL", .payload = col_rear_wall},
    }};
    const std::vector<HogMember> data_members{
        {.name = "C000.HOG", .payload = MakeHog(c0_members, 11U)},
        {.name = "C001.HOG", .payload = MakeHog(c1_members, 11U)},
        {.name = "HERO.SKL", .payload = make_skl("HERO_BODY", "HERO_TEX")},
        {.name = "HERO_BODY.SKM", .payload = make_actor_skm(256)},
        {.name = "ALPHA_GUARD.SKL", .payload = make_skl("ALPHA_BODY", "ALPHA_TEX")},
        {.name = "ALPHA_BODY.SKM", .payload = make_actor_skm(320)},
        {.name = "GUN_CARBINE_WPN.GUN", .payload = make_synthetic_gun(2.45F)},
        {.name = "CARBINE_WPN.SKM", .payload = MakeWeaponStripSkm(1.15F, 0.12F, 0.18F)},
        {.name = "GUN_PISTOL_WPN.GUN", .payload = make_synthetic_gun(0.65F)},
        {.name = "PISTOL_WPN.SKM", .payload = MakeWeaponStripSkm(0.52F, 0.08F, 0.14F)},
    };
    const std::vector<HogMember> tex_members{
        {.name = "M000.TDX", .payload = MakeDirect24Tdx8x8(88U)},
        {.name = "M001.TDX", .payload = MakeDirect24Tdx8x8(72U)},
        {.name = "DET_ADD.TDX", .payload = MakeDirect24Tdx8x8(164U)},
        {.name = "DET_SUB.TDX", .payload = MakeDirect24Tdx8x8(52U)},
        {.name = "HERO_TEX.TDX", .payload = MakeDirect24Tdx8x8(44U)},
        {.name = "ALPHA_TEX.TDX", .payload = MakeDirect24Tdx8x8(116U)},
        {.name = "CARBINE_WPN.TDX", .payload = MakeDirect24Tdx8x8(144U)},
        {.name = "PISTOL_WPN.TDX", .payload = MakeDirect24Tdx8x8(192U)},
    };
    const std::vector<HogMember> shared_members{
        {.name = "HUMANOID.SKEL", .payload = skel_file},
        {.name = "IDLE.SKA", .payload = make_ska(0.03F, 0.10F)},
        {.name = "WALK.SKA", .payload = make_ska(0.07F, 0.18F)},
        {.name = "CROUCH.SKA", .payload = make_ska(0.05F, 0.14F)},
        {.name = "AIM.SKA", .payload = make_ska(0.09F, 0.22F)},
        {.name = "DOWN.SKA", .payload = make_ska(-0.18F, 0.38F)},
    };
    Check(WriteFileBytes(level_dir / "DATA.POP", pop) &&
              WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
              WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
              WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({})) &&
              WriteFileBytes(shared_dir / "COMMON.HOG", MakeHog(shared_members)),
        "Wave 32 full Tracks A/B/C/D synthetic YEMEN1 level writes cleanly");

    omega::runtime::RuntimeSettings w32_settings = settings;
    w32_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "YEMEN1";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("");
    Check(started.has_value() && cfg.has_value(),
        started ? "Wave 32 content starts cleanly"
                : ("Wave 32 content starts cleanly: " + started.error().message));
    if (!started || !cfg)
        return;

    {
    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w32_settings, std::move(*started));
    Check(created.has_value(), "Wave 32 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 32 enters DiagnosticPlay cleanly");

    const std::size_t baseline_meshes = Access::HostMeshSnapshot(app).resident_slots;

    // 1. Track A: Camera BVH Right-Shoulder Spring-Arm Clamp against rear wall at y = -3.6F,
    //    close-wall (< 3.4m) local player self-occlusion suppression, 3-layer [2, 12, 14]
    //    (+0x68/-0x62) mesh-UV road micro-detail overlays, and daylight sky dome!
    {
        const auto count_local_player_draws = [&]() noexcept {
            std::size_t count = 0U;
            for (const auto& c : Access::ActiveMeshDrawList(app).commands())
            {
                if (Access::MatchesNonSandboxPlayerActorMesh(app, c.mesh) &&
                    std::fabs(c.world_origin.y) < 3.0F)
                {
                    ++count;
                }
            }
            return count;
        };

        const auto clamped_eye = Access::CurrentRenderAtmosphere(app).camera_world_position;
        Check(clamped_eye.y > -3.55F && clamped_eye.y < -1.20F &&
                  clamped_eye.x > 0.90F && clamped_eye.x < 1.35F,
            "Wave 32 Track A BVH right-shoulder (+1.15m) spring-arm pulls follow camera in front of y=-3.6F rear wall");
        Check(!Access::HasLocalPlayerProjection(app),
            "Suppressed actors leave no stale waypoint exclusion");
        Check(count_local_player_draws() == 0U,
            "Wave 32 Track A suppresses local player body/weapon draws when rear wall clamps camera closer than 3.4m");

        // Rotate aim to -X (open space at +X behind player with no wall) -> camera springs out past +6.5F
        // and local player actor mesh reappears cleanly! Keep -X aim so unobstructed Track B weapon swaps draw!
        Check(Access::SetNonSandboxAimForward(app, {-1.0F, 0.0F, 0.0F}),
            "Wave 32 Track A rotates player aim toward -X");
        const auto open_eye = Access::CurrentRenderAtmosphere(app).camera_world_position;
        Check(Access::HasLocalPlayerProjection(app),
            "The restored player publishes its current projection for waypoint layout");
        Check(open_eye.x > 6.5F && count_local_player_draws() > 0U,
            "Wave 32 Track A follow camera extends to full unclamped 8.0m distance and restores local player draw when unobstructed");

        bool saw_micro_add = false;
        bool saw_micro_sub = false;
        bool saw_sky_dome = false;
        for (const auto& c : Access::ActiveMeshDrawList(app).commands())
        {
            if (c.blend_mode == omega::runtime::RenderMeshBlendMode::Additive &&
                !c.spherical_reflection_uv && c.fog_enabled && c.color.alpha == 48U)
            {
                saw_micro_add = true;
            }
            if (c.blend_mode == omega::runtime::RenderMeshBlendMode::Subtractive &&
                !c.spherical_reflection_uv && c.fog_enabled && c.color.alpha == 32U)
            {
                saw_micro_sub = true;
            }
            if (!c.fog_enabled &&
                c.address_mode == omega::runtime::RenderMeshAddressMode::Clamp &&
                c.blend_mode == omega::runtime::RenderMeshBlendMode::OpaqueCutout)
            {
                saw_sky_dome = true;
            }
        }
        Check(app.NonSandboxVumMicroDetailBatchCount() == 2U &&
                  Access::VumReflectionBatchCount(app) == 0U &&
                  saw_micro_add && saw_micro_sub,
            "Wave 32 Track A 3-layer [2,12,14] (+0x68/-0x62) road emits mesh-UV Additive (alpha=48) and Subtractive (alpha=32) micro-detail draws with 0 false reflection draws");
        Check(saw_sky_dome,
            "Wave 32 Track A Enhanced PC emits unclipped daylight SKY: dome draw");
    }

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w32_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        return step_one();
    };

    const ScopedWindowFocusLossDisabled focus_guard;

    // 2. Track B: Active Loadout 3D Weapon-Mesh Swap (Primary / Sidearm / Gadget) + Dynamic HUD Weapon Silhouette!
    {
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        Check(app.LoadedPlayerWeaponCount() == 2U,
            "Wave 32 Track B loads 2 .GUN-backed weapon meshes (Carbine slot 0 + Sidearm slot 1)");
        const auto wpn_mesh0 = Access::NonSandboxPlayerWeaponMesh(app, 0U);
        const auto wpn_mesh1 = Access::NonSandboxPlayerWeaponMesh(app, 1U);
        Check(wpn_mesh0.valid() && wpn_mesh1.valid() && wpn_mesh0 != wpn_mesh1,
            "Wave 32 Track B primary and sidearm upload distinct GPU weapon mesh handles");

        auto find_player_weapon_draw = [&]() -> std::optional<omega::runtime::RenderMeshDrawCommand> {
            for (const auto& c : Access::ActiveMeshDrawList(app).commands())
            {
                if ((c.mesh == wpn_mesh0 || c.mesh == wpn_mesh1) &&
                    std::fabs(c.world_origin.y) < 3.0F)
                {
                    return c;
                }
            }
            return std::nullopt;
        };

        Access::RefreshEnhancedHudDirect(app);
        const auto hud_hash_primary = Access::EnhancedHudStateHash(app);
        const auto draw_primary = find_player_weapon_draw();

        // Press 2 -> Sidearm!
        Check(tap(SDL_SCANCODE_2), "Wave 32 Track B key 2 switches active slot to Sidearm");
        const auto hud_hash_sidearm = Access::EnhancedHudStateHash(app);
        const auto draw_sidearm = find_player_weapon_draw();

        // Press 3 -> Gadget (compact 0.42x rotated fallback on 2-weapon level with 0 extra GPU mesh slots)!
        Check(tap(SDL_SCANCODE_3), "Wave 32 Track B key 3 switches active slot to Gadget");
        const auto hud_hash_gadget = Access::EnhancedHudStateHash(app);
        const auto draw_gadget = find_player_weapon_draw();

        // Press 1 -> back to Primary!
        Check(tap(SDL_SCANCODE_1), "Wave 32 Track B key 1 switches active slot back to Primary");

        Check(draw_primary.has_value() && draw_sidearm.has_value() && draw_gadget.has_value() &&
                  draw_primary->mesh == wpn_mesh0 &&
                  draw_sidearm->mesh == wpn_mesh1 &&
                  draw_gadget->object_to_clip != draw_primary->object_to_clip &&
                  draw_gadget->object_to_clip != draw_sidearm->object_to_clip,
            "Wave 32 Track B switching Primary -> Sidearm -> Gadget swaps 3D held weapon mesh and compact Gadget transform");
        Check(hud_hash_primary.has_value() && hud_hash_sidearm.has_value() && hud_hash_gadget.has_value() &&
                  *hud_hash_primary != *hud_hash_sidearm &&
                  *hud_hash_sidearm != *hud_hash_gadget &&
                  *hud_hash_primary != *hud_hash_gadget &&
                  Access::HostMeshSnapshot(app).resident_slots == baseline_meshes,
            "Wave 32 Track B EnhancedTacticalHud weapon_silhouette updates dirty hash across Primary/Sidearm/Gadget with 0 mesh churn");
    }

    // 3. Track B: Per-NPC .SKA Animation Staggering & Downed Squadmate Isolation!
    {
        Check(app.NonSandboxNpcVariantCount() == 1U &&
                  Access::NonSandboxNpcVariantPoseSlotCount(app, 0U) == 3U &&
                  Access::CountNonSandboxNpcVariantTextures(app) == 1U,
            "Wave 32 Track B pre-allocates 3 staggered pose slots for 3-NPC variant while sharing 1 texture slot");

        auto find_npc_mesh_at_x = [&](const float target_x) -> omega::runtime::RenderMeshHandle {
            for (const auto& c : Access::ActiveMeshDrawList(app).commands())
            {
                if (std::fabs(c.world_origin.y - 15.0F) < 9.0F &&
                    std::fabs(c.world_origin.x - target_x) < 1.5F &&
                    c.mesh != Access::NonSandboxPlayerWeaponMesh(app, 0U) &&
                    c.mesh != Access::NonSandboxPlayerWeaponMesh(app, 1U))
                {
                    return c.mesh;
                }
            }
            return {};
        };

        const auto npc0_mesh_alive = find_npc_mesh_at_x(-5.0F);
        const auto npc1_mesh_alive = find_npc_mesh_at_x(0.0F);
        Check(npc0_mesh_alive.valid() && npc1_mesh_alive.valid() &&
                  npc0_mesh_alive != npc1_mesh_alive,
            "Wave 32 Track B Phase A (npc 0) and Phase B (npc 1) squadmates bind distinct staggered .SKA GPU meshes");

        // Down NPC 0 while NPC 1 & NPC 2 stay alive: NPC 0 must bind a dedicated Downed mesh slot
        // while alive NPC 1 continues advancing its own non-downed mesh handle with constant resident_slots!
        Check(Access::SetNonSandboxNpcAlive(app, 0U, false) && step_one(),
            "Wave 32 Track B downs NPC 0 and advances 1 simulation step");
        const auto npc0_mesh_down = find_npc_mesh_at_x(-5.0F);
        const auto npc1_mesh_step1 = find_npc_mesh_at_x(0.0F);
        Check(step_one(), "Wave 32 Track B advances second step with mixed downed + alive squad");
        const auto npc1_mesh_step2 = find_npc_mesh_at_x(0.0F);
        Check(npc0_mesh_down.valid() && npc1_mesh_step1.valid() && npc1_mesh_step2.valid() &&
                  npc0_mesh_down != npc1_mesh_step1 &&
                  npc1_mesh_step2 != npc1_mesh_step1 &&
                  Access::HostMeshSnapshot(app).resident_slots == baseline_meshes,
            "Wave 32 Track B downed NPC 0 uses dedicated Downed clip while alive NPC 1 keeps animating with constant GPU mesh residency");
    }

    // 4. Track C: Live Tactical Mission Dossier in PcPauseMenu!
    {
        Access::RefreshEnhancedHudDirect(app);
        const std::size_t pre_pause_textures = Access::HostGpuSnapshot(app).textures.resident_slots;
        const std::size_t live_3d_draws = Access::ActiveMeshDrawList(app).commands().size();
        Check(tap(SDL_SCANCODE_P) && app.pause_menu_open(),
            "Wave 32 Track C P opens Pause Menu over live YEMEN1 mission");
        const auto pause_px = Access::PcPauseMenuPixels(app);
        std::size_t dossier_lit_pixels = 0U;
        if (pause_px.size() == 640U * 448U * 4U)
        {
            for (std::uint32_t y = 96U; y < 388U; ++y)
            {
                for (std::uint32_t x = 316U; x < 604U; ++x)
                {
                    const std::size_t idx = (static_cast<std::size_t>(y) * 640U + x) * 4U;
                    if (pause_px[idx + 0U] >= 120U || pause_px[idx + 1U] >= 140U ||
                        pause_px[idx + 2U] >= 160U)
                    {
                        ++dossier_lit_pixels;
                    }
                }
            }
        }
        Check(pause_px.size() == 640U * 448U * 4U &&
                  pause_px[3U] < 255U &&
                  dossier_lit_pixels > 400U &&
                  Access::ActiveMeshDrawList(app).commands().size() == live_3d_draws,
            "Wave 32 Track C Pause Menu rasterizes right-hand Tactical Mission Dossier over translucent glass backdrop and live 3D scene");
        Check(tap(SDL_SCANCODE_P) && !app.pause_menu_open() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == pre_pause_textures,
            "Wave 32 Track C closing Pause Menu releases overlay texture with 0 leaks");
    }

    // 5. Track D: Non-Sandbox Co-Op LAN Peer Smooth Shading, Fixed atan2(x, y) Yaw, & Allied kind=4 Radar Blip!
    {
        omega::multiplayer_net::MpSessionRunner ext_host;
        const omega::multiplayer_net::MpSessionRunnerHostConfig host_cfg{
            .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
            .session_id = 3201U,
            .lobby_name = "W32COOP",
            .host_player_name = "BravoHost",
            .match_seed = 32U,
            .tick_rate_hz = 60U,
            .auto_start_when_ready = true,
            .min_players_to_auto_start = 2U,
        };
        Check(ext_host.StartHost(host_cfg, 0U).has_value() &&
                  ext_host.SetReady(true, ext_host.current_time_ms()).has_value(),
            "Wave 32 Track D loopback co-op host starts cleanly");
        const std::uint16_t host_port = ext_host.bound_endpoint().port;

        auto app_client = std::make_unique<omega::multiplayer_net::MpSessionRunner>();
        const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
            .host_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(host_port),
            .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
            .player_name = "AlphaClient",
            .client_nonce = 77U,
            .auto_ready = true,
        };
        Check(app_client->StartClient(client_cfg, 0U).has_value(),
            "Wave 32 Track D loopback co-op client starts cleanly");

        bool in_match = false;
        for (int i = 0; i < 80 && !in_match; ++i)
        {
            static_cast<void>(ext_host.Step(0.02, {}));
            static_cast<void>(app_client->Step(0.02, {}));
            if (ext_host.ViewModel().state == omega::multiplayer::MpSessionState::InMatch &&
                app_client->ViewModel().state == omega::multiplayer::MpSessionState::InMatch)
            {
                in_match = true;
            }
        }
        Check(in_match, "Wave 32 Track D loopback host and client enter InMatch cleanly");

        Access::RefreshEnhancedHudDirect(app);
        const auto hud_hash_before_peer = Access::EnhancedHudStateHash(app);

        // Aim local player along +X (1, 0, 0) -> fixed atan2(aim[0], aim[1]) MUST replicate +pi/2 (~1.5708 rad),
        // whereas the old swapped atan2(aim[1], aim[0]) bug replicated 0.0 rad!
        Check(Access::SetNonSandboxAimForward(app, {1.0F, 0.0F, 0.0F}) &&
                  Access::AttachNonSandboxMpSessionForTest(app, std::move(app_client), false),
            "Wave 32 Track D attaches InMatch client session to NonSandboxTacticalRuntime with +X aim");

        constexpr float kPeerX = 6.0F;
        constexpr float kPeerY = 8.0F;
        constexpr float kPeerZ = 1.6F;
        constexpr float kPeerYaw = -0.65F;
        std::uint32_t host_tick = 0U;
        const auto make_peer_pose = [&]() {
            return omega::multiplayer::SandboxActorPoseFrame{
                .peer_slot = 0U,
                .tick = ++host_tick,
                .pos = {kPeerX, kPeerY, kPeerZ},
                .yaw_radians = kPeerYaw,
                .anim_phase = 0.20F,
                .hp = 100.0F,
                .flags = omega::multiplayer::kSandboxPoseFlagMoving,
                .objective_mask = 0U,
            };
        };
        for (int i = 0; i < 24; ++i)
        {
            static_cast<void>(ext_host.Step(0.02, make_peer_pose()));
            Check(step_one(), "Wave 32 Track D co-op non-sandbox step advances cleanly");
            const auto interp = Access::NonSandboxRemotePeerInterpolatedPose(app);
            if (i >= 12 &&
                Access::NonSandboxMpRemotePeerCount(app) == 1U &&
                interp.has_value() &&
                std::fabs(interp->pos[0U] - kPeerX) < 0.05F &&
                std::fabs(interp->pos[1U] - kPeerY) < 0.05F &&
                !ext_host.RemotePeerSnapshots().empty() &&
                ext_host.RemotePeerSnapshots()[0U].has_pose)
            {
                break;
            }
        }
        static_cast<void>(ext_host.Step(0.02, make_peer_pose()));
        Check(step_one(), "Wave 32 Track D final converged co-op step advances cleanly");
        Access::RefreshEnhancedHudDirect(app);

        const auto host_peers = ext_host.RemotePeerSnapshots();
        const bool fixed_yaw_replicated =
            !host_peers.empty() && host_peers[0U].has_pose &&
            std::fabs(host_peers[0U].latest_pose.yaw_radians - 1.5707963F) < 0.08F;

        bool saw_smooth_cyan_peer_draw = false;
        for (const auto& c : Access::ActiveMeshDrawList(app).commands())
        {
            if (Access::MatchesNonSandboxPlayerActorMesh(app, c.mesh) &&
                std::fabs(c.world_origin.x - kPeerX) < 0.25F &&
                std::fabs(c.world_origin.y - kPeerY) < 0.25F &&
                std::fabs(c.normal_yaw_radians - kPeerYaw) < 0.08F &&
                c.color.red == 156U && c.color.green == 238U && c.color.blue == 255U)
            {
                saw_smooth_cyan_peer_draw = true;
                break;
            }
        }
        const auto hud_hash_with_peer = Access::EnhancedHudStateHash(app);

        Check(fixed_yaw_replicated,
            "Wave 32 Track D non-sandbox local pose publishes atan2(aim_forward[0], aim_forward[1]) (+pi/2 for +X aim)");
        Check(Access::NonSandboxMpRemotePeerCount(app) == 1U && saw_smooth_cyan_peer_draw,
            "Wave 32 Track D non-sandbox renders remote co-op peer via smooth-shaded iso_actor_gpu with allied cyan tint and world_origin/normal_yaw_radians");
        Check(hud_hash_before_peer.has_value() && hud_hash_with_peer.has_value() &&
                  *hud_hash_before_peer != *hud_hash_with_peer,
            "Wave 32 Track D allied co-op peer appends kind=4 radar blip and updates EnhancedTacticalHud dirty hash");

        ext_host.Stop(ext_host.current_time_ms());
    }

    Check(Access::MountedShotUsesFiringPose(app),
        "Mounted shot uses the rifle pose once and preserves NPC, slot-switch and close-hit origins");
    Check(Access::CloseCameraPreservesIncomingFire(app),
        "Close camera hides detached local shot effects and keeps incoming beams and flashes");
    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 32 teardown stops co-op runner and releases all GPU meshes with zero leaks");
    }

    // 6. Track C (separate OmegaApp lifetime after outer ~OmegaApp() SDL_Quit):
    //    Verify zero-overhead-when-unset OPENOMEGA_PREVIEW_IPCA_VIEW=pause seam auto-enters
    //    DiagnosticPlay and opens Pause Menu + Dossier over live 3D on default CurrentFrontEnd Run()!
    {
        const ScopedProcessEnvVar pause_preview_env("OPENOMEGA_PREVIEW_IPCA_VIEW", "pause");
        auto started_preview = omega::runtime::StartContent(opts);
        auto cfg_preview = omega::runtime::ParseConfigText("");
        Check(started_preview.has_value() && cfg_preview.has_value(),
            "Wave 32 Track C pause preview content starts cleanly");
        if (started_preview && cfg_preview)
        {
            auto preview_created = Access::CreateNonSandbox(
                std::move(*cfg_preview), w32_settings, std::move(*started_preview));
            Check(preview_created.has_value(),
                "Wave 32 Track C pause preview app creates cleanly");
            if (preview_created)
            {
                auto preview_app = std::move(*preview_created);
                Check(preview_app.Run(2).has_value() &&
                          preview_app.pause_menu_open() &&
                          !preview_app.ipca_preview_panel_active() &&
                          Access::ActiveFrontEndDrawCommandCount(preview_app) == 1U &&
                          Access::ActiveFrontEndDrawList(preview_app).commands()[0U].alpha_blend &&
                          !Access::ActiveMeshDrawList(preview_app).commands().empty(),
                    "Wave 32 Track C OPENOMEGA_PREVIEW_IPCA_VIEW=pause auto-launches live 3D level with translucent Pause Dossier");
                Access::ReleaseDiagnosticScene(preview_app);
                Check(Access::HostMeshSnapshot(preview_app).resident_slots == 0U,
                    "Wave 32 Track C pause preview app tears down with 0 GPU mesh leaks");
            }
        }
    }
}

[[nodiscard]] omega::content::FrontEndScreenBundle MakeSyntheticVanillaFontTitleBundle()
{
    using omega::asset::Float3IR;
    using omega::asset::FrontendColorRgba8IR;
    using omega::asset::FrontendTriangleIR;
    using omega::asset::FrontendVisualDocumentIR;
    using omega::asset::FrontendVisualNodeIR;
    using omega::asset::FrontendWidgetBindingIR;
    using omega::asset::FrontendWidgetDocumentIR;
    using omega::asset::FrontendWidgetIR;
    using omega::asset::FrontendWidgetKind;
    using omega::content::FrontEndScreenBundle;
    using omega::content::FrontEndTextureAlphaMode;
    using omega::content::FrontEndVisualScope;
    using omega::content::detail::FrontEndScreenBundleTestAccess;

    FrontendVisualNodeIR root{
        .identifier = "ROOT_root",
        .transform_values = {
            1.0F, 0.0F, 0.0F,
            0.0F, 1.0F, 0.0F,
            0.0F, 0.0F, 1.0F,
            0.0F, 0.0F, 0.0F,
        },
        .positions = {
            Float3IR{.x = -320.0F, .y = 224.0F, .z = 17.0F},
            Float3IR{.x = 320.0F, .y = 224.0F, .z = 17.0F},
            Float3IR{.x = 320.0F, .y = -224.0F, .z = 17.0F},
            Float3IR{.x = -320.0F, .y = -224.0F, .z = 17.0F},
        },
        .uvs = {{.u = 0.0F, .v = 0.0F}},
        .colors = {FrontendColorRgba8IR{.red = 8U, .green = 20U, .blue = 56U, .alpha = 255U}},
        .triangles = {
            FrontendTriangleIR{
                .position_indices = {0U, 1U, 2U},
                .uv_indices = {0U, 0U, 0U},
                .color_indices = {0U, 0U, 0U},
            },
            FrontendTriangleIR{
                .position_indices = {0U, 2U, 3U},
                .uv_indices = {0U, 0U, 0U},
                .color_indices = {0U, 0U, 0U},
            },
        },
    };
    FrontendVisualDocumentIR visual_doc{.root = std::move(root)};
    auto scope = FrontEndScreenBundleTestAccess::MakeScope(
        std::move(visual_doc), FrontEndVisualScope::ResourceSet{"ROOT_root"}, {});
    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE", std::move(scope));

    FrontendWidgetIR root_widget{
        .kind = FrontendWidgetKind::Container,
        .identifier = "ROOT",
        .rectangle = {.left = -320.0F, .top = 224.0F, .width = 640.0F, .height = 448.0F},
        .visible = true,
        .enabled = true,
        .binding = FrontendWidgetBindingIR{
            .transform_values = {
                1.0F, 0.0F, 0.0F,
                0.0F, 1.0F, 0.0F,
                0.0F, 0.0F, 1.0F,
                0.0F, 0.0F, 0.0F,
            },
        },
    };

    // Build a 128x64 synthetic Indexed8 font atlas (16x8 grid of 8x8 glyph cells) for 0x21..0x7E.
    constexpr std::uint32_t kAtlasW = 128U;
    constexpr std::uint32_t kAtlasH = 64U;
    omega::asset::IndexedImageIR atlas_img{};
    atlas_img.width = kAtlasW;
    atlas_img.height = kAtlasH;
    atlas_img.source_encoding = omega::asset::IndexedImageEncoding::Indexed8;
    atlas_img.palette = {
        omega::asset::RawGsRgba8{.red = 0U, .green = 0U, .blue = 0U, .alpha = 0U},
        omega::asset::RawGsRgba8{.red = 255U, .green = 255U, .blue = 255U, .alpha = 0x80U},
    };
    atlas_img.palette.resize(256U,
        omega::asset::RawGsRgba8{.red = 0U, .green = 0U, .blue = 0U, .alpha = 0U});
    atlas_img.indices.assign(static_cast<std::size_t>(kAtlasW) * kAtlasH, std::uint8_t{0U});

    omega::retail::FntV3IR fnt{};
    fnt.atlas_reference = "DEFAULT.TDX";
    fnt.space_advance = 5;
    constexpr std::size_t kGlyphCount = 94U; // 0x21 ('!') .. 0x7E ('~'), 6 rows of 16x8 cells
    fnt.glyphs.reserve(kGlyphCount);
    for (std::size_t gi = 0U; gi < kGlyphCount; ++gi)
    {
        const std::uint32_t cell_x = static_cast<std::uint32_t>(gi % 16U) * 8U;
        const std::uint32_t cell_y = static_cast<std::uint32_t>(gi / 16U) * 8U;
        for (std::uint32_t py = 1U; py < 7U; ++py)
        {
            for (std::uint32_t px = 1U; px < 7U; ++px)
            {
                const bool border = (px == 1U || px == 6U || py == 1U || py == 6U);
                bool interior = false;
                if (!border)
                {
                    const std::uint32_t bit_idx = (py - 2U) * 4U + (px - 2U);
                    interior = (bit_idx < 8U)
                        ? (((static_cast<std::uint32_t>(gi) >> bit_idx) & 1U) != 0U)
                        : (((px + py + static_cast<std::uint32_t>(gi)) & 1U) == 0U);
                }
                if (border || interior)
                {
                    atlas_img.indices[(cell_y + py) * kAtlasW + (cell_x + px)] = 1U;
                }
            }
        }
        fnt.glyphs.push_back(omega::retail::FntV3GlyphIR{
            .u_left = static_cast<float>(cell_x) / static_cast<float>(kAtlasW),
            .u_right = static_cast<float>(cell_x + 7U) / static_cast<float>(kAtlasW),
            .v_top = static_cast<float>(cell_y) / static_cast<float>(kAtlasH),
            .v_bottom = static_cast<float>(cell_y + 8U) / static_cast<float>(kAtlasH),
        });
    }

    FrontEndScreenBundle::FontMap fonts;
    fonts.emplace("DEFAULT.FNT", std::move(fnt));
    FrontEndScreenBundle::TextureMap atlases;
    atlases.emplace("DEFAULT.TDX",
        FrontEndScreenBundleTestAccess::MakeTextureBinding(
            std::move(atlas_img), omega::asset::IndexedImageEncoding::Indexed8,
            FrontEndTextureAlphaMode::UsesPaletteAlpha));

    return FrontEndScreenBundleTestAccess::MakeTitleBundleWithFonts(
        FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes), std::move(fonts), std::move(atlases));
}

[[nodiscard]] std::string ReadFileText(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void TestWave33VanillaDiscVsCustomIpcaUiSwitch(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave33_ui_switch";
    const std::filesystem::path input_path = work_dir / "wave33_input_bindings.cfg";
    const std::filesystem::path cfg_path = work_dir / "wave33_openomega.cfg";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", 2U, true, false) &&
              WriteFileText(cfg_path, "log.minimum_severity=warning\n") &&
              omega::runtime::SaveInputBindingProfileToFile(
                  input_path, omega::runtime::DefaultInputBindingProfile())
                  .has_value(),
        "Wave 33 mounted level + config fixtures write cleanly");

    // 1. In-Game Page 4 Row 7 (UI STYLE) persistence, Home & Pause Tab live switching,
    //    Insert preset preservation, and CPU-cached .FNT bitmap font with 0 GPU leaks.
    {
        omega::runtime::RuntimeSettings w33_settings = settings;
        w33_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();

        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(), "Wave 33 content starts cleanly");
        if (!started || !cfg)
            return;

        auto created = Access::CreateNonSandbox(std::move(*cfg), w33_settings,
            std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, input_path);
        Check(created.has_value(), "Wave 33 non-sandbox app creates cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        Access::SetResolvedRuntimeConfigPath(app, cfg_path);
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 33 enters DiagnosticPlay cleanly");

        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        const auto step_one = [&]() {
            Access::SetNextRunElapsedOverride(app, w33_settings.frame.simulation_step);
            return app.Run(1).has_value();
        };
        const auto tap = [&](const SDL_Scancode code) {
            if (!PushKey(code, true) || !PushKey(code, false))
                return false;
            return step_one();
        };

        // Install synthetic Title bundle with DEFAULT.FNT + DEFAULT.TDX; verify CustomIpca
        // leaves vanilla_ui_font_loaded() == false (zero overhead when unset!).
        Access::InstallRetailBundleForTest(app,
            omega::content::FrontEndScreenKey::Title,
            MakeSyntheticVanillaFontTitleBundle());
        Access::RefreshEnhancedHudDirect(app);
        Check(app.active_ui_theme_style() == omega::runtime::UiThemeStyle::CustomIpca &&
                  !app.vanilla_ui_font_loaded(),
            "Wave 33 default CustomIpca keeps vanilla .FNT font unloaded with zero overhead");

        const auto custom_hud_span = Access::EnhancedHudPixels(app);
        const std::vector<std::uint8_t> custom_hud_pixels(
            custom_hud_span.begin(), custom_hud_span.end());
        const std::size_t hud_tex_baseline = Access::HostGpuSnapshot(app).textures.resident_slots;
        const std::size_t hud_mesh_baseline = Access::HostMeshSnapshot(app).resident_slots;
        Check(!custom_hud_pixels.empty(), "Wave 33 CustomIpca HUD rasterizes non-empty pixels");

        // Open F2 Controls -> Page 4 (']' x3) -> Up wraps 0 -> Row 7 (UI STYLE) -> Enter -> F8 Save -> F2 Close.
        Check(tap(SDL_SCANCODE_F2) && Access::PcControlsOpen(app) &&
                  tap(SDL_SCANCODE_RIGHTBRACKET) && tap(SDL_SCANCODE_RIGHTBRACKET) &&
                  tap(SDL_SCANCODE_RIGHTBRACKET) && Access::PcControlsPage(app) == 3U &&
                  tap(SDL_SCANCODE_UP) && tap(SDL_SCANCODE_RETURN) &&
                  tap(SDL_SCANCODE_F8) && tap(SDL_SCANCODE_F2) && !Access::PcControlsOpen(app),
            "Wave 33 Page 4 Row 7 toggles UI STYLE to VANILLA DISC and saves via F8");

        const std::string saved_cfg_vanilla = ReadFileText(cfg_path);
        const auto vanilla_hud_span = Access::EnhancedHudPixels(app);
        const std::vector<std::uint8_t> vanilla_hud_pixels(
            vanilla_hud_span.begin(), vanilla_hud_span.end());
        Check(app.active_ui_theme_style() == omega::runtime::UiThemeStyle::VanillaDisc &&
                  app.vanilla_ui_font_loaded() &&
                  saved_cfg_vanilla.find("graphics.ui_style") != std::string::npos &&
                  saved_cfg_vanilla.find("vanilla-disc") != std::string::npos &&
                  saved_cfg_vanilla.find("log.minimum_severity") != std::string::npos &&
                  vanilla_hud_pixels.size() == custom_hud_pixels.size() &&
                  vanilla_hud_pixels != custom_hud_pixels &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == hud_tex_baseline &&
                  Access::HostMeshSnapshot(app).resident_slots == hud_mesh_baseline,
            "Wave 33 Page 4 VanillaDisc persists graphics.ui_style=vanilla-disc, loads CPU .FNT font, re-skins HUD, and adds 0 GPU slots");

        // Re-open F2 -> Page 4 -> Up to Row 7 -> Delete resets to CustomIpca -> F8 Save -> F2 Close.
        Check(tap(SDL_SCANCODE_F2) &&
                  tap(SDL_SCANCODE_RIGHTBRACKET) && tap(SDL_SCANCODE_RIGHTBRACKET) &&
                  tap(SDL_SCANCODE_RIGHTBRACKET) &&
                  tap(SDL_SCANCODE_UP) && tap(SDL_SCANCODE_DELETE) &&
                  tap(SDL_SCANCODE_F8) && tap(SDL_SCANCODE_F2) && !Access::PcControlsOpen(app),
            "Wave 33 Page 4 Row 7 Delete + F8 resets UI STYLE back to default CustomIpca");
        const std::string saved_cfg_reset = ReadFileText(cfg_path);
        const auto restored_hud_span = Access::EnhancedHudPixels(app);
        Check(app.active_ui_theme_style() == omega::runtime::UiThemeStyle::CustomIpca &&
                  saved_cfg_reset.find("graphics.ui_style") == std::string::npos &&
                  std::equal(restored_hud_span.begin(), restored_hud_span.end(),
                      custom_hud_pixels.begin(), custom_hud_pixels.end()),
            "Wave 33 resetting UI STYLE strips graphics.ui_style from openomega.cfg and restores CustomIpca HUD pixels");

        // Live Home hotkey toggles CustomIpca -> VanillaDisc, and Insert preserves VanillaDisc across presets!
        Check(tap(SDL_SCANCODE_HOME) &&
                  app.active_ui_theme_style() == omega::runtime::UiThemeStyle::VanillaDisc &&
                  ReadFileText(cfg_path).find("vanilla-disc") != std::string::npos,
            "Wave 33 Home hotkey toggles live in-game HUD to VanillaDisc and persists config");
        Check(tap(SDL_SCANCODE_INSERT) &&
                  app.active_ui_theme_style() == omega::runtime::UiThemeStyle::VanillaDisc &&
                  app.enhanced_hud_active() &&
                  tap(SDL_SCANCODE_INSERT) &&
                  app.active_ui_theme_style() == omega::runtime::UiThemeStyle::VanillaDisc,
            "Wave 33 Insert preset switch preserves VanillaDisc ui_style and keeps Vanilla HUD active in PS2 Classic");

        // Pause Menu Tab & Home toggle live between VanillaDisc and CustomIpca!
        Check(tap(SDL_SCANCODE_P) && app.pause_menu_open(),
            "Wave 33 P opens Pause Menu in VanillaDisc style");
        const auto vanilla_pause_span = Access::PcPauseMenuPixels(app);
        const std::vector<std::uint8_t> vanilla_pause_pixels(
            vanilla_pause_span.begin(), vanilla_pause_span.end());

        Check(tap(SDL_SCANCODE_TAB) && app.pause_menu_open() &&
                  app.active_ui_theme_style() == omega::runtime::UiThemeStyle::CustomIpca,
            "Wave 33 Tab inside Pause Menu Main toggles live to CustomIpca");
        const auto custom_pause_span = Access::PcPauseMenuPixels(app);
        const std::vector<std::uint8_t> custom_pause_pixels(
            custom_pause_span.begin(), custom_pause_span.end());
        Check(!vanilla_pause_pixels.empty() &&
                  custom_pause_pixels.size() == vanilla_pause_pixels.size() &&
                  custom_pause_pixels != vanilla_pause_pixels,
            "Wave 33 Pause Menu rasterizes distinctly between VanillaDisc (.FNT) and CustomIpca");

        Check(tap(SDL_SCANCODE_HOME) && app.pause_menu_open() &&
                  app.active_ui_theme_style() == omega::runtime::UiThemeStyle::VanillaDisc,
            "Wave 33 Home inside Pause Menu Main toggles live back to VanillaDisc");
        const auto vanilla_pause_again = Access::PcPauseMenuPixels(app);
        Check(std::equal(vanilla_pause_again.begin(), vanilla_pause_again.end(),
                  vanilla_pause_pixels.begin(), vanilla_pause_pixels.end()),
            "Wave 33 toggling back to VanillaDisc reproduces exact Vanilla Pause Menu pixels");

        Check(tap(SDL_SCANCODE_P) && !app.pause_menu_open(),
            "Wave 33 P closes Pause Menu cleanly");
        Access::ReleaseDiagnosticScene(app);
        Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
            "Wave 33 in-game scope tears down with 0 GPU mesh leaks");
    }

    // 2. Front-End Home live bidirectional toggle: VanillaDisc <-> CustomIpca
    //    (RetailPreviewActive() == true -> false -> true), plus Wave 34 BriefingRoom Command Center.
    {
        omega::runtime::RuntimeSettings fe_settings = settings;
        fe_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        omega::persistence::SaveDatabaseLimits fe_limits{};
        fe_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        auto fe_persistence = omega::app::NativePersistence::Bootstrap(
            work_dir / "wave33_fe_persistence_db", fe_limits);
        auto cfg_fe = omega::runtime::ParseConfigText("");
        Check(fe_persistence.has_value() && cfg_fe.has_value(),
            "Wave 33 Front-End config and persistence bootstrap cleanly");
        if (fe_persistence && cfg_fe)
        {
            auto created_fe = Access::CreateNonSandbox(
                std::move(*cfg_fe), fe_settings, omega::runtime::ContentStartupState{},
                false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                {}, std::nullopt, std::nullopt,
                std::make_unique<omega::app::NativePersistence>(std::move(*fe_persistence)));
            Check(created_fe.has_value(), "Wave 33 Front-End DeveloperDiagnostics app creates cleanly");
            if (created_fe)
            {
                auto app_fe = std::move(*created_fe);
                const ScopedWindowFocusLossDisabled focus_guard;
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

                Access::InstallRetailBundleForTest(app_fe,
                    omega::content::FrontEndScreenKey::Title,
                    MakeSyntheticVanillaFontTitleBundle());

                Check(app_fe.Run(1).has_value() &&
                          Access::AuthorizeFrontEnd(app_fe).has_value() &&
                          Access::RetailPreviewActive(app_fe) &&
                          !Access::ActiveFrontEndDrawList(app_fe).commands().empty(),
                    "Wave 33 Front-End starts in VanillaDisc decoded Title preview when graphics.ui_style=vanilla-disc");
                const auto* const retail_draw_list_addr =
                    &Access::ActiveFrontEndDrawList(app_fe);

                Check(PushKey(SDL_SCANCODE_HOME, true) && PushKey(SDL_SCANCODE_HOME, false) &&
                          app_fe.Run(1).has_value() &&
                          app_fe.active_ui_theme_style() == omega::runtime::UiThemeStyle::CustomIpca &&
                          !Access::RetailPreviewActive(app_fe) &&
                          &Access::ActiveFrontEndDrawList(app_fe) != retail_draw_list_addr &&
                          !Access::ActiveFrontEndDrawList(app_fe).commands().empty(),
                    "Wave 33 Front-End Home switches live from VanillaDisc preview to CustomIpca project Front-End");

                Check(PushKey(SDL_SCANCODE_HOME, true) && PushKey(SDL_SCANCODE_HOME, false) &&
                          app_fe.Run(1).has_value() &&
                          app_fe.active_ui_theme_style() == omega::runtime::UiThemeStyle::VanillaDisc &&
                          Access::RetailPreviewActive(app_fe) &&
                          &Access::ActiveFrontEndDrawList(app_fe) == retail_draw_list_addr &&
                          !Access::ActiveFrontEndDrawList(app_fe).commands().empty(),
                    "Wave 33 Front-End Home switches live back from CustomIpca to VanillaDisc decoded Title preview");

                // Confirm profile + character so ReduceFrontEnd authorizes FrontEndMode::BriefingRoom.
                const auto mk_fe_profile = Access::ApplyCommand(app_fe, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstProfile});
                const auto sel_fe_profile = Access::ApplyCommand(app_fe, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveProfile,
                    .profile_slot = omega::app::FrontEndProfileSlot::First});
                const auto mk_fe_char = Access::ApplyCommand(app_fe, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
                const auto sel_fe_char = Access::ApplyCommand(app_fe, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveCharacter,
                    .character_slot = omega::app::FrontEndCharacterSlot::First});
                Check(mk_fe_profile.has_value() && sel_fe_profile.has_value() &&
                          mk_fe_char.has_value() && sel_fe_char.has_value(),
                    "Wave 34 Front-End confirms profile and character for BriefingRoom authorization");

                // Wave 34: Entering BriefingRoom in VanillaDisc MUST NOT display TITLESCR.HOG (Title);
                // instead it lazily activates the 640x448 Vanilla Command Center and releases it on Home / exit!
                const std::size_t title_tex_slots =
                    Access::HostGpuSnapshot(app_fe).textures.resident_slots;
                Access::SetFrontEndModeForTest(app_fe, omega::app::FrontEndMode::BriefingRoom);
                Check(app_fe.Run(1).has_value() &&
                          !Access::RetailPreviewActive(app_fe) &&
                          app_fe.vanilla_command_center_active() &&
                          &Access::ActiveFrontEndDrawList(app_fe) ==
                              Access::VanillaCommandCenterDrawListAddr(app_fe) &&
                          &Access::ActiveFrontEndDrawList(app_fe) != retail_draw_list_addr &&
                          Access::HostGpuSnapshot(app_fe).textures.resident_slots ==
                              title_tex_slots + 1U,
                    "Wave 34 BriefingRoom excludes TITLESCR preview and lazily activates Vanilla Command Center");

                Check(PushKey(SDL_SCANCODE_HOME, true) && PushKey(SDL_SCANCODE_HOME, false) &&
                          app_fe.Run(1).has_value() &&
                          app_fe.active_ui_theme_style() == omega::runtime::UiThemeStyle::CustomIpca &&
                          !app_fe.vanilla_command_center_active() &&
                          Access::HostGpuSnapshot(app_fe).textures.resident_slots == title_tex_slots,
                    "Wave 34 BriefingRoom Home switches live to CustomIpca and releases Command Center GPU texture with 0 leaks");

                Check(PushKey(SDL_SCANCODE_HOME, true) && PushKey(SDL_SCANCODE_HOME, false) &&
                          app_fe.Run(1).has_value() &&
                          app_fe.active_ui_theme_style() == omega::runtime::UiThemeStyle::VanillaDisc &&
                          !Access::RetailPreviewActive(app_fe) &&
                          app_fe.vanilla_command_center_active() &&
                          Access::HostGpuSnapshot(app_fe).textures.resident_slots ==
                              title_tex_slots + 1U,
                    "Wave 34 BriefingRoom second Home restores Vanilla Command Center cleanly");

                Access::SetFrontEndModeForTest(app_fe, omega::app::FrontEndMode::Title);
                Check(app_fe.Run(1).has_value() &&
                          !app_fe.vanilla_command_center_active() &&
                          Access::RetailPreviewActive(app_fe) &&
                          Access::HostGpuSnapshot(app_fe).textures.resident_slots == title_tex_slots,
                    "Wave 34 leaving BriefingRoom back to Title immediately releases Command Center GPU texture");
            }
        }
    }

    // 2b. Wave 34: OPENOMEGA_PREVIEW_IPCA_VIEW=briefing (TacticalBriefing) switches live
    //     between 640x448 Vanilla Command Center and Custom IPCA Briefing on Home with 0 GPU leaks.
    {
        const ScopedProcessEnvVar briefing_preview_env("OPENOMEGA_PREVIEW_IPCA_VIEW", "briefing");
        omega::runtime::RuntimeSettings brief_settings = settings;
        brief_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        auto cfg_brief = omega::runtime::ParseConfigText("");
        Check(cfg_brief.has_value(), "Wave 34 TacticalBriefing preview config parses cleanly");
        if (cfg_brief)
        {
            auto created_brief = Access::CreateNonSandbox(
                std::move(*cfg_brief), brief_settings, omega::runtime::ContentStartupState{},
                false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created_brief.has_value(), "Wave 34 TacticalBriefing preview app creates cleanly");
            if (created_brief)
            {
                auto app_brief = std::move(*created_brief);
                const ScopedWindowFocusLossDisabled focus_guard;
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

                Access::InstallRetailBundleForTest(app_brief,
                    omega::content::FrontEndScreenKey::Title,
                    MakeSyntheticVanillaFontTitleBundle());

                Check(app_brief.Run(1).has_value() &&
                          app_brief.ipca_preview_panel_active() &&
                          Access::IpcaPreviewDimensions(app_brief) ==
                              std::pair<std::uint32_t, std::uint32_t>{640U, 448U},
                    "Wave 34 TacticalBriefing preview renders 640x448 Vanilla Command Center when graphics.ui_style=vanilla-disc");
                const auto vanilla_brief_span = Access::IpcaPreviewPixels(app_brief);
                const std::vector<std::byte> vanilla_brief_pixels(
                    vanilla_brief_span.begin(), vanilla_brief_span.end());
                const std::size_t brief_tex_slots =
                    Access::HostGpuSnapshot(app_brief).textures.resident_slots;

                Check(PushKey(SDL_SCANCODE_HOME, true) && PushKey(SDL_SCANCODE_HOME, false) &&
                          app_brief.Run(1).has_value() &&
                          app_brief.active_ui_theme_style() == omega::runtime::UiThemeStyle::CustomIpca &&
                          app_brief.ipca_preview_panel_active() &&
                          Access::HostGpuSnapshot(app_brief).textures.resident_slots == brief_tex_slots,
                    "Wave 34 TacticalBriefing Home switches live to CustomIpca Briefing with 0 leaked GPU textures");
                const auto custom_brief_span = Access::IpcaPreviewPixels(app_brief);
                Check(!std::equal(custom_brief_span.begin(), custom_brief_span.end(),
                          vanilla_brief_pixels.begin(), vanilla_brief_pixels.end()),
                    "Wave 34 TacticalBriefing Vanilla Command Center and CustomIpca Briefing produce distinct pixels");

                Check(PushKey(SDL_SCANCODE_HOME, true) && PushKey(SDL_SCANCODE_HOME, false) &&
                          app_brief.Run(1).has_value() &&
                          app_brief.active_ui_theme_style() == omega::runtime::UiThemeStyle::VanillaDisc &&
                          Access::IpcaPreviewDimensions(app_brief) ==
                              std::pair<std::uint32_t, std::uint32_t>{640U, 448U} &&
                          Access::HostGpuSnapshot(app_brief).textures.resident_slots == brief_tex_slots,
                    "Wave 34 TacticalBriefing second Home restores 640x448 Vanilla Command Center with 0 leaked GPU textures");
            }
        }
    }

    // 3. RetailRequired MUST remain unconditionally fail-closed (PresentationUnavailable)
    //    even when graphics.ui_style == VanillaDisc and a Title bundle is resident!
    {
        omega::runtime::RuntimeSettings rr_settings = settings;
        rr_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        auto cfg_rr = omega::runtime::ParseConfigText("");
        Check(cfg_rr.has_value(), "Wave 33 RetailRequired config parses cleanly");
        if (cfg_rr)
        {
            auto created_rr = Access::CreateNonSandbox(
                std::move(*cfg_rr), rr_settings, omega::runtime::ContentStartupState{},
                false, omega::runtime::FrontEndPresentationMode::RetailRequired);
            Check(created_rr.has_value(), "Wave 33 RetailRequired app constructs cleanly");
            if (created_rr)
            {
                auto app_rr = std::move(*created_rr);
                Access::InstallRetailBundleForTest(app_rr,
                    omega::content::FrontEndScreenKey::Title,
                    MakeSyntheticVanillaFontTitleBundle());
                const auto auth = Access::AuthorizeFrontEnd(app_rr);
                Check(!auth.has_value() &&
                          auth.error().code ==
                              omega::runtime::FrontEndPresentationGateErrorCode::
                                  PresentationUnavailable &&
                          !Access::RetailPreviewActive(app_rr) &&
                          !app_rr.Run(1).has_value(),
                    "Wave 33 RetailRequired remains fail-closed (PresentationUnavailable) even with graphics.ui_style=vanilla-disc");
            }
        }
    }
}

void TestWave36CommandCenterModalsDebriefAndCombatWiring(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    using omega::app::OmegaApp;
    Check(OmegaApp::ParseIpcaPreviewViewSpec("debrief_failed") ==
              OmegaApp::IpcaPreviewViewMode::DebriefFailed &&
              OmegaApp::ParseIpcaPreviewViewSpec("controls") ==
                  OmegaApp::IpcaPreviewViewMode::Controls &&
              OmegaApp::ParseIpcaPreviewViewSpec("save_slots") ==
                  OmegaApp::IpcaPreviewViewMode::SaveSlots &&
              OmegaApp::ParseIpcaPreviewViewSpec("mp_lobby") ==
                  OmegaApp::IpcaPreviewViewMode::MpLobby &&
              OmegaApp::ParseIpcaPreviewViewSpec("hud_dynamic") ==
                  OmegaApp::IpcaPreviewViewMode::HudDynamic,
        "Wave 36 ParseIpcaPreviewViewSpec parses debrief_failed, modal, and hud_dynamic preview modes");

    const std::filesystem::path root = work_dir / "wave36_app";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "MINSK", 2U, true, false),
        "Wave 36 mounted level fixture writes cleanly");

    // 1. Live modal VanillaDisc <-> CustomIpca switching (Controls, Movies, SaveSlots, MpLobby),
    //    Debrief 01 COMPLETED <-> 02 FAILED tab toggle, Pause Dossier campaign rank/stats,
    //    and transient recoil kick + dynamic HUD updates with 0 GPU leaks.
    {
        omega::runtime::RuntimeSettings w36_settings = settings;
        w36_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        w36_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;

        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(), "Wave 36 content starts cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateNonSandbox(std::move(*cfg), w36_settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                {}, std::nullopt, std::nullopt);
            Check(created.has_value(), "Wave 36 non-sandbox app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
                    "Wave 36 enters DiagnosticPlay cleanly");

                const ScopedWindowFocusLossDisabled focus_guard;
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                Access::InstallRetailBundleForTest(app,
                    omega::content::FrontEndScreenKey::Title,
                    MakeSyntheticVanillaFontTitleBundle());

                const auto step_one = [&]() {
                    Access::SetNextRunElapsedOverride(app, w36_settings.frame.simulation_step);
                    return app.Run(1).has_value();
                };
                const auto tap = [&](const SDL_Scancode code) {
                    if (!PushKey(code, true) || !PushKey(code, false))
                        return false;
                    return step_one();
                };

                Access::RefreshEnhancedHudDirect(app);
                const std::size_t tex_baseline =
                    Access::HostGpuSnapshot(app).textures.resident_slots;

                // Controls modal live VanillaDisc <-> CustomIpca switch.
                Check(tap(SDL_SCANCODE_F2) && Access::PcControlsOpen(app),
                    "Wave 36 F2 opens Controls modal in VanillaDisc");
                const auto ctrl_vanilla_span = Access::PcControlsPixels(app);
                const std::vector<std::byte> ctrl_vanilla(
                    ctrl_vanilla_span.begin(), ctrl_vanilla_span.end());
                app.ToggleUiThemeLive();
                const auto ctrl_custom_span = Access::PcControlsPixels(app);
                Check(!ctrl_vanilla.empty() &&
                          ctrl_custom_span.size() == ctrl_vanilla.size() &&
                          !std::equal(ctrl_custom_span.begin(), ctrl_custom_span.end(),
                              ctrl_vanilla.begin(), ctrl_vanilla.end()),
                    "Wave 36 Controls modal re-rasterizes live on VanillaDisc <-> CustomIpca switch");
                app.ToggleUiThemeLive();
                Access::ClosePcControlsForTest(app);

                // Movies modal live VanillaDisc <-> CustomIpca switch.
                Access::OpenPcControlsWithMoviesForTest(app);
                Check(Access::PcControlsOpen(app), "Wave 36 Movies modal opens cleanly");
                const auto mov_vanilla_span = Access::PcControlsPixels(app);
                const std::vector<std::byte> mov_vanilla(
                    mov_vanilla_span.begin(), mov_vanilla_span.end());
                app.ToggleUiThemeLive();
                const auto mov_custom_span = Access::PcControlsPixels(app);
                Check(!mov_vanilla.empty() &&
                          mov_custom_span.size() == mov_vanilla.size() &&
                          !std::equal(mov_custom_span.begin(), mov_custom_span.end(),
                              mov_vanilla.begin(), mov_vanilla.end()),
                    "Wave 36 Movies modal re-rasterizes live on VanillaDisc <-> CustomIpca switch");
                app.ToggleUiThemeLive();
                Access::ClosePcControlsForTest(app);

                // SaveSlots modal live VanillaDisc <-> CustomIpca switch via HOME key!
                Check(Access::OpenSaveSlotsForTest(app) && app.save_slots_panel_open(),
                    "Wave 36 SaveSlots modal opens cleanly in VanillaDisc");
                const auto slots_vanilla_span = Access::PcSaveSlotsPixels(app);
                const std::vector<std::byte> slots_vanilla(
                    slots_vanilla_span.begin(), slots_vanilla_span.end());
                Check(tap(SDL_SCANCODE_HOME) &&
                          app.active_ui_theme_style() == omega::runtime::UiThemeStyle::CustomIpca &&
                          app.save_slots_panel_open(),
                    "Wave 36 HOME toggles SaveSlots modal live to CustomIpca");
                const auto slots_custom_span = Access::PcSaveSlotsPixels(app);
                Check(!slots_vanilla.empty() &&
                          slots_custom_span.size() == slots_vanilla.size() &&
                          !std::equal(slots_custom_span.begin(), slots_custom_span.end(),
                              slots_vanilla.begin(), slots_vanilla.end()),
                    "Wave 36 SaveSlots modal renders distinct pixels in VanillaDisc vs CustomIpca");
                Check(tap(SDL_SCANCODE_HOME) &&
                          app.active_ui_theme_style() == omega::runtime::UiThemeStyle::VanillaDisc,
                    "Wave 36 HOME restores SaveSlots modal back to VanillaDisc");
                Access::CloseSaveSlotsForTest(app);

                // MpLobby modal live VanillaDisc <-> CustomIpca switch.
                Check(Access::OpenMpLobbyForTest(app) && !Access::PcMpLobbyPixels(app).empty(),
                    "Wave 36 MpLobby modal opens cleanly in VanillaDisc");
                const auto mp_vanilla_span = Access::PcMpLobbyPixels(app);
                const std::vector<std::byte> mp_vanilla(
                    mp_vanilla_span.begin(), mp_vanilla_span.end());
                app.ToggleUiThemeLive();
                const auto mp_custom_span = Access::PcMpLobbyPixels(app);
                Check(mp_custom_span.size() == mp_vanilla.size() &&
                          !std::equal(mp_custom_span.begin(), mp_custom_span.end(),
                              mp_vanilla.begin(), mp_vanilla.end()),
                    "Wave 36 MpLobby modal re-rasterizes live on VanillaDisc <-> CustomIpca switch");
                app.ToggleUiThemeLive();
                Access::CloseMpLobbyForTest(app);

                Check(Access::HostGpuSnapshot(app).textures.resident_slots == tex_baseline,
                    "Wave 36 closing all 4 modals restores exact GPU texture slot baseline (0 leaks)");

                // Dynamic Arcade HUD: flashlight + Sidearm swap produces distinct HUD pixels.
                Access::RefreshEnhancedHudDirect(app);
                const auto hud_base_span = Access::EnhancedHudPixels(app);
                const std::vector<std::uint8_t> hud_base(
                    hud_base_span.begin(), hud_base_span.end());
                app.ToggleFlashlightLive();
                Check(tap(SDL_SCANCODE_2), "Wave 36 selects Sidearm slot cleanly");
                Access::RefreshEnhancedHudDirect(app);
                const auto hud_dyn_span = Access::EnhancedHudPixels(app);
                Check(!hud_base.empty() && hud_dyn_span.size() == hud_base.size() &&
                          !std::equal(hud_dyn_span.begin(), hud_dyn_span.end(),
                              hud_base.begin(), hud_base.end()),
                    "Wave 36 dynamic Arcade HUD updates on flashlight + Sidearm swap");

                // Track B: Firing applies transient recoil kick that recovers while checkpoint stays unchanged.
                Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
                          PushKey(SDL_SCANCODE_F, false) && step_one(),
                    "Wave 36 fire input steps cleanly");
                const auto recoil_after_fire = Access::NonSandboxRecoilState(app);
                Check(recoil_after_fire.pitch_radians > 0.0F,
                    "Wave 36 firing applies positive transient recoil pitch kick");
                for (int i = 0; i < 6; ++i)
                    static_cast<void>(step_one());
                const auto recoil_recovered = Access::NonSandboxRecoilState(app);
                Check(recoil_recovered.pitch_radians < recoil_after_fire.pitch_radians,
                    "Wave 36 transient recoil decays smoothly over subsequent steps");

                // Pause Dossier campaign rank/stats passing: 0 completions vs 5 completions differ!
                Check(tap(SDL_SCANCODE_P) && app.pause_menu_open(),
                    "Wave 36 Pause Menu opens at 0 campaign completions");
                const auto pause_r1_span = Access::PcPauseMenuPixels(app);
                const std::vector<std::uint8_t> pause_r1(
                    pause_r1_span.begin(), pause_r1_span.end());
                Check(tap(SDL_SCANCODE_P) && !app.pause_menu_open(),
                    "Wave 36 Pause Menu closes cleanly");

                omega::profiles::CampaignProgress progressed{};
                for (std::uint16_t s = 0U; s < 5U; ++s)
                {
                    progressed.missions.push_back(omega::profiles::MissionProgressRecord{
                        .mission_slot = s,
                        .status = omega::profiles::MissionProgressStatus::Completed,
                        .best_score = 92U,
                        .best_time_milliseconds = 185'000U,
                        .checkpoint_mask = 0x3U,
                    });
                }
                Access::SeedCampaignSummaryForTest(app, progressed);
                Check(tap(SDL_SCANCODE_P) && app.pause_menu_open(),
                    "Wave 36 Pause Menu re-opens after seeding campaign progress");
                const auto pause_r3_span = Access::PcPauseMenuPixels(app);
                Check(!pause_r1.empty() && pause_r3_span.size() == pause_r1.size() &&
                          !std::equal(pause_r3_span.begin(), pause_r3_span.end(),
                              pause_r1.begin(), pause_r1.end()),
                    "Wave 36 Pause Dossier reflects updated campaign rank/stats");
                Check(tap(SDL_SCANCODE_P) && !app.pause_menu_open(),
                    "Wave 36 Pause Menu closes cleanly after campaign rank check");

                // Track C: Debrief 01 COMPLETED <-> 02 FAILED interactive tab toggle!
                Access::TriggerNonSandboxDebrief(app);
                Check(Access::RefreshDebriefDirect(app) &&
                          Access::NonSandboxDebriefTab(app) == omega::gameplay::DebriefTab::Completed,
                    "Wave 36 Debrief starts on COMPLETED (01) tab");
                const auto deb_completed_span = Access::PcDebriefPixels(app);
                const std::vector<std::uint8_t> deb_completed(
                    deb_completed_span.begin(), deb_completed_span.end());

                Check(tap(SDL_SCANCODE_RIGHT) &&
                          Access::NonSandboxDebriefTab(app) == omega::gameplay::DebriefTab::Failed,
                    "Wave 36 Right key switches Debrief tab to FAILED (02)");
                const auto deb_failed_span = Access::PcDebriefPixels(app);
                Check(!deb_completed.empty() &&
                          deb_failed_span.size() == deb_completed.size() &&
                          !std::equal(deb_failed_span.begin(), deb_failed_span.end(),
                              deb_completed.begin(), deb_completed.end()),
                    "Wave 36 Debrief COMPLETED (01) and FAILED (02) tabs render distinct pixels");

                Check(tap(SDL_SCANCODE_LEFT) &&
                          Access::NonSandboxDebriefTab(app) == omega::gameplay::DebriefTab::Completed,
                    "Wave 36 Left key switches Debrief tab back to COMPLETED (01)");
                const auto deb_back_span = Access::PcDebriefPixels(app);
                Check(std::equal(deb_back_span.begin(), deb_back_span.end(),
                          deb_completed.begin(), deb_completed.end()),
                    "Wave 36 switching Debrief back to COMPLETED (01) reproduces exact pixels");

                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 36 in-game test tears down with 0 GPU mesh leaks");
            }
        }
    }

    // 2. Command Center mission selection sync & persistent campaign rank/stats rendering.
    {
        omega::runtime::RuntimeSettings cc_settings = settings;
        cc_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        omega::persistence::SaveDatabaseLimits cc_limits{};
        cc_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        auto cc_persistence = omega::app::NativePersistence::Bootstrap(
            work_dir / "wave36_cc_persistence_db", cc_limits);
        auto cfg_cc = omega::runtime::ParseConfigText("");
        Check(cc_persistence.has_value() && cfg_cc.has_value(),
            "Wave 36 Command Center persistence + config bootstrap cleanly");
        if (cc_persistence && cfg_cc)
        {
            auto created_cc = Access::CreateNonSandbox(
                std::move(*cfg_cc), cc_settings, omega::runtime::ContentStartupState{},
                false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                {}, std::nullopt, std::nullopt,
                std::make_unique<omega::app::NativePersistence>(std::move(*cc_persistence)));
            Check(created_cc.has_value(), "Wave 36 Command Center app creates cleanly");
            if (created_cc)
            {
                auto app_cc = std::move(*created_cc);
                Access::InstallRetailBundleForTest(app_cc,
                    omega::content::FrontEndScreenKey::Title,
                    MakeSyntheticVanillaFontTitleBundle());
                const auto p1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstProfile});
                const auto p2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveProfile,
                    .profile_slot = omega::app::FrontEndProfileSlot::First});
                const auto c1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
                const auto c2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveCharacter,
                    .character_slot = omega::app::FrontEndCharacterSlot::First});
                Check(p1.has_value() && p2.has_value() && c1.has_value() && c2.has_value(),
                    "Wave 36 Command Center confirms profile + character cleanly");

                Access::SetFrontEndModeForTest(app_cc, omega::app::FrontEndMode::BriefingRoom);
                Check(app_cc.Run(1).has_value() && app_cc.vanilla_command_center_active(),
                    "Wave 36 BriefingRoom activates Vanilla Command Center");
                const auto cc_m0_span = Access::VanillaCommandCenterPixels(app_cc);
                const std::vector<std::uint8_t> cc_m0(cc_m0_span.begin(), cc_m0_span.end());

                app_cc.SelectNextBriefingScene();
                const auto cc_m1_span = Access::VanillaCommandCenterPixels(app_cc);
                const std::vector<std::uint8_t> cc_m1(cc_m1_span.begin(), cc_m1_span.end());
                Check(!cc_m0.empty() && cc_m1.size() == cc_m0.size() && cc_m1 != cc_m0,
                    "Wave 36 Command Center updates ring/mission display when mission selection advances");

                omega::profiles::CampaignProgress camp{};
                for (std::uint16_t s = 0U; s < 9U; ++s)
                {
                    camp.missions.push_back(omega::profiles::MissionProgressRecord{
                        .mission_slot = s,
                        .status = omega::profiles::MissionProgressStatus::Completed,
                        .best_score = 95U,
                        .best_time_milliseconds = 210'000U,
                        .checkpoint_mask = 0x3U,
                    });
                }
                Access::SeedCampaignSummaryForTest(app_cc, camp);
                Check(app_cc.Run(1).has_value(), "Wave 36 Command Center refreshes after campaign stats update");
                const auto cc_prog_span = Access::VanillaCommandCenterPixels(app_cc);
                Check(cc_prog_span.size() == cc_m1.size() &&
                          !std::equal(cc_prog_span.begin(), cc_prog_span.end(),
                              cc_m1.begin(), cc_m1.end()),
                    "Wave 36 Command Center updates rendered pixels with campaign rank/stats progression");
            }
        }
    }
}

void TestWave37HudTargetLockGadgetClearedRingAndNpcWeapons(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    using omega::app::OmegaApp;
    Check(OmegaApp::ParseIpcaPreviewViewSpec("hud_gadget") ==
              OmegaApp::IpcaPreviewViewMode::HudGadget &&
              OmegaApp::ParseIpcaPreviewViewSpec("hud-gadget") ==
                  OmegaApp::IpcaPreviewViewMode::HudGadget,
        "Wave 37 ParseIpcaPreviewViewSpec parses hud_gadget and hud-gadget");

    const std::filesystem::path src_root = work_dir / "wave32_full_tracks_abcd_root";
    const std::filesystem::path root = work_dir / "wave37_yemen1_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        const std::filesystem::path pop_path = root / "GAMEDATA" / "YEMEN1" / "DATA.POP";
        std::ifstream pop_in(pop_path, std::ios::binary);
        std::vector<std::byte> pop_bytes;
        if (pop_in)
        {
            const std::string raw((std::istreambuf_iterator<char>(pop_in)),
                std::istreambuf_iterator<char>());
            pop_bytes.resize(raw.size());
            for (std::size_t i = 0U; i < raw.size(); ++i)
                pop_bytes[i] = static_cast<std::byte>(static_cast<unsigned char>(raw[i]));
        }
        const auto find_tag = [&](const std::string_view tag) -> std::optional<std::size_t> {
            if (pop_bytes.size() < tag.size())
                return std::nullopt;
            for (std::size_t i = 0U; i + tag.size() <= pop_bytes.size(); ++i)
            {
                bool match = true;
                for (std::size_t j = 0U; j < tag.size(); ++j)
                {
                    if (pop_bytes[i + j] !=
                        static_cast<std::byte>(static_cast<unsigned char>(tag[j])))
                    {
                        match = false;
                        break;
                    }
                }
                if (match)
                    return i;
            }
            return std::nullopt;
        };
        const auto npc_tag = find_tag("NPC:");
        const auto wpn_tag = find_tag("WPN:");
        bool patched_pop = false;
        if (!copy_ec && npc_tag.has_value() && wpn_tag.has_value() &&
            *npc_tag + 8U <= *wpn_tag)
        {
            WriteU32(pop_bytes, *npc_tag + 4U, 4U);
            std::vector<std::byte> npc4;
            AppendU32(npc4, 12U);
            AppendU32(npc4, 0x4104U);
            AppendText(npc4, "alpha_guard.mdl");
            npc4.push_back(std::byte{0U});
            while ((npc4.size() % 4U) != 0U)
                npc4.push_back(std::byte{0U});
            AppendU32(npc4, 0xFFFFFF00U);
            AppendU32(npc4, 200U);
            AppendU32(npc4, 100U);
            AppendF32(npc4, 3.0F);
            AppendF32(npc4, 18.0F);
            AppendF32(npc4, 0.0F);
            pop_bytes.insert(
                pop_bytes.begin() + static_cast<std::ptrdiff_t>(*wpn_tag),
                npc4.begin(), npc4.end());
            patched_pop = WriteFileBytes(pop_path, pop_bytes);
        }
        Check(patched_pop, "Wave 37 isolated 4-NPC YEMEN1 fixture writes cleanly without mutating Wave 32");
    }

    // 1. OPENOMEGA_PREVIEW_IPCA_VIEW=hud_dynamic vs hud_gadget (DeveloperDiagnostics-only):
    //    pins aiming + objective waypoint, equips Sidearm vs Gadget, projects off-center
    //    target_lock at (410, 196) in hud_gadget, and tears down with 0 GPU leaks.
    {
        omega::runtime::RuntimeSettings hud_settings = settings;
        hud_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        hud_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;

        auto capture_preview_hud =
            [&](const char* const mode_name,
                const omega::gameplay::LoadoutSlot expected_slot,
                std::vector<std::uint8_t>& out_pixels) {
                const ScopedProcessEnvVar env_guard("OPENOMEGA_PREVIEW_IPCA_VIEW", mode_name);
                omega::runtime::LaunchOptions opts{};
                opts.data_root = root;
                opts.level_code = "YEMEN1";
                auto started = omega::runtime::StartContent(opts);
                auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
                Check(started.has_value() && cfg.has_value(),
                    std::string("Wave 37 ") + mode_name + " content + config start cleanly");
                if (!started || !cfg)
                    return;
                auto created = Access::CreateNonSandbox(
                    std::move(*cfg), hud_settings, std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    {}, std::nullopt, std::nullopt);
                Check(created.has_value(),
                    std::string("Wave 37 ") + mode_name + " app creates cleanly");
                if (!created)
                    return;
                auto app = std::move(*created);
                Access::InstallRetailBundleForTest(app,
                    omega::content::FrontEndScreenKey::Title,
                    MakeSyntheticVanillaFontTitleBundle());
                const auto run_res = app.Run(3);
                Check(run_res.has_value() &&
                          Access::NonSandboxActiveLoadoutSlot(app) == expected_slot,
                    std::string("Wave 37 ") + mode_name +
                        " auto-enters DiagnosticPlay with expected loadout slot");
                Access::RefreshEnhancedHudDirect(app);
                const auto px = Access::EnhancedHudPixels(app);
                out_pixels.assign(px.begin(), px.end());
                Check(!out_pixels.empty(),
                    std::string("Wave 37 ") + mode_name + " produces non-empty VanillaDisc HUD pixels");
                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
                    std::string("Wave 37 ") + mode_name + " tears down with 0 GPU mesh leaks");
            };

        std::vector<std::uint8_t> dyn_pixels;
        std::vector<std::uint8_t> gadget_pixels;
        capture_preview_hud("hud_dynamic", omega::gameplay::LoadoutSlot::Sidearm, dyn_pixels);
        capture_preview_hud("hud_gadget", omega::gameplay::LoadoutSlot::Gadget, gadget_pixels);
        Check(!dyn_pixels.empty() && gadget_pixels.size() == dyn_pixels.size() &&
                  gadget_pixels != dyn_pixels,
            "Wave 37 hud_gadget renders distinct VanillaDisc HUD pixels vs hud_dynamic (Gadget + off-center target lock)");

        // Verify RetailRequired ignores OPENOMEGA_PREVIEW_IPCA_VIEW=hud_gadget (fail-closed).
        {
            const ScopedProcessEnvVar env_guard("OPENOMEGA_PREVIEW_IPCA_VIEW", "hud_gadget");
            omega::runtime::LaunchOptions opts{};
            opts.data_root = root;
            opts.level_code = "YEMEN1";
            auto started = omega::runtime::StartContent(opts);
            auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
            Check(started.has_value() && cfg.has_value(),
                "RetailRequired hud_gadget preview startup and config parse succeed");
            if (started && cfg)
            {
                auto created = Access::CreateNonSandbox(
                    std::move(*cfg), hud_settings, std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::RetailRequired,
                    {}, std::nullopt, std::nullopt);
                Check(created.has_value(),
                    "Wave 37 RetailRequired app creates cleanly even with hud_gadget env set");
                if (created)
                {
                    auto app = std::move(*created);
                    Check(!app.ipca_preview_panel_active() &&
                              Access::NonSandboxActiveLoadoutSlot(app) ==
                                  omega::gameplay::LoadoutSlot::Primary,
                        "Wave 37 RetailRequired ignores OPENOMEGA_PREVIEW_IPCA_VIEW=hud_gadget");
                }
            }
        }
    }

    // 2. Archetype reload duration scaling (Carbine 1.45s vs Sidearm 1.05s) and
    //    multi-slot NPC held weapon binding via SelectNpcHeldWeaponSlotIndex.
    {
        omega::runtime::RuntimeSettings combat_settings = settings;
        combat_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        combat_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;

        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "YEMEN1";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(), "Wave 37 YEMEN1 content starts cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateNonSandbox(
                std::move(*cfg), combat_settings, std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                {}, std::nullopt, std::nullopt);
            Check(created.has_value(), "Wave 37 YEMEN1 app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
                    "Wave 37 YEMEN1 enters DiagnosticPlay cleanly");

                const ScopedWindowFocusLossDisabled focus_guard;
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                const auto step_one = [&]() {
                    Access::SetNextRunElapsedOverride(app, combat_settings.frame.simulation_step);
                    return app.Run(1).has_value();
                };
                const auto tap = [&](const SDL_Scancode code) {
                    if (!PushKey(code, true) || !PushKey(code, false))
                        return false;
                    return step_one();
                };

                // Primary (Carbine .GUN curve reload duration ~1.55-1.85s, clamped [0.90, 2.40]).
                Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
                          PushKey(SDL_SCANCODE_F, false) && step_one() &&
                          PushKey(SDL_SCANCODE_R, true) && step_one() &&
                          PushKey(SDL_SCANCODE_R, false),
                    "Wave 37 fires and reloads Primary (Carbine)");
                const float reload_primary = Access::NonSandboxReloadAnimRemainingSeconds(app);
                Check(reload_primary >= 1.50F && reload_primary <= 1.90F,
                    "Wave 37 Primary Carbine reload anim duration tracks .GUN Carbine curve (~1.74s)");

                // Switch to Sidearm (Pistol .GUN curve reload duration ~1.05-1.35s, < Primary).
                Check(tap(SDL_SCANCODE_2) &&
                          PushKey(SDL_SCANCODE_F, true) && step_one() &&
                          PushKey(SDL_SCANCODE_F, false) && step_one() &&
                          PushKey(SDL_SCANCODE_R, true) && step_one() &&
                          PushKey(SDL_SCANCODE_R, false),
                    "Wave 37 switches to Sidearm, fires, and reloads");
                const float reload_sidearm = Access::NonSandboxReloadAnimRemainingSeconds(app);
                Check(reload_sidearm >= 0.95F && reload_sidearm <= 1.35F &&
                          reload_sidearm < reload_primary,
                    "Wave 37 Sidearm reload anim duration tracks .GUN Sidearm curve (< Primary Carbine)");

                // Multi-slot NPC held weapon binding: alive NPCs 0..2 hold slot 0 Carbine
                // while alive NPC 3 (npc_index % 4 == 3 scout role) holds slot 1 Sidearm!
                const auto wpn_mesh0 = Access::NonSandboxPlayerWeaponMesh(app, 0U);
                const auto wpn_mesh1 = Access::NonSandboxPlayerWeaponMesh(app, 1U);
                Check(app.LoadedPlayerWeaponCount() >= 2U &&
                          wpn_mesh0.valid() && wpn_mesh1.valid() && wpn_mesh0 != wpn_mesh1,
                    "Wave 37 YEMEN1 loads 2 distinct weapon GPU meshes");

                bool saw_npc_primary = false;
                bool saw_npc_sidearm = false;
                for (const auto& c : Access::ActiveMeshDrawList(app).commands())
                {
                    if (std::fabs(c.world_origin.y - 15.0F) < 9.0F)
                    {
                        if (c.mesh == wpn_mesh0)
                            saw_npc_primary = true;
                        else if (c.mesh == wpn_mesh1)
                            saw_npc_sidearm = true;
                    }
                }
                Check(saw_npc_primary && saw_npc_sidearm,
                    "Wave 37 alive NPCs bind both Primary (slots 0..2) and Sidearm (slot 3 scout) weapon meshes");

                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 37 YEMEN1 test tears down with 0 GPU mesh leaks");
            }
        }
    }

    // 3. Command Center completed_mission_mask: two 1-mission progress states with identical
    //    zones_completed/rank/time but different canonical ring slots (32+2 vs 32+10) must
    //    produce distinct VanillaCommandCenterPixels!
    {
        omega::runtime::RuntimeSettings cc_settings = settings;
        cc_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        omega::persistence::SaveDatabaseLimits cc_limits{};
        cc_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        auto cc_persistence = omega::app::NativePersistence::Bootstrap(
            work_dir / "wave37_cc_mask_persistence_db", cc_limits);
        auto cfg_cc = omega::runtime::ParseConfigText("");
        Check(cc_persistence.has_value() && cfg_cc.has_value(),
            "Wave 37 Command Center persistence + config bootstrap cleanly");
        if (cc_persistence && cfg_cc)
        {
            auto created_cc = Access::CreateNonSandbox(
                std::move(*cfg_cc), cc_settings, omega::runtime::ContentStartupState{},
                false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                {}, std::nullopt, std::nullopt,
                std::make_unique<omega::app::NativePersistence>(std::move(*cc_persistence)));
            Check(created_cc.has_value(), "Wave 37 Command Center app creates cleanly");
            if (created_cc)
            {
                auto app_cc = std::move(*created_cc);
                Access::InstallRetailBundleForTest(app_cc,
                    omega::content::FrontEndScreenKey::Title,
                    MakeSyntheticVanillaFontTitleBundle());
                const auto p1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstProfile});
                const auto p2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveProfile,
                    .profile_slot = omega::app::FrontEndProfileSlot::First});
                const auto c1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
                const auto c2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveCharacter,
                    .character_slot = omega::app::FrontEndCharacterSlot::First});
                Check(p1.has_value() && p2.has_value() && c1.has_value() && c2.has_value(),
                    "Wave 37 Command Center confirms profile + character cleanly");

                Access::SetFrontEndModeForTest(app_cc, omega::app::FrontEndMode::BriefingRoom);
                Check(app_cc.Run(1).has_value() && app_cc.vanilla_command_center_active(),
                    "Wave 37 BriefingRoom activates Vanilla Command Center");

                omega::profiles::CampaignProgress prog_slot2{};
                prog_slot2.missions.push_back(omega::profiles::MissionProgressRecord{
                    .mission_slot = static_cast<std::uint16_t>(32U + 2U),
                    .status = omega::profiles::MissionProgressStatus::Completed,
                    .best_score = 90U,
                    .best_time_milliseconds = 200'000U,
                    .checkpoint_mask = 0x3U,
                });
                Access::SeedCampaignSummaryForTest(app_cc, prog_slot2);
                Check(app_cc.Run(1).has_value(), "Wave 37 Command Center refreshes with slot 2 cleared");
                const auto mask2_span = Access::VanillaCommandCenterPixels(app_cc);
                const std::vector<std::uint8_t> mask2_px(mask2_span.begin(), mask2_span.end());

                omega::profiles::CampaignProgress prog_slot10{};
                prog_slot10.missions.push_back(omega::profiles::MissionProgressRecord{
                    .mission_slot = static_cast<std::uint16_t>(32U + 10U),
                    .status = omega::profiles::MissionProgressStatus::Completed,
                    .best_score = 90U,
                    .best_time_milliseconds = 200'000U,
                    .checkpoint_mask = 0x3U,
                });
                Access::SeedCampaignSummaryForTest(app_cc, prog_slot10);
                Check(app_cc.Run(1).has_value(), "Wave 37 Command Center refreshes with slot 10 cleared");
                const auto mask10_span = Access::VanillaCommandCenterPixels(app_cc);
                Check(!mask2_px.empty() && mask10_span.size() == mask2_px.size() &&
                          !std::equal(mask10_span.begin(), mask10_span.end(),
                              mask2_px.begin(), mask2_px.end()),
                    "Wave 37 Command Center completed_mission_mask updates ring cleared nodes even at identical mission count/rank");
            }
        }
    }

    // 4. Read-only diagnostic campaign hydration under OPENOMEGA_PREVIEW_IPCA_VIEW=briefing:
    //    DeveloperDiagnostics hydrates persisted confirmed profile/character progress (5/18)
    //    WITHOUT mutating active_profile_id_ (!ActiveProfileIsConfirmed()), while RetailRequired
    //    stays strictly fail-closed (0/18).
    {
        const std::filesystem::path db_dir = work_dir / "wave37_diag_hydration_db";
        omega::persistence::SaveDatabaseLimits h_limits{};
        h_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        {
            auto seed_db = omega::app::NativePersistence::Bootstrap(db_dir, h_limits);
            Check(seed_db.has_value(), "Wave 37 hydration seed DB bootstraps cleanly");
            if (seed_db)
            {
                auto cfg_seed = omega::runtime::ParseConfigText("");
                auto created_seed = Access::CreateNonSandbox(
                    std::move(*cfg_seed), settings, omega::runtime::ContentStartupState{},
                    false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    {}, std::nullopt, std::nullopt,
                    std::make_unique<omega::app::NativePersistence>(std::move(*seed_db)));
                Check(created_seed.has_value(), "Wave 37 hydration seed app creates cleanly");
                if (created_seed)
                {
                    auto app_seed = std::move(*created_seed);
                    const auto p1 = Access::ApplyCommand(app_seed, omega::app::FrontEndCommand{
                        .type = omega::app::FrontEndCommandType::CreateFirstProfile});
                    const auto p2 = Access::ApplyCommand(app_seed, omega::app::FrontEndCommand{
                        .type = omega::app::FrontEndCommandType::SetActiveProfile,
                        .profile_slot = omega::app::FrontEndProfileSlot::First});
                    const auto c1 = Access::ApplyCommand(app_seed, omega::app::FrontEndCommand{
                        .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
                    const auto c2 = Access::ApplyCommand(app_seed, omega::app::FrontEndCommand{
                        .type = omega::app::FrontEndCommandType::SetActiveCharacter,
                        .character_slot = omega::app::FrontEndCharacterSlot::First});
                    Check(p1.has_value() && p2.has_value() && c1.has_value() && c2.has_value(),
                        "Wave 37 hydration seed confirms profile + character cleanly");
                }
            }
            // Write 5/18 canonical cleared missions directly into CampaignProgressStore for the confirmed owner.
            auto reopen_seed = omega::app::NativePersistence::Bootstrap(db_dir, h_limits);
            Check(reopen_seed.has_value() &&
                      reopen_seed->persisted_confirmed_profile_id().has_value() &&
                      reopen_seed->persisted_confirmed_character_id().has_value(),
                "Wave 37 hydration seed persists confirmed profile + character IDs");
            if (reopen_seed &&
                reopen_seed->persisted_confirmed_profile_id().has_value() &&
                reopen_seed->persisted_confirmed_character_id().has_value())
            {
                omega::profiles::CampaignProgress prog{};
                prog.updated_unix_milliseconds = 1'700'000'000'000ULL;
                const std::array<std::uint16_t, 5U> cleared_slots{32U, 33U, 36U, 41U, 46U};
                for (const std::uint16_t slot : cleared_slots)
                {
                    prog.missions.push_back(omega::profiles::MissionProgressRecord{
                        .mission_slot = slot,
                        .status = omega::profiles::MissionProgressStatus::Completed,
                        .best_score = 92U,
                        .best_time_milliseconds = 185'000U,
                        .checkpoint_mask = 0x7U,
                    });
                }
                omega::profiles::CampaignProgressStore store(reopen_seed->database());
                const auto saved = store.Save(
                    *reopen_seed->persisted_confirmed_profile_id(),
                    *reopen_seed->persisted_confirmed_character_id(),
                    prog, std::nullopt);
                Check(saved.has_value(), "Wave 37 hydration seed saves 5/18 CampaignProgress cleanly");
            }
        }

        // 4a. DeveloperDiagnostics + OPENOMEGA_PREVIEW_IPCA_VIEW=briefing hydrates 5/18 read-only.
        {
            const ScopedProcessEnvVar env_guard("OPENOMEGA_PREVIEW_IPCA_VIEW", "briefing");
            auto db_dev = omega::app::NativePersistence::Bootstrap(db_dir, h_limits);
            auto cfg_dev = omega::runtime::ParseConfigText("");
            omega::runtime::RuntimeSettings dev_settings = settings;
            dev_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
            Check(db_dev.has_value() && cfg_dev.has_value(),
                "Wave 37 DevDiag hydration DB reopens cleanly");
            if (db_dev && cfg_dev)
            {
                auto created_dev = Access::CreateNonSandbox(
                    std::move(*cfg_dev), dev_settings, omega::runtime::ContentStartupState{},
                    false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    {}, std::nullopt, std::nullopt,
                    std::make_unique<omega::app::NativePersistence>(std::move(*db_dev)));
                Check(created_dev.has_value(), "Wave 37 DevDiag hydration app creates cleanly");
                if (created_dev)
                {
                    auto app_dev = std::move(*created_dev);
                    Access::InstallRetailBundleForTest(app_dev,
                        omega::content::FrontEndScreenKey::Title,
                        MakeSyntheticVanillaFontTitleBundle());
                    Check(app_dev.Run(1).has_value() &&
                              !Access::ActiveProfileConfirmed(app_dev) &&
                              app_dev.briefing_room_session().summary().completed_missions == 5U &&
                              app_dev.briefing_room_session().progress().missions.size() == 5U,
                        "Wave 37 DevDiag briefing preview hydrates 5/18 persisted progress read-only without confirming active profile");
                }
            }
        }

        // 4b. RetailRequired + OPENOMEGA_PREVIEW_IPCA_VIEW=briefing stays fail-closed (0/18).
        {
            const ScopedProcessEnvVar env_guard("OPENOMEGA_PREVIEW_IPCA_VIEW", "briefing");
            auto db_ret = omega::app::NativePersistence::Bootstrap(db_dir, h_limits);
            auto cfg_ret = omega::runtime::ParseConfigText("");
            Check(db_ret.has_value() && cfg_ret.has_value(),
                "Wave 37 RetailRequired hydration DB reopens cleanly");
            if (db_ret && cfg_ret)
            {
                auto created_ret = Access::CreateNonSandbox(
                    std::move(*cfg_ret), settings, omega::runtime::ContentStartupState{},
                    false, omega::runtime::FrontEndPresentationMode::RetailRequired,
                    {}, std::nullopt, std::nullopt,
                    std::make_unique<omega::app::NativePersistence>(std::move(*db_ret)));
                Check(created_ret.has_value(), "Wave 37 RetailRequired hydration app creates cleanly");
                if (created_ret)
                {
                    auto app_ret = std::move(*created_ret);
                    Check(!Access::ActiveProfileConfirmed(app_ret) &&
                              app_ret.briefing_room_session().summary().completed_missions == 0U &&
                              app_ret.briefing_room_session().progress().missions.empty(),
                        "Wave 37 RetailRequired keeps briefing progress fail-closed (0/18) without confirmed profile");
                }
            }
        }
    }
}

void TestWave38StageSubtitlesAndAudioCueCaptions(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    using omega::app::OmegaApp;
    Check(OmegaApp::ParseIpcaPreviewViewSpec("hud_captions") ==
              OmegaApp::IpcaPreviewViewMode::HudCaptions &&
              OmegaApp::ParseIpcaPreviewViewSpec("hud-captions") ==
                  OmegaApp::IpcaPreviewViewMode::HudCaptions,
        "Wave 38 ParseIpcaPreviewViewSpec parses hud_captions and hud-captions");

    const std::filesystem::path root = work_dir / "wave37_yemen1_root";

    // 1. Live stage-transition Objective caption preempts Action .SUB dialogue cues,
    //    queues upcoming briefing .SUB cue right behind it, and disabling audio_cue_captions
    //    clears subtitle_queue and releases the caption_strip GPU texture with 0 leaks.
    {
        omega::runtime::RuntimeSettings cap_settings = settings;
        cap_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        cap_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        cap_settings.accessibility.audio_cue_captions = true;

        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "YEMEN1";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(), "Wave 38 YEMEN1 content starts cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateNonSandbox(
                std::move(*cfg), cap_settings, std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                {}, std::nullopt, std::nullopt);
            Check(created.has_value(), "Wave 38 non-sandbox app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
                    "Wave 38 enters DiagnosticPlay cleanly");

                // Seed 2 synthetic .SUB cues: cue 0 fires immediately (0ms), cue 1 is upcoming (2000ms).
                Access::SeedNonSandboxLevelSubtitlesForTest(app, {
                    omega::retail::SubCueIR{
                        .start_ms = 0U,
                        .end_ms = 4000U,
                        .speaker_tag = "COMM",
                        .text = "BREACH OUTER GATE",
                    },
                    omega::retail::SubCueIR{
                        .start_ms = 2000U,
                        .end_ms = 6000U,
                        .speaker_tag = "HQ",
                        .text = "NEUTRALIZE HOSTILE SQUAD",
                    },
                });

                const auto step_one = [&]() {
                    Access::SetNextRunElapsedOverride(app, cap_settings.frame.simulation_step);
                    return app.Run(1).has_value();
                };

                Check(step_one() &&
                          Access::HasCaptionStripTexture(app) &&
                          Access::CaptionStripLastLine(app) == "[COMM] BREACH OUTER GATE",
                    "Wave 38 timed .SUB cue 0 renders on caption strip at Action priority");

                // Move player into active BREACH objective zone -> objective_advanced triggers!
                Check(Access::MoveNonSandboxPlayerToActiveObjective(app) && step_one(),
                    "Wave 38 steps player into active BREACH objective trigger");
                Check(Access::NonSandboxObjectiveBannerRemainingSeconds(app) > 3.0F &&
                          Access::CaptionStripLastLine(app).find("[OBJ] STAGE ") == 0U,
                    "Wave 38 stage advance activates objective banner and preempts Action .SUB with Objective stage caption");

                // After 3300ms Objective TTL expires, upcoming .SUB cue 1 surfaces cleanly!
                Access::AdvanceSubtitlesAndRefresh(app, 3300U);
                Check(Access::HasCaptionStripTexture(app) &&
                          Access::CaptionStripLastLine(app) == "[HQ] NEUTRALIZE HOSTILE SQUAD",
                    "Wave 38 after Objective stage caption expires, queued briefing .SUB cue displays smoothly");

                // Verify caption overlay composes Enhanced HUD + safe bottom-center channel (no Radar/Weapon overlap).
                const auto& ov_cmds = Access::ActiveOverlayDrawList(app).commands();
                Check(ov_cmds.size() == 2U &&
                          ov_cmds[1U].destination.left == 15360U &&
                          ov_cmds[1U].destination.right == 50176U &&
                          ov_cmds[1U].alpha_blend,
                    "Wave 38 caption overlay preserves Enhanced HUD and uses safe bottom-center channel");

                // Disabling audio_cue_captions clears queue and releases caption_strip GPU texture with 0 leaks!
                const std::size_t tex_with_caption =
                    Access::HostGpuSnapshot(app).textures.resident_slots;
                Access::SetAudioCueCaptionsLiveForTest(app, false);
                Check(!Access::HasCaptionStripTexture(app) &&
                          Access::CaptionStripLastLine(app).empty() &&
                          Access::HostGpuSnapshot(app).textures.resident_slots + 1U ==
                              tex_with_caption,
                    "Wave 38 disabling audio_cue_captions clears subtitle_queue and frees caption GPU texture (0 leaks)");

                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 38 non-sandbox teardown leaves 0 GPU mesh leaks");
            }
        }
    }

    // 2. OPENOMEGA_PREVIEW_IPCA_VIEW=hud_captions:
    //    DeveloperDiagnostics renders Enhanced HUD + bottom-center stage caption cleanly;
    //    RetailRequired remains strictly fail-closed.
    {
        omega::runtime::RuntimeSettings prev_settings = settings;
        prev_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        prev_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;

        // 2a. DeveloperDiagnostics
        {
            const ScopedProcessEnvVar env_guard("OPENOMEGA_PREVIEW_IPCA_VIEW", "hud_captions");
            omega::runtime::LaunchOptions opts{};
            opts.data_root = root;
            opts.level_code = "YEMEN1";
            auto started = omega::runtime::StartContent(opts);
            auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
            Check(started.has_value() && cfg.has_value(), "Wave 38 hud_captions content starts cleanly");
            if (started && cfg)
            {
                auto created = Access::CreateNonSandbox(
                    std::move(*cfg), prev_settings, std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    {}, std::nullopt, std::nullopt);
                Check(created.has_value(), "Wave 38 hud_captions DevDiag app creates cleanly");
                if (created)
                {
                    auto app = std::move(*created);
                    Access::InstallRetailBundleForTest(app,
                        omega::content::FrontEndScreenKey::Title,
                        MakeSyntheticVanillaFontTitleBundle());
                    Check(app.Run(3).has_value() &&
                              Access::HasCaptionStripTexture(app) &&
                              Access::CaptionStripLastLine(app) == "[OBJ] STAGE 2/4: NEUTRALIZE" &&
                              Access::ActiveOverlayDrawList(app).commands().size() == 2U,
                        "Wave 38 DevDiag hud_captions renders Enhanced HUD + Objective stage caption strip");
                    Access::ReleaseDiagnosticScene(app);
                    Check(!Access::HasCaptionStripTexture(app) &&
                              Access::HostMeshSnapshot(app).resident_slots == 0U,
                        "Wave 38 hud_captions teardown releases caption & mesh slots with 0 leaks");
                }
            }
        }

        // 2b. RetailRequired fail-closed
        {
            const ScopedProcessEnvVar env_guard("OPENOMEGA_PREVIEW_IPCA_VIEW", "hud_captions");
            omega::runtime::LaunchOptions opts{};
            opts.data_root = root;
            opts.level_code = "YEMEN1";
            auto started = omega::runtime::StartContent(opts);
            auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
            Check(started.has_value() && cfg.has_value(),
                "Wave 38 RetailRequired hud_captions preview startup and config parse succeed");
            if (started && cfg)
            {
                auto created = Access::CreateNonSandbox(
                    std::move(*cfg), prev_settings, std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::RetailRequired,
                    {}, std::nullopt, std::nullopt);
                Check(created.has_value(), "Wave 38 RetailRequired app creates cleanly with hud_captions env");
                if (created)
                {
                    auto app = std::move(*created);
                    Check(!app.ipca_preview_panel_active() &&
                              !Access::HasCaptionStripTexture(app) &&
                              Access::CaptionStripLastLine(app).empty(),
                        "Wave 38 RetailRequired ignores OPENOMEGA_PREVIEW_IPCA_VIEW=hud_captions (fail-closed)");
                }
            }
        }
    }
}

void TestWave39ThreeWayThemeAndAccessibilityParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave37_yemen1_root";

    // 1. 3-way distinct output (VanillaDisc vs CustomIpca vs VanillaDisc+high_contrast_hud) across
    //    HudCaptions (+ ui_scale_percent 150 & 200 bounds + ReleaseEnhancedTacticalHud stale-handle safety),
    //    Pause, Debrief, Controls, SaveSlots, Movies, and MpLobby with 0 GPU leaks.
    {
        omega::runtime::RuntimeSettings w39_settings = settings;
        w39_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        w39_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        w39_settings.accessibility.audio_cue_captions = true;
        w39_settings.accessibility.ui_scale_percent = 150U;

        const ScopedProcessEnvVar env_guard("OPENOMEGA_PREVIEW_IPCA_VIEW", "hud_captions");
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "YEMEN1";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(), "Wave 39 YEMEN1 content starts cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateNonSandbox(
                std::move(*cfg), w39_settings, std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                {}, std::nullopt, std::nullopt);
            Check(created.has_value(), "Wave 39 app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Access::InstallRetailBundleForTest(app,
                    omega::content::FrontEndScreenKey::Title,
                    MakeSyntheticVanillaFontTitleBundle());
                Check(app.Run(3).has_value() &&
                          Access::HasCaptionStripTexture(app),
                    "Wave 39 HudCaptions boots at VanillaDisc + ui_scale=150%");

                const ScopedWindowFocusLossDisabled focus_guard;
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                const auto step_one = [&]() {
                    Access::SetNextRunElapsedOverride(app, w39_settings.frame.simulation_step);
                    return app.Run(1).has_value();
                };
                const auto tap = [&](const SDL_Scancode code) {
                    if (!PushKey(code, true) || !PushKey(code, false))
                        return false;
                    return step_one();
                };

                // Caption strip Q16 bounds check at ui_scale_percent = 150 and 200.
                const auto check_caption_rect = [&](const std::uint32_t expected_height,
                                                    const std::string_view label) {
                    const auto& cmds = Access::ActiveOverlayDrawList(app).commands();
                    const bool ok = cmds.size() == 2U &&
                                    cmds[1U].destination.left == 15360U &&
                                    cmds[1U].destination.right == 50176U &&
                                    cmds[1U].destination.bottom == 63488U &&
                                    cmds[1U].destination.top < cmds[1U].destination.bottom &&
                                    (cmds[1U].destination.bottom - cmds[1U].destination.top) ==
                                        expected_height;
                    Check(ok, label);
                };
                check_caption_rect(5376U,
                    "Wave 39 ui_scale_percent=150 keeps caption strip clamped inside [15360..50176] x [0..63488]");

                auto a11y = w39_settings.accessibility;
                a11y.ui_scale_percent = 200U;
                Access::ApplyAccessibilityLiveForTest(app, a11y);
                check_caption_rect(7168U,
                    "Wave 39 ui_scale_percent=200 keeps caption strip clamped inside [15360..50176] x [0..63488]");
                a11y.ui_scale_percent = 150U;
                Access::ApplyAccessibilityLiveForTest(app, a11y);

                // 3-way check on Enhanced HUD + CaptionStrip (VanillaDisc vs CustomIpca vs VanillaDisc+HC).
                const auto hud_v_span = Access::EnhancedHudPixels(app);
                const std::vector<std::uint8_t> hud_v(hud_v_span.begin(), hud_v_span.end());
                const auto cap_v_span = Access::CaptionStripPixels(app);
                const std::vector<std::byte> cap_v(cap_v_span.begin(), cap_v_span.end());

                app.ToggleUiThemeLive(); // CustomIpca
                const auto hud_c_span = Access::EnhancedHudPixels(app);
                const std::vector<std::uint8_t> hud_c(hud_c_span.begin(), hud_c_span.end());
                app.ToggleUiThemeLive(); // VanillaDisc

                a11y.high_contrast_hud = true;
                Access::ApplyAccessibilityLiveForTest(app, a11y);
                const auto hud_hc_span = Access::EnhancedHudPixels(app);
                const std::vector<std::uint8_t> hud_hc(hud_hc_span.begin(), hud_hc_span.end());
                const auto cap_hc_span = Access::CaptionStripPixels(app);
                Check(!hud_v.empty() && hud_v != hud_c && hud_v != hud_hc && hud_c != hud_hc &&
                          !cap_v.empty() &&
                          !std::equal(cap_hc_span.begin(), cap_hc_span.end(),
                              cap_v.begin(), cap_v.end()),
                    "Wave 39 Enhanced HUD & CaptionStrip render 3-way distinct output (VanillaDisc / CustomIpca / HighContrast)");
                a11y.high_contrast_hud = false;
                Access::ApplyAccessibilityLiveForTest(app, a11y);

                // ReleaseEnhancedTacticalHud while caption_strip is active must drop the freed HUD texture handle!
                const auto old_hud_tex = Access::EnhancedHudTextureHandle(app);
                const std::size_t tex_before_hud_release =
                    Access::HostGpuSnapshot(app).textures.resident_slots;
                Access::ReleaseEnhancedHudForTest(app);
                bool stale_hud_ref = false;
                for (const auto& cmd : Access::ActiveOverlayDrawList(app).commands())
                {
                    if (cmd.texture == old_hud_tex)
                        stale_hud_ref = true;
                }
                Check(old_hud_tex.valid() && !stale_hud_ref &&
                          Access::HasCaptionStripTexture(app) &&
                          Access::HostGpuSnapshot(app).textures.resident_slots + 1U ==
                              tex_before_hud_release,
                    "Wave 39 ReleaseEnhancedTacticalHud refreshes caption_overlay_draw_list with zero stale texture handle or leak");
                Access::RefreshEnhancedHudDirect(app);

                // Helper to verify 3-way distinct byte/u8 spans on any open modal/overlay.
                auto check_three_way_bytes = [&](auto get_span, const std::string_view label) {
                    const auto s_v = get_span();
                    const std::vector<std::byte> v(s_v.begin(), s_v.end());
                    app.ToggleUiThemeLive();
                    const auto s_c = get_span();
                    const std::vector<std::byte> c(s_c.begin(), s_c.end());
                    app.ToggleUiThemeLive();
                    auto hc_a11y = a11y;
                    hc_a11y.high_contrast_hud = true;
                    Access::ApplyAccessibilityLiveForTest(app, hc_a11y);
                    const auto s_hc = get_span();
                    const std::vector<std::byte> hc(s_hc.begin(), s_hc.end());
                    Access::ApplyAccessibilityLiveForTest(app, a11y);
                    Check(!v.empty() && v.size() == c.size() && v.size() == hc.size() &&
                              v != c && v != hc && c != hc,
                        label);
                };
                auto check_three_way_u8 = [&](auto get_span, const std::string_view label) {
                    const auto s_v = get_span();
                    const std::vector<std::uint8_t> v(s_v.begin(), s_v.end());
                    app.ToggleUiThemeLive();
                    const auto s_c = get_span();
                    const std::vector<std::uint8_t> c(s_c.begin(), s_c.end());
                    app.ToggleUiThemeLive();
                    auto hc_a11y = a11y;
                    hc_a11y.high_contrast_hud = true;
                    Access::ApplyAccessibilityLiveForTest(app, hc_a11y);
                    const auto s_hc = get_span();
                    const std::vector<std::uint8_t> hc(s_hc.begin(), s_hc.end());
                    Access::ApplyAccessibilityLiveForTest(app, a11y);
                    Check(!v.empty() && v.size() == c.size() && v.size() == hc.size() &&
                              v != c && v != hc && c != hc,
                        label);
                };

                Check(step_one(), "Wave 39 steps once before sampling modal texture baseline");
                const std::size_t tex_modals_base =
                    Access::HostGpuSnapshot(app).textures.resident_slots;

                // PcPauseMenuView
                Check(tap(SDL_SCANCODE_P) && app.pause_menu_open(),
                    "Wave 39 Pause Menu opens cleanly");
                check_three_way_u8([&]() { return Access::PcPauseMenuPixels(app); },
                    "Wave 39 PcPauseMenuView renders 3-way distinct VanillaDisc / CustomIpca / HighContrast");
                Check(tap(SDL_SCANCODE_P) && !app.pause_menu_open(),
                    "Wave 39 Pause Menu closes cleanly");

                // PcControlsView
                Check(tap(SDL_SCANCODE_F2) && Access::PcControlsOpen(app),
                    "Wave 39 Controls modal opens cleanly");
                check_three_way_bytes([&]() { return Access::PcControlsPixels(app); },
                    "Wave 39 PcControlsView renders 3-way distinct VanillaDisc / CustomIpca / HighContrast");
                Access::ClosePcControlsForTest(app);

                // PcMovieBrowser
                Access::OpenPcControlsWithMoviesForTest(app);
                Check(Access::PcControlsOpen(app), "Wave 39 Movies modal opens cleanly");
                check_three_way_bytes([&]() { return Access::PcControlsPixels(app); },
                    "Wave 39 PcMovieBrowser renders 3-way distinct VanillaDisc / CustomIpca / HighContrast");
                Access::ClosePcControlsForTest(app);

                // PcSaveSlotsPanel
                Check(Access::OpenSaveSlotsForTest(app) && app.save_slots_panel_open(),
                    "Wave 39 SaveSlots modal opens cleanly");
                check_three_way_bytes([&]() { return Access::PcSaveSlotsPixels(app); },
                    "Wave 39 PcSaveSlotsPanel renders 3-way distinct VanillaDisc / CustomIpca / HighContrast");
                Access::CloseSaveSlotsForTest(app);

                // PcMpLobbyPanel
                Check(Access::OpenMpLobbyForTest(app) && !Access::PcMpLobbyPixels(app).empty(),
                    "Wave 39 MpLobby modal opens cleanly");
                check_three_way_bytes([&]() { return Access::PcMpLobbyPixels(app); },
                    "Wave 39 PcMpLobbyPanel renders 3-way distinct VanillaDisc / CustomIpca / HighContrast");
                Access::CloseMpLobbyForTest(app);

                Check(Access::HostGpuSnapshot(app).textures.resident_slots == tex_modals_base,
                    "Wave 39 closing all 5 modals restores exact GPU texture slot baseline (0 leaks)");

                // PcDebriefView
                Access::TriggerNonSandboxDebrief(app);
                Check(Access::RefreshDebriefDirect(app), "Wave 39 Debrief opens cleanly");
                check_three_way_u8([&]() { return Access::PcDebriefPixels(app); },
                    "Wave 39 PcDebriefView renders 3-way distinct VanillaDisc / CustomIpca / HighContrast");

                Access::ReleaseDiagnosticScene(app);
                Check(!Access::HasCaptionStripTexture(app) &&
                          Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 39 teardown releases caption & mesh GPU slots with 0 leaks");
            }
        }
    }
}

void TestWave40CoopPeerWeaponSlotSync(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave37_yemen1_root";
    omega::runtime::RuntimeSettings w40_settings = settings;
    w40_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "YEMEN1";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(), "Wave 40 YEMEN1 content starts cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w40_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt);
    Check(created.has_value(), "Wave 40 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 40 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w40_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        return step_one();
    };

    const auto wpn_mesh0 = Access::NonSandboxPlayerWeaponMesh(app, 0U);
    const auto wpn_mesh1 = Access::NonSandboxPlayerWeaponMesh(app, 1U);
    Check(app.LoadedPlayerWeaponCount() >= 2U &&
              wpn_mesh0.valid() && wpn_mesh1.valid() && wpn_mesh0 != wpn_mesh1,
        "Wave 40 YEMEN1 loads 2 distinct weapon meshes for co-op peer slot sync");

    omega::multiplayer_net::MpSessionRunner ext_host;
    const omega::multiplayer_net::MpSessionRunnerHostConfig host_cfg{
        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
        .session_id = 4001U,
        .lobby_name = "W40COOP",
        .host_player_name = "BravoHost",
        .match_seed = 40U,
        .tick_rate_hz = 60U,
        .auto_start_when_ready = true,
        .min_players_to_auto_start = 2U,
    };
    Check(ext_host.StartHost(host_cfg, 0U).has_value() &&
              ext_host.SetReady(true, ext_host.current_time_ms()).has_value(),
        "Wave 40 loopback co-op host starts cleanly");
    const std::uint16_t host_port = ext_host.bound_endpoint().port;

    auto app_client = std::make_unique<omega::multiplayer_net::MpSessionRunner>();
    const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
        .host_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(host_port),
        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
        .player_name = "AlphaClient",
        .client_nonce = 4077U,
        .auto_ready = true,
        .interpolation_delay_ms = 0U,
    };
    Check(app_client->StartClient(client_cfg, 0U).has_value(),
        "Wave 40 loopback co-op client starts cleanly");

    bool in_match = false;
    for (int i = 0; i < 80 && !in_match; ++i)
    {
        static_cast<void>(ext_host.Step(0.02, {}));
        static_cast<void>(app_client->Step(0.02, {}));
        if (ext_host.ViewModel().state == omega::multiplayer::MpSessionState::InMatch &&
            app_client->ViewModel().state == omega::multiplayer::MpSessionState::InMatch)
        {
            in_match = true;
        }
    }
    Check(in_match && Access::AttachNonSandboxMpSessionForTest(app, std::move(app_client), false),
        "Wave 40 loopback host and non-sandbox client enter InMatch cleanly");

    constexpr float kPeerX = -14.0F;
    constexpr float kPeerY = -8.0F;
    constexpr float kPeerZ = 1.6F;
    std::uint32_t host_tick = 0U;

    const auto pump_peer_slot = [&](const std::uint8_t peer_slot_code,
                                    const std::uint8_t expected_local_slot_code) {
        const std::uint8_t flags = static_cast<std::uint8_t>(
            omega::multiplayer::kSandboxPoseFlagMoving |
            omega::multiplayer::PackSandboxPoseWeaponSlotFlag(peer_slot_code));
        for (int i = 0; i < 24; ++i)
        {
            const omega::multiplayer::SandboxActorPoseFrame peer_pose{
                .peer_slot = 0U,
                .tick = ++host_tick,
                .pos = {kPeerX, kPeerY, kPeerZ},
                .yaw_radians = 0.0F,
                .anim_phase = 0.1F,
                .hp = 100.0F,
                .flags = flags,
                .objective_mask = 0U,
            };
            static_cast<void>(ext_host.Step(0.02, peer_pose));
            static_cast<void>(step_one());
            const auto interp = Access::NonSandboxRemotePeerInterpolatedPose(app);
            const auto host_peers = ext_host.RemotePeerSnapshots();
            if (i >= 4 && interp.has_value() &&
                omega::multiplayer::UnpackSandboxPoseWeaponSlot(interp->flags) == peer_slot_code &&
                !host_peers.empty() && host_peers[0U].has_pose &&
                omega::multiplayer::UnpackSandboxPoseWeaponSlot(
                    host_peers[0U].interpolated_pose.flags) == expected_local_slot_code)
            {
                break;
            }
        }
        static_cast<void>(step_one());
    };

    const auto find_peer_weapon_draw =
        [&]() -> std::optional<omega::runtime::RenderMeshDrawCommand> {
        for (const auto& c : Access::ActiveMeshDrawList(app).commands())
        {
            const bool is_peer_tint =
                (c.color.red == 196U && c.color.green == 244U && c.color.blue == 255U) ||
                (c.color.red == 156U && c.color.green == 224U && c.color.blue == 242U);
            if (is_peer_tint && (c.mesh == wpn_mesh0 || c.mesh == wpn_mesh1) &&
                std::fabs(c.world_origin.x - kPeerX) < 6.0F &&
                std::fabs(c.world_origin.y - kPeerY) < 6.0F)
            {
                return c;
            }
        }
        return std::nullopt;
    };

    // 1. Outbound Primary (default) & Inbound Primary (0x00U -> wpn_mesh0).
    pump_peer_slot(omega::multiplayer::kSandboxPoseWeaponSlotPrimary,
        omega::multiplayer::kSandboxPoseWeaponSlotPrimary);
    const auto peer_draw_primary = find_peer_weapon_draw();
    Check(peer_draw_primary.has_value() && peer_draw_primary->mesh == wpn_mesh0,
        "Wave 40 inbound remote peer Primary flag (0x00) binds Primary weapon mesh");

    // 2. Outbound Sidearm (key 2) & Inbound Sidearm (0x10U -> wpn_mesh1).
    Check(tap(SDL_SCANCODE_2), "Wave 40 local player switches to Sidearm");
    pump_peer_slot(omega::multiplayer::kSandboxPoseWeaponSlotSidearm,
        omega::multiplayer::kSandboxPoseWeaponSlotSidearm);
    const auto peer_draw_sidearm = find_peer_weapon_draw();
    const auto host_peers_sidearm = ext_host.RemotePeerSnapshots();
    Check(!host_peers_sidearm.empty() && host_peers_sidearm[0U].has_pose &&
              omega::multiplayer::UnpackSandboxPoseWeaponSlot(
                  host_peers_sidearm[0U].interpolated_pose.flags) ==
                  omega::multiplayer::kSandboxPoseWeaponSlotSidearm,
        "Wave 40 non-sandbox outbound OOPOSE01 flags replicate local Sidearm slot");
    Check(peer_draw_sidearm.has_value() && peer_draw_sidearm->mesh == wpn_mesh1,
        "Wave 40 inbound remote peer Sidearm flag (0x10) binds Sidearm weapon mesh");

    // 3. Outbound Gadget (key 3) & Inbound Gadget (0x20U -> compact Gadget transform).
    Check(tap(SDL_SCANCODE_3), "Wave 40 local player switches to Gadget");
    pump_peer_slot(omega::multiplayer::kSandboxPoseWeaponSlotGadget,
        omega::multiplayer::kSandboxPoseWeaponSlotGadget);
    const auto peer_draw_gadget = find_peer_weapon_draw();
    const auto host_peers_gadget = ext_host.RemotePeerSnapshots();
    Check(!host_peers_gadget.empty() && host_peers_gadget[0U].has_pose &&
              omega::multiplayer::UnpackSandboxPoseWeaponSlot(
                  host_peers_gadget[0U].interpolated_pose.flags) ==
                  omega::multiplayer::kSandboxPoseWeaponSlotGadget,
        "Wave 40 non-sandbox outbound OOPOSE01 flags replicate local Gadget slot");
    Check(peer_draw_gadget.has_value() &&
              peer_draw_primary.has_value() && peer_draw_sidearm.has_value() &&
              peer_draw_gadget->object_to_clip != peer_draw_primary->object_to_clip &&
              peer_draw_gadget->object_to_clip != peer_draw_sidearm->object_to_clip,
        "Wave 40 inbound remote peer Gadget flag (0x20) applies compact Gadget transform");

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 40 non-sandbox co-op weapon slot sync tears down with 0 GPU mesh leaks");
}

void TestWave41CreateAgentVariantPersistenceAndPickupCaptionParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // Part A: Cross-lifetime "OOSLOT02" modular (body=1, head=3) persistence across separate OmegaApp instances.
    {
        const std::filesystem::path slot_src = work_dir / "wave30_full_parity_root";
        const std::filesystem::path slot_root = work_dir / "wave41_slot_root";
        const std::filesystem::path save_dir = work_dir / "wave41_saves";
        std::error_code slot_copy_ec;
        std::filesystem::remove_all(slot_root, slot_copy_ec);
        slot_copy_ec.clear();
        std::filesystem::copy(slot_src, slot_root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            slot_copy_ec);
        Check(!slot_copy_ec, "Wave 41 Part A copies modular HERO.SKL MINSK fixture cleanly");
        if (slot_copy_ec)
            return;

        // Add a training stage and a campaign opening to this synthetic
        // mount. An unrelated later entry catches alphabetical advancement.
        for (const auto* code : {"TRAINING", "TORONTO1", "UKRAINE"})
        {
            std::filesystem::copy(slot_src / "GAMEDATA/MINSK", slot_root / "GAMEDATA" / code,
                std::filesystem::copy_options::recursive, slot_copy_ec);
            Check(!slot_copy_ec, "synthetic starting levels are available");
            if (slot_copy_ec)
                return;
        }

        const std::uint32_t packed_1_3 = omega::content::PackAgentVariant(1U, 3U);
        omega::persistence::SaveDatabaseLimits wide_limits{};
        wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;

        std::uint32_t saved_triangles = 0U;
        // Lifetime 1: apply packed (1, 3), persist to Slot 2 ("W41_CROSS"), tear down cleanly.
        {
            auto db1 = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);
            omega::runtime::LaunchOptions opts{};
            opts.data_root = slot_root;
            opts.level_code = "MINSK";
            auto started = omega::runtime::StartContent(opts);
            auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
            Check(db1.has_value() && started.has_value() && cfg.has_value(),
                "Wave 41 Part A lifetime 1 persistence/content/config boot cleanly");
            if (db1 && started && cfg)
            {
                auto created = Access::CreateNonSandbox(
                    std::move(*cfg), settings, std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    {}, std::nullopt, std::nullopt,
                    std::make_unique<omega::app::NativePersistence>(std::move(*db1)));
                Check(created.has_value(), "Wave 41 Part A lifetime 1 app creates cleanly");
                if (created)
                {
                    auto app1 = std::move(*created);
                    Check(app1.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                              .has_value(),
                        "Wave 41 Part A lifetime 1 enters DiagnosticPlay cleanly");
                    Check(app1.ApplyPlayerAgentVariantLive(packed_1_3) &&
                              app1.active_agent_variant_index() == packed_1_3,
                        "Wave 41 Part A lifetime 1 applies packed modular (body=1, head=3) variant");
                    saved_triangles = app1.NonSandboxIsoActorTriangles();
                    Check(saved_triangles > 0U, "the saved modular actor has live triangles");
                    Check(app1.SaveToPcSlot(2U, "W41_CROSS").has_value(),
                        "Wave 41 Part A lifetime 1 persists OOSLOT02 slot 2 cleanly");
                    Access::ReleaseDiagnosticScene(app1);
                    Check(Access::HostMeshSnapshot(app1).resident_slots == 0U,
                        "Wave 41 Part A lifetime 1 tears down with 0 GPU mesh leaks");
                }
            }
        }

        // Lifetime 2: fresh OmegaApp pointing at the same save_dir loads Slot 2 and restores (body=1, head=3).
        {
            auto db2 = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);
            omega::runtime::LaunchOptions opts{};
            opts.data_root = slot_root;
            opts.level_code = "MINSK";
            auto started = omega::runtime::StartContent(opts);
            auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
            Check(db2.has_value() && started.has_value() && cfg.has_value(),
                "Wave 41 Part A lifetime 2 persistence/content/config boot cleanly");
            if (db2 && started && cfg)
            {
                auto created = Access::CreateNonSandbox(
                    std::move(*cfg), settings, std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    {}, std::nullopt, std::nullopt,
                    std::make_unique<omega::app::NativePersistence>(std::move(*db2)));
                Check(created.has_value(), "Wave 41 Part A lifetime 2 app creates cleanly");
                if (created)
                {
                    auto app2 = std::move(*created);
                    Check(app2.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                              .has_value(),
                        "Wave 41 Part A lifetime 2 enters DiagnosticPlay cleanly");
                    const std::uint32_t default_tris = app2.NonSandboxIsoActorTriangles();
                    Check(app2.active_agent_variant_index() == 0U,
                        "Wave 41 Part A fresh lifetime 2 starts at default (0, 0) variant");
                    Check(app2.LoadFromPcSlot(2U).has_value() &&
                              app2.active_agent_variant_index() == packed_1_3 &&
                              omega::content::UnpackAgentBodyVariant(
                                  app2.active_agent_variant_index()) == 1U &&
                              omega::content::UnpackAgentHeadVariant(
                                  app2.active_agent_variant_index()) == 3U &&
                              app2.NonSandboxIsoActorTriangles() != default_tris &&
                              app2.NonSandboxIsoActorTriangles() == saved_triangles,
                        "Wave 41 Part A OOSLOT02 reload restores (body=1, head=3) and the saved triangle count");
                    Check(Access::CheckVariantDiagnostics(app2),
                        "diagnostics distinguish selected, loaded and unavailable variant metadata");
                    Access::ReleaseDiagnosticScene(app2);
                    if (auto* db = Access::PersistenceDatabase(app2))
                    {
                        omega::persistence::PcSaveSlotStore store(*db);
                        const auto original = store.ReadSlot(2U);
                        if (original && *original)
                        {
                            auto damaged = **original;
                            damaged.summary.agent_variant_index = 0U;
                            damaged.checkpoint_blob = {std::byte{1U}};
                            damaged.summary.checkpoint_blob_bytes = 1U;
                            Check(store.WriteSlot(3U, damaged).has_value() &&
                                      !Access::LaunchSavedAgent(app2, 3U) &&
                                      !app2.textured_level_scene_active() &&
                                      app2.active_agent_variant_index() == packed_1_3 &&
                                      Access::HostMeshSnapshot(app2).resident_slots == 0U,
                                "a rejected cold load leaves the prior selection and no active scene");
                            Check(Access::LaunchSavedAgent(app2, 2U) &&
                                      app2.active_agent_variant_index() == packed_1_3 &&
                                      app2.NonSandboxIsoActorTriangles() != default_tris,
                                "Load Agent restores saved appearance after a rejected launch");
                            Check(Access::ExerciseCreateAgentSaveAndDeploy(app2, 0U, omega::app::CreationStart::Training) &&
                                      app2.NonSandboxIsoActorTriangles() == default_tris,
                                "Create Agent deploys the default selection to the chosen training level");
                            // The first deployment can switch levels. Only the second one is
                            // guaranteed to reuse the scene, so it must replace the mesh itself.
                            const auto deployed_level = Access::NonSandboxActiveLevelCode(app2);
                            Check(deployed_level == "TRAINING" &&
                                      Access::ExerciseCreateAgentSaveAndDeploy(app2, packed_1_3, omega::app::CreationStart::Training) &&
                                      Access::NonSandboxActiveLevelCode(app2) == deployed_level &&
                                      app2.NonSandboxIsoActorTriangles() != default_tris,
                                "same-scene Create Agent replaces the live mesh with the selected variant");
                            Check(Access::LaunchSavedAgent(app2, 0U) &&
                                      Access::NonSandboxActiveLevelCode(app2) == deployed_level &&
                                      app2.active_agent_variant_index() == 0U &&
                                      app2.NonSandboxIsoActorTriangles() == default_tris,
                                "same-scene Load Agent restores the earlier default appearance");
                            Check(Access::LaunchSavedAgent(app2, 2U) &&
                                      app2.active_agent_variant_index() == packed_1_3 &&
                                      app2.NonSandboxIsoActorTriangles() != default_tris,
                                "Load Agent switches back to the saved modular appearance");
                        }
                        else
                            Check(false, "cross-lifetime saved agent remains readable");
                    }
                    else
                        Check(false, "cross-lifetime native persistence remains available");
                    Access::ReleaseDiagnosticScene(app2);
                    Check(Access::HostMeshSnapshot(app2).resident_slots == 0U,
                        "Wave 41 Part A lifetime 2 tears down with 0 GPU mesh leaks");
                }
            }
        }

        // A cold PC slot must survive the next reducer tick without ever
        // confirming a profile. Compare both debrief command paths.
        for (bool mouse : {false, true})
        {
            auto db = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);
            omega::runtime::LaunchOptions opts{};
            opts.data_root = slot_root;
            opts.level_code = "MINSK";
            auto content = omega::runtime::StartContent(opts);
            auto cfg = omega::runtime::ParseConfigText("");
            Check(db && content && cfg, "start-route cold fixture opens");
            if (!db || !content || !cfg)
                continue;
            auto setup = settings;
            setup.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
            setup.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
            auto app = Access::CreateNonSandbox(std::move(*cfg), setup, std::move(*content), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {},
                std::nullopt, std::nullopt,
                std::make_unique<omega::app::NativePersistence>(std::move(*db)));
            Check(app && Access::LaunchSavedAgent(*app, 0U), "cold training slot loads");
            if (!app || !app->textured_level_scene_active())
                continue;
            const auto before = Access::NonSandboxMissionElapsedMs(*app);
            Access::SetNextRunElapsedOverride(*app, std::chrono::milliseconds{50});
            Check(app->Run(1) && Access::NonSandboxActiveLevelCode(*app) == "TRAINING" &&
                      !Access::ActiveProfileConfirmed(*app) &&
                      Access::NonSandboxMissionElapsedMs(*app) > before,
                "cold training resume advances without creating a campaign owner");
            Access::TriggerNonSandboxDebrief(*app);
            if (mouse)
                Access::ClickNextMission(*app);
            else
                Check(PushKey(SDL_SCANCODE_RETURN, true) && app->Run(1) &&
                          PushKey(SDL_SCANCODE_RETURN, false) && app->Run(1),
                    "keyboard Next Mission input completes");
            Check(Access::NonSandboxActiveLevelCode(*app) == "TORONTO1" &&
                      !app->non_sandbox_debrief_open(),
                "both training debrief paths select the campaign opening");
            Access::ReleaseDiagnosticScene(*app);
        }
    }

    // Part B: Live INV: pickup "SUPPLY ACQUIRED" caption + audio cue + enhanced_hud preservation.
    {
        const std::filesystem::path src_root = work_dir / "wave27_full_stack_root";
        const std::filesystem::path pickup_root = work_dir / "wave41_pickup_root";
        std::error_code copy_ec;
        std::filesystem::remove_all(pickup_root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, pickup_root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 41 Part B copies isolated wave27_full_stack_root fixture cleanly");
        if (copy_ec)
            return;

        omega::runtime::RuntimeSettings p_settings = settings;
        p_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        p_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        p_settings.accessibility.audio_cue_captions = true;

        omega::runtime::LaunchOptions opts{};
        opts.data_root = pickup_root;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(),
            "Wave 41 Part B pickup content + config start cleanly");
        if (!started || !cfg)
            return;

        auto created = Access::CreateNonSandbox(
            std::move(*cfg), p_settings, std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, std::nullopt);
        Check(created.has_value(), "Wave 41 Part B pickup app creates cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        Access::InstallRetailBundleForTest(app,
            omega::content::FrontEndScreenKey::Title,
            MakeSyntheticVanillaFontTitleBundle());
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value() &&
                  Access::NonSandboxAudioAttached(app) &&
                  app.NonSandboxPickupCount() >= 1U,
            "Wave 41 Part B enters DiagnosticPlay with attached audio and INV pickups");

        const auto step_one = [&]() {
            Access::SetNextRunElapsedOverride(app, p_settings.frame.simulation_step);
            return app.Run(1).has_value();
        };

        // Clear fixture .SUB cues so timed dialogue cannot race with the pickup Action caption.
        Access::SeedNonSandboxLevelSubtitlesForTest(app, {});
        Check(step_one(), "Wave 41 Part B initial step activates enhanced_hud");
        Access::AdvanceSubtitlesAndRefresh(app, 3300U);
        Access::SetObjectiveBannerSeconds(app, 0.0F);
        Access::RefreshEnhancedHudDirect(app);

        const std::uint64_t audio_before = Access::NonSandboxAudioEnqueued(app);
        Access::SetNonSandboxPlayerPosition(
            app, omega::asset::Float3IR{.x = 3.0F, .y = 0.0F, .z = 0.0F});
        for (int s = 0; s < 6 && Access::NonSandboxCollectedPickups(app) == 0U; ++s)
            Check(step_one(), "Wave 41 Part B steps onto INV pickup 0");

        Check(Access::NonSandboxCollectedPickups(app) >= 1U &&
                  Access::CaptionStripLastLine(app).find("SUPPLY ACQUIRED") != std::string::npos &&
                  Access::NonSandboxAudioEnqueued(app) > audio_before &&
                  Access::NonSandboxObjectiveBannerRemainingSeconds(app) > 3.0F &&
                  Access::ActiveOverlayDrawList(app).commands().size() >= 2U,
            "Wave 41 Part B INV pickup emits SUPPLY ACQUIRED caption, audio cue, objective banner, and preserves enhanced_hud + caption_strip overlays");

        Access::ReleaseDiagnosticScene(app);
        Check(!Access::HasCaptionStripTexture(app) &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "Wave 41 Part B pickup test tears down with 0 caption or GPU mesh leaks");
    }
}

void TestWave42CoopCombatEventAudioAndCooldownParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave42_coop_audio_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 42 copies isolated wave30_full_parity_root fixture cleanly");
        if (copy_ec)
            return;
    }

    omega::runtime::RuntimeSettings w42_settings = settings;
    w42_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w42_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
    w42_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(), "Wave 42 MINSK content + config start cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w42_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt);
    Check(created.has_value(), "Wave 42 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value() &&
              Access::NonSandboxAudioAttached(app),
        "Wave 42 enters DiagnosticPlay with attached AudioMixStream");

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w42_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };

    omega::multiplayer_net::MpSessionRunner ext_host;
    const omega::multiplayer_net::MpSessionRunnerHostConfig host_cfg{
        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
        .session_id = 4201U,
        .lobby_name = "W42COOP",
        .host_player_name = "BravoHost",
        .match_seed = 42U,
        .tick_rate_hz = 60U,
        .auto_start_when_ready = true,
        .min_players_to_auto_start = 2U,
    };
    Check(ext_host.StartHost(host_cfg, 0U).has_value() &&
              ext_host.SetReady(true, ext_host.current_time_ms()).has_value(),
        "Wave 42 loopback co-op host starts cleanly");
    const std::uint16_t host_port = ext_host.bound_endpoint().port;

    auto app_client = std::make_unique<omega::multiplayer_net::MpSessionRunner>();
    const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
        .host_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(host_port),
        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
        .player_name = "AlphaClient",
        .client_nonce = 4277U,
        .auto_ready = true,
        .interpolation_delay_ms = 0U,
    };
    Check(app_client->StartClient(client_cfg, 0U).has_value(),
        "Wave 42 loopback co-op client starts cleanly");

    bool in_match = false;
    for (int i = 0; i < 80 && !in_match; ++i)
    {
        static_cast<void>(ext_host.Step(0.02, {}));
        static_cast<void>(app_client->Step(0.02, {}));
        if (ext_host.ViewModel().state == omega::multiplayer::MpSessionState::InMatch &&
            app_client->ViewModel().state == omega::multiplayer::MpSessionState::InMatch)
        {
            in_match = true;
        }
    }
    Check(in_match && Access::AttachNonSandboxMpSessionForTest(app, std::move(app_client), false),
        "Wave 42 loopback host and client enter InMatch cleanly");

    Access::SetNonSandboxPlayerPosition(
        app, omega::asset::Float3IR{.x = 0.0F, .y = -8.0F, .z = 0.0F});
    for (int i = 0; i < 3; ++i)
        Check(step_one(), "Wave 42 initial burst clear step advances cleanly");

    const std::uint64_t ev_base = Access::NonSandboxMpCoopEventsReceived(app);
    const std::uint64_t audio_base = Access::NonSandboxAudioEnqueued(app);
    std::uint32_t host_tick = 10U;
    std::uint32_t ev_seq = 0U;

    const auto make_host_pose = [&]() {
        return omega::multiplayer::SandboxActorPoseFrame{
            .peer_slot = 0U,
            .tick = ++host_tick,
            .pos = {2.0F, 4.0F, 0.0F},
            .yaw_radians = 0.0F,
            .anim_phase = 0.1F,
            .hp = 100.0F,
            .flags = omega::multiplayer::kSandboxPoseFlagMoving,
            .objective_mask = 0U,
        };
    };

    const auto pump_until_events = [&](const std::uint64_t target_events) {
        for (int i = 0; i < 24 && Access::NonSandboxMpCoopEventsReceived(app) < target_events; ++i)
        {
            static_cast<void>(ext_host.Step(0.02, make_host_pose()));
            Check(step_one(), "Wave 42 co-op event delivery step succeeds");
        }
    };

    // Test 1: Same-step WeaponShot burst (3 events) rate-limited to 1 Fire enqueue (< 0.045s).
    for (int i = 0; i < 3; ++i)
    {
        const omega::multiplayer::CoopGameplayEvent shot_ev{
            .peer_slot = 0U,
            .event_seq = ++ev_seq,
            .tick = host_tick + 1U,
            .kind = omega::multiplayer::CoopEventKind::WeaponShot,
            .flags = 0U,
            .weapon_item_id = 1U,
            .target_index = 0U,
            .mask = 0U,
            .vec_a = {2.0F, 4.0F, 1.5F},
            .vec_b = {0.0F, 1.0F, 0.0F},
            .scalar_a = 0.0F,
            .scalar_b = 0.0F,
        };
        Check(ext_host.QueueLocalCoopEvent(shot_ev).has_value(),
            "Wave 42 Test 1 queues WeaponShot co-op event cleanly");
    }
    pump_until_events(ev_base + 3U);
    Check(Access::NonSandboxMpCoopEventsReceived(app) == ev_base + 3U &&
              Access::NonSandboxAudioEnqueued(app) == audio_base + 1U,
        "Wave 42 Test 1 rate-limits 3 back-to-back WeaponShot OOCOOP01 events to 1 Fire enqueue");

    // Test 2: Independent NpcDamaged channel (Hit != Fire cooldown) fires immediately.
    {
        const omega::multiplayer::CoopGameplayEvent hit_ev{
            .peer_slot = 0U,
            .event_seq = ++ev_seq,
            .tick = host_tick + 1U,
            .kind = omega::multiplayer::CoopEventKind::NpcDamaged,
            .flags = 0U,
            .weapon_item_id = 0U,
            .target_index = 0U,
            .mask = 0U,
            .vec_a = {0.0F, 0.0F, 0.0F},
            .vec_b = {0.0F, 0.0F, 0.0F},
            .scalar_a = 25.0F,
            .scalar_b = 75.0F,
        };
        Check(ext_host.QueueLocalCoopEvent(hit_ev).has_value(),
            "Wave 42 Test 2 queues NpcDamaged co-op event cleanly");
    }
    pump_until_events(ev_base + 4U);
    Check(Access::NonSandboxMpCoopEventsReceived(app) == ev_base + 4U &&
              Access::NonSandboxAudioEnqueued(app) == audio_base + 2U,
        "Wave 42 Test 2 NpcDamaged Hit audio triggers on independent cooldown channel");

    // Test 3: After >= 0.060s (4 steps ~68ms > 0.045s), Fire cooldown recovers cleanly.
    for (int i = 0; i < 4; ++i)
        Check(step_one(), "Wave 42 Test 3 cooldown recovery step advances cleanly");
    {
        const omega::multiplayer::CoopGameplayEvent shot2_ev{
            .peer_slot = 0U,
            .event_seq = ++ev_seq,
            .tick = host_tick + 1U,
            .kind = omega::multiplayer::CoopEventKind::WeaponShot,
            .flags = 0U,
            .weapon_item_id = 1U,
            .target_index = 0U,
            .mask = 0U,
            .vec_a = {2.0F, 4.0F, 1.5F},
            .vec_b = {0.0F, 1.0F, 0.0F},
            .scalar_a = 0.0F,
            .scalar_b = 0.0F,
        };
        Check(ext_host.QueueLocalCoopEvent(shot2_ev).has_value(),
            "Wave 42 Test 3 queues post-cooldown WeaponShot co-op event cleanly");
    }
    pump_until_events(ev_base + 5U);
    Check(Access::NonSandboxMpCoopEventsReceived(app) == ev_base + 5U &&
              Access::NonSandboxAudioEnqueued(app) >= audio_base + 3U,
        "Wave 42 Test 3 Fire audio cooldown recovers cleanly after >= 60ms");

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 42 co-op combat audio test tears down with 0 GPU mesh leaks");
}

void TestWave43CheckpointArmorDangerAndGadgetLoadoutRestoreParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave43_chk_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 43 copies isolated wave30_full_parity_root fixture cleanly");
        if (copy_ec)
            return;
    }

    omega::runtime::RuntimeSettings w43_settings = settings;
    w43_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w43_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(), "Wave 43 MINSK content + config start cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w43_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt);
    Check(created.has_value(), "Wave 43 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Access::InstallRetailBundleForTest(app,
        omega::content::FrontEndScreenKey::Title,
        MakeSyntheticVanillaFontTitleBundle());
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 43 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w43_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        return step_one();
    };
    const auto tap_zero_sim = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
        return app.Run(1).has_value();
    };

    Check(step_one(), "Wave 43 initial step activates non-sandbox world");
    Access::SetObjectiveBannerSeconds(app, 0.0F);
    Access::RefreshEnhancedHudDirect(app);

    // Switch to Gadget, set armor=42 & danger=0.64, snapshot baseline HUD pixels.
    Check(tap(SDL_SCANCODE_3) &&
              Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Gadget,
        "Wave 43 selects LoadoutSlot::Gadget cleanly");
    Access::SetObjectiveBannerSeconds(app, 0.0F);
    Check(Access::SetNonSandboxArmorAndDanger(app, 42U, 0.64F),
        "Wave 43 sets armor=42 and danger=0.64 cleanly");
    Access::RefreshEnhancedHudDirect(app);
    const auto chk_hud_span = Access::EnhancedHudPixels(app);
    const std::vector<std::uint8_t> chk_hud_px(chk_hud_span.begin(), chk_hud_span.end());
    Check(!chk_hud_px.empty(), "Wave 43 captures non-empty baseline checkpoint HUD pixels");

    // Capture live checkpoint via F6 (zero sim steps so danger_level=0.64 does not decay).
    Check(tap_zero_sim(SDL_SCANCODE_F6) &&
              Access::NonSandboxCheckpointCaptures(app) == 1U,
        "Wave 43 F6 captures live non-sandbox checkpoint cleanly");

    // Mutate live state away from checkpoint: Primary slot, armor=91, danger=0.12, fire weapon.
    Check(tap(SDL_SCANCODE_1) &&
              Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
        "Wave 43 switches mutated state to LoadoutSlot::Primary");
    Check(Access::SetNonSandboxArmorAndDanger(app, 91U, 0.12F) &&
              PushKey(SDL_SCANCODE_F, true) && step_one() &&
              PushKey(SDL_SCANCODE_F, false) && step_one(),
        "Wave 43 mutates armor=91, danger=0.12, and fires Primary weapon");
    for (int decay = 0; decay < 12; ++decay)
        Check(step_one(), "Wave 43 decays transient muzzle/hit marker timer before F7");
    Access::SetObjectiveBannerSeconds(app, 0.0F);
    Access::RefreshEnhancedHudDirect(app);
    const auto mut_hud_span = Access::EnhancedHudPixels(app);
    Check(mut_hud_span.size() == chk_hud_px.size() &&
              !std::equal(mut_hud_span.begin(), mut_hud_span.end(),
                  chk_hud_px.begin(), chk_hud_px.end()),
        "Wave 43 mutated Primary/armor/danger state renders distinct HUD pixels from checkpoint");

    // Restore checkpoint via F7 (zero sim steps -> exact armor, danger, Gadget slot, and HUD pixels!).
    Check(tap_zero_sim(SDL_SCANCODE_F7) &&
              Access::NonSandboxCheckpointRestores(app) == 1U,
        "Wave 43 F7 restores live non-sandbox checkpoint cleanly");
    Access::SetObjectiveBannerSeconds(app, 0.0F);
    Access::RefreshEnhancedHudDirect(app);
    const auto* const world = Access::NonSandboxMissionWorld(app);
    const auto restored_hud_span = Access::EnhancedHudPixels(app);
    Check(world != nullptr &&
              world->player_armor() == 42U &&
              std::fabs(world->danger_level() - 0.64F) < 1.0e-5F &&
              Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Gadget,
        "Wave 43 F7 restore recovers exact armor=42, danger=0.64, and LoadoutSlot::Gadget");
    Check(restored_hud_span.size() == chk_hud_px.size() &&
              std::equal(restored_hud_span.begin(), restored_hud_span.end(),
                  chk_hud_px.begin(), chk_hud_px.end()),
        "Wave 43 F7 restore reproduces exact checkpoint EnhancedHudPixels byte-for-byte");

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 43 checkpoint parity test tears down with 0 GPU mesh leaks");
}

void TestWave44CheckpointRestoreClearsTransientRecoilTracersAndRefreshesHud(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave44_vfx_chk_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 44 copies isolated wave30_full_parity_root fixture cleanly");
        if (copy_ec)
            return;
    }

    omega::runtime::RuntimeSettings w44_settings = settings;
    w44_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w44_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(), "Wave 44 MINSK content + config start cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w44_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt);
    Check(created.has_value(), "Wave 44 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 44 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w44_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap_zero_sim = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
        return app.Run(1).has_value();
    };

    Check(step_one(), "Wave 44 initial step activates CustomIpca EnhancedTacticalHud");
    Access::SetObjectiveBannerSeconds(app, 0.0F);
    Access::RefreshEnhancedHudDirect(app);
    const auto chk_hud_span = Access::EnhancedHudPixels(app);
    const std::vector<std::uint8_t> chk_hud_px(chk_hud_span.begin(), chk_hud_span.end());
    Check(!chk_hud_px.empty(), "Wave 44 captures non-empty CustomIpca baseline HUD pixels");

    // Capture live checkpoint via F6 with zero simulation steps.
    Check(tap_zero_sim(SDL_SCANCODE_F6) &&
              Access::NonSandboxCheckpointCaptures(app) == 1U,
        "Wave 44 F6 captures live non-sandbox checkpoint cleanly");

    // Fire + reload in rapid succession (ZERO extra decay steps!) so recoil, reload anim, and tracer are all active.
    Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
              PushKey(SDL_SCANCODE_F, false) && step_one() &&
              PushKey(SDL_SCANCODE_R, true) && step_one() &&
              PushKey(SDL_SCANCODE_R, false),
        "Wave 44 fires and reloads immediately after F6 checkpoint");
    const auto mut_hud_span = Access::EnhancedHudPixels(app);
    Check(Access::NonSandboxReloadAnimRemainingSeconds(app) > 1.0F &&
              Access::NonSandboxActiveTracerCount(app) >= 1U &&
              Access::NonSandboxRecoilState(app).pitch_radians > 0.0F &&
              mut_hud_span.size() == chk_hud_px.size() &&
              !std::equal(mut_hud_span.begin(), mut_hud_span.end(),
                  chk_hud_px.begin(), chk_hud_px.end()),
        "Wave 44 active reload, tracer, recoil tilt, and mutated CustomIpca HUD pixels are live before F7");

    // Immediately restore via F7 with zero extra decay steps and WITHOUT calling RefreshEnhancedHudDirect!
    Check(tap_zero_sim(SDL_SCANCODE_F7) &&
              Access::NonSandboxCheckpointRestores(app) == 1U,
        "Wave 44 F7 restores live checkpoint immediately with zero decay steps");
    const auto restored_hud_span = Access::EnhancedHudPixels(app);
    Check(Access::NonSandboxReloadAnimRemainingSeconds(app) == 0.0F &&
              Access::NonSandboxActiveTracerCount(app) == 0U &&
              Access::NonSandboxRecoilState(app).pitch_radians == 0.0F &&
              Access::NonSandboxRecoilState(app).yaw_jitter_radians == 0.0F,
        "Wave 44 F7 restore immediately clears transient reload, tracer, and recoil camera tilt state");
    Check(restored_hud_span.size() == chk_hud_px.size() &&
              std::equal(restored_hud_span.begin(), restored_hud_span.end(),
                  chk_hud_px.begin(), chk_hud_px.end()),
        "Wave 44 F7 auto-refreshes CustomIpca HUD to match checkpoint pixels byte-for-byte without manual refresh");

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 44 zero-decay F7 restore test tears down with 0 GPU mesh leaks");
}

void TestWave45LoadFromPcSlotClearsTransientCombatVfxAndRefreshesHud(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave45_slot_vfx_root";
    const std::filesystem::path save_dir = work_dir / "wave45_saves";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 45 copies isolated wave30_full_parity_root fixture cleanly");
        if (copy_ec)
            return;
    }

    omega::persistence::SaveDatabaseLimits wide_limits{};
    wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
    auto db = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);

    omega::runtime::RuntimeSettings w45_settings = settings;
    w45_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w45_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w45_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(db.has_value() && started.has_value() && cfg.has_value(),
        "Wave 45 persistence, MINSK content, and config bootstrap cleanly");
    if (!db || !started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w45_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt,
        std::make_unique<omega::app::NativePersistence>(std::move(*db)));
    Check(created.has_value(), "Wave 45 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 45 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w45_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };

    Check(step_one(), "Wave 45 initial step activates CustomIpca EnhancedTacticalHud");
    // Expire any spawn-in Objective caption/banner so later Action slot-loaded caption surfaces cleanly.
    Access::AdvanceSubtitlesAndRefresh(app, 3300U);
    Access::SetObjectiveBannerSeconds(app, 0.0F);
    Access::RefreshEnhancedHudDirect(app);
    const auto slot_hud_span = Access::EnhancedHudPixels(app);
    const std::vector<std::uint8_t> slot_hud_px(slot_hud_span.begin(), slot_hud_span.end());
    Check(!slot_hud_px.empty(), "Wave 45 captures non-empty CustomIpca baseline HUD pixels");

    Check(app.SaveToPcSlot(1U, "W45_VFX").has_value(),
        "Wave 45 SaveToPcSlot(1, W45_VFX) persists cleanly");

    // Fire + reload in rapid succession with zero extra decay steps.
    Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
              PushKey(SDL_SCANCODE_F, false) && step_one() &&
              PushKey(SDL_SCANCODE_R, true) && step_one() &&
              PushKey(SDL_SCANCODE_R, false),
        "Wave 45 fires and reloads immediately after SaveToPcSlot");
    const auto mut_hud_span = Access::EnhancedHudPixels(app);
    Check(Access::NonSandboxReloadAnimRemainingSeconds(app) > 1.0F &&
              Access::NonSandboxActiveTracerCount(app) >= 1U &&
              Access::NonSandboxRecoilState(app).pitch_radians > 0.0F &&
              mut_hud_span.size() == slot_hud_px.size() &&
              !std::equal(mut_hud_span.begin(), mut_hud_span.end(),
                  slot_hud_px.begin(), slot_hud_px.end()),
        "Wave 45 active reload, tracer, recoil tilt, and mutated CustomIpca HUD pixels are live before LoadFromPcSlot");

    // Directly call LoadFromPcSlot(1) with ZERO extra steps and WITHOUT calling RefreshEnhancedHudDirect!
    Check(app.LoadFromPcSlot(1U).has_value(),
        "Wave 45 LoadFromPcSlot(1) succeeds directly with zero decay steps");
    const auto restored_hud_span = Access::EnhancedHudPixels(app);
    Check(Access::NonSandboxReloadAnimRemainingSeconds(app) == 0.0F &&
              Access::NonSandboxActiveTracerCount(app) == 0U &&
              Access::NonSandboxRecoilState(app).pitch_radians == 0.0F &&
              Access::NonSandboxRecoilState(app).yaw_jitter_radians == 0.0F,
        "Wave 45 LoadFromPcSlot immediately clears transient reload, tracer, and recoil camera tilt state");
    Check(restored_hud_span.size() == slot_hud_px.size() &&
              std::equal(restored_hud_span.begin(), restored_hud_span.end(),
                  slot_hud_px.begin(), slot_hud_px.end()),
        "Wave 45 LoadFromPcSlot auto-refreshes CustomIpca HUD to match baseline pixels byte-for-byte without manual refresh");

    Access::AdvanceSubtitlesAndRefresh(app, 0U);
    Check(Access::CaptionStripLastLine(app).find("PC SAVE SLOT LOADED") != std::string::npos,
        "Wave 45 LoadFromPcSlot emits PC SAVE SLOT LOADED accessibility caption");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 45 LoadFromPcSlot VFX reset test tears down with 0 caption or GPU mesh leaks");
}

void TestWave46InteractiveSaveSlotsModalLoadAndPauseVfxFreezeParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave46_modal_vfx_root";
    const std::filesystem::path save_dir = work_dir / "wave46_saves";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 46 copies isolated wave30_full_parity_root fixture cleanly");
        if (copy_ec)
            return;
    }

    omega::persistence::SaveDatabaseLimits wide_limits{};
    wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
    auto db = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);

    omega::runtime::RuntimeSettings w46_settings = settings;
    w46_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w46_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w46_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(db.has_value() && started.has_value() && cfg.has_value(),
        "Wave 46 persistence, MINSK content, and config bootstrap cleanly");
    if (!db || !started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w46_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt,
        std::make_unique<omega::app::NativePersistence>(std::move(*db)));
    Check(created.has_value(), "Wave 46 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 46 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w46_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap_zero_sim = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
        return app.Run(1).has_value();
    };

    Check(step_one(), "Wave 46 initial step activates CustomIpca EnhancedTacticalHud");
    Access::AdvanceSubtitlesAndRefresh(app, 3300U);
    Access::SetObjectiveBannerSeconds(app, 0.0F);
    Access::RefreshEnhancedHudDirect(app);
    const auto baseline_hud_span = Access::EnhancedHudPixels(app);
    const std::vector<std::uint8_t> baseline_hud_px(
        baseline_hud_span.begin(), baseline_hud_span.end());
    Check(!baseline_hud_px.empty(), "Wave 46 captures non-empty CustomIpca baseline HUD pixels");

    // 1. Live keyboard save into Slot 2 (index 1): F8 -> DOWN -> RETURN -> F8.
    Check(tap_zero_sim(SDL_SCANCODE_F8) && app.save_slots_panel_open(),
        "Wave 46 F8 opens PcSaveSlotsPanel");
    Check(tap_zero_sim(SDL_SCANCODE_DOWN) &&
              tap_zero_sim(SDL_SCANCODE_RETURN) &&
              tap_zero_sim(SDL_SCANCODE_F8) &&
              !app.save_slots_panel_open(),
        "Wave 46 saves Slot 2 via DOWN + RETURN and closes PcSaveSlotsPanel via F8");

    // 2. Fire + reload with zero extra decay steps to establish live transient combat VFX.
    Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
              PushKey(SDL_SCANCODE_F, false) && step_one() &&
              PushKey(SDL_SCANCODE_R, true) && step_one() &&
              PushKey(SDL_SCANCODE_R, false),
        "Wave 46 fires and reloads to trigger transient combat VFX");
    const auto mut_hud_span = Access::EnhancedHudPixels(app);
    Check(Access::NonSandboxReloadAnimRemainingSeconds(app) > 1.0F &&
              Access::NonSandboxActiveTracerCount(app) >= 1U &&
              Access::NonSandboxRecoilState(app).pitch_radians > 0.0F &&
              mut_hud_span.size() == baseline_hud_px.size() &&
              !std::equal(mut_hud_span.begin(), mut_hud_span.end(),
                  baseline_hud_px.begin(), baseline_hud_px.end()),
        "Wave 46 active reload, tracer, recoil tilt, and mutated HUD are live before modal freeze");

    // 3. Re-open PcSaveSlotsPanel via F8 and verify 6 frames freeze all transient VFX timers!
    Check(tap_zero_sim(SDL_SCANCODE_F8) && app.save_slots_panel_open(),
        "Wave 46 F8 re-opens PcSaveSlotsPanel over live combat VFX");
    const float frozen_reload = Access::NonSandboxReloadAnimRemainingSeconds(app);
    const std::size_t frozen_tracers = Access::NonSandboxActiveTracerCount(app);
    const float frozen_pitch = Access::NonSandboxRecoilState(app).pitch_radians;
    for (int i = 0; i < 6; ++i)
        Check(step_one(), "Wave 46 modal-open freeze frame advances cleanly");
    Check(Access::NonSandboxReloadAnimRemainingSeconds(app) == frozen_reload &&
              Access::NonSandboxActiveTracerCount(app) == frozen_tracers &&
              Access::NonSandboxRecoilState(app).pitch_radians == frozen_pitch,
        "Wave 46 PcSaveSlotsPanel freezes reload, tracer, and recoil timers across 6 frames");

    // 4. Inside modal: DOWN (Slot 2) + L (Load) clears VFX and updates caption immediately!
    Check(tap_zero_sim(SDL_SCANCODE_DOWN) &&
              tap_zero_sim(SDL_SCANCODE_L) &&
              app.save_slots_panel_open(),
        "Wave 46 DOWN + L loads Slot 2 while keeping PcSaveSlotsPanel open");
    Check(Access::NonSandboxReloadAnimRemainingSeconds(app) == 0.0F &&
              Access::NonSandboxActiveTracerCount(app) == 0U &&
              Access::NonSandboxRecoilState(app).pitch_radians == 0.0F &&
              Access::NonSandboxRecoilState(app).yaw_jitter_radians == 0.0F &&
              Access::CaptionStripLastLine(app).find("PC SAVE SLOT LOADED") != std::string::npos,
        "Wave 46 modal L-key load immediately clears transient VFX and updates PC SAVE SLOT LOADED caption");

    // 5. Close modal via F8 with zero post-close simulation steps and NO RefreshEnhancedHudDirect!
    Check(tap_zero_sim(SDL_SCANCODE_F8) && !app.save_slots_panel_open(),
        "Wave 46 F8 closes PcSaveSlotsPanel cleanly");
    const auto restored_hud_span = Access::EnhancedHudPixels(app);
    Check(restored_hud_span.size() == baseline_hud_px.size() &&
              std::equal(restored_hud_span.begin(), restored_hud_span.end(),
                  baseline_hud_px.begin(), baseline_hud_px.end()),
        "Wave 46 closing PcSaveSlotsPanel restores exact CustomIpca HUD pixels byte-for-byte without manual refresh");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 46 interactive save-slots modal test tears down with 0 caption or GPU mesh leaks");
}

void TestWave47DebriefTabCycleAndReplayTransientStateResetParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave47_debrief_replay_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 47 copies isolated wave30_full_parity_root fixture cleanly");
        if (copy_ec)
            return;
    }

    omega::runtime::RuntimeSettings w47_settings = settings;
    w47_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w47_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w47_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(), "Wave 47 MINSK content + config start cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w47_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt);
    Check(created.has_value(), "Wave 47 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 47 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w47_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap_zero_sim = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
        return app.Run(1).has_value();
    };

    // Fire at AGENT_A ahead at (0, 12, 0) -> live muzzle flash, hit marker, recoil, and HOSTILE ALERTED caption.
    Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
              PushKey(SDL_SCANCODE_F, false),
        "Wave 47 fires at NPC to seed live muzzle flash, hit marker, recoil, and alert caption");
    Check(Access::NonSandboxMuzzleFlashRemainingSeconds(app) > 0.0F &&
              Access::NonSandboxHitMarkerRemainingSeconds(app) > 0.0F &&
              Access::NonSandboxRecoilState(app).pitch_radians > 0.0F &&
              Access::HasCaptionStripTexture(app) &&
              !Access::CaptionStripLastLine(app).empty(),
        "Wave 47 muzzle flash, hit marker, recoil, and active caption are live prior to debrief");

    // Open debrief with zero extra sim steps so transient VFX timers remain live.
    Access::TriggerNonSandboxDebrief(app);
    Check(Access::RefreshDebriefDirect(app) &&
              app.non_sandbox_debrief_open() &&
              app.pc_debrief_panel_active() &&
              Access::NonSandboxDebriefTab(app) == omega::gameplay::DebriefTab::Completed,
        "Wave 47 debrief opens on COMPLETED tab with live transient timers");
    const auto deb_completed_span = Access::PcDebriefPixels(app);
    const std::vector<std::uint8_t> deb_completed(
        deb_completed_span.begin(), deb_completed_span.end());

    // ] (RIGHTBRACKET) -> Failed, [ (LEFTBRACKET) -> Completed (exact pixels), TAB (ToggleCamera) -> Failed.
    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
              Access::NonSandboxDebriefTab(app) == omega::gameplay::DebriefTab::Failed,
        "Wave 47 RIGHTBRACKET switches debrief tab to FAILED");
    const auto deb_failed_span = Access::PcDebriefPixels(app);
    Check(!deb_completed.empty() &&
              deb_failed_span.size() == deb_completed.size() &&
              !std::equal(deb_failed_span.begin(), deb_failed_span.end(),
                  deb_completed.begin(), deb_completed.end()),
        "Wave 47 debrief FAILED tab renders distinct pixels from COMPLETED");

    Check(tap_zero_sim(SDL_SCANCODE_LEFTBRACKET) &&
              Access::NonSandboxDebriefTab(app) == omega::gameplay::DebriefTab::Completed,
        "Wave 47 LEFTBRACKET switches debrief tab back to COMPLETED");
    const auto deb_back_span = Access::PcDebriefPixels(app);
    Check(std::equal(deb_back_span.begin(), deb_back_span.end(),
              deb_completed.begin(), deb_completed.end()),
        "Wave 47 LEFTBRACKET back to COMPLETED reproduces exact pixels");

    Check(tap_zero_sim(SDL_SCANCODE_TAB) &&
              Access::NonSandboxDebriefTab(app) == omega::gameplay::DebriefTab::Failed,
        "Wave 47 TAB (kSandboxToggleCameraAction) toggles debrief tab to FAILED");

    // Press R to replay MINSK while muzzle flash / hit marker / alert caption are still live.
    Check(tap_zero_sim(SDL_SCANCODE_R) &&
              !app.non_sandbox_debrief_open() &&
              !app.pc_debrief_panel_active(),
        "Wave 47 R replays MINSK cleanly and closes debrief panel");
    Check(Access::NonSandboxMuzzleFlashRemainingSeconds(app) == 0.0F &&
              Access::NonSandboxHitMarkerRemainingSeconds(app) == 0.0F &&
              Access::NonSandboxRecoilState(app).pitch_radians == 0.0F &&
              !Access::HasCaptionStripTexture(app) &&
              Access::CaptionStripLastLine(app).empty(),
        "Wave 47 R-replay via CommitSwappedNonSandboxPresentation clears muzzle flash, hit marker, recoil, and stale subtitle_queue");

    // Advance 1 step on replayed level and confirm stale HOSTILE ALERTED never re-surfaces!
    Check(step_one() &&
              Access::CaptionStripLastLine(app).find("HOSTILE ALERTED") == std::string::npos &&
              Access::NonSandboxHitMarkerRemainingSeconds(app) == 0.0F &&
              !Access::ActiveMeshDrawList(app).commands().empty(),
        "Wave 47 replayed level frame 1 stays free of stale HOSTILE ALERTED / hit marker with live 3D draws");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 47 debrief replay test tears down with 0 caption or GPU mesh leaks");
}

void TestWave48InteractivePauseMenuFreezeAndRestartResetParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave48_pause_restart_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 48 copies isolated wave30_full_parity_root fixture cleanly");
        if (copy_ec)
            return;
    }

    omega::runtime::RuntimeSettings w48_settings = settings;
    w48_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w48_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w48_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(), "Wave 48 MINSK content + config start cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w48_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt);
    Check(created.has_value(), "Wave 48 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 48 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w48_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap_zero_sim = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
        return app.Run(1).has_value();
    };

    // Snapshot clean frame-0 baseline HUD (objective_banner=3.5s, 0 recoil/hit/muzzle) matching fresh restart state.
    Access::RefreshEnhancedHudDirect(app);
    const auto baseline_hud_span = Access::EnhancedHudPixels(app);
    const std::vector<std::uint8_t> baseline_hud_px(
        baseline_hud_span.begin(), baseline_hud_span.end());
    Check(!baseline_hud_px.empty(), "Wave 48 captures non-empty clean frame-0 CustomIpca HUD pixels");

    // Fire (step 1) then release F + press R (step 2) so muzzle flash, hit marker, reload, tracer, recoil & caption are all live.
    Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
              PushKey(SDL_SCANCODE_F, false) && PushKey(SDL_SCANCODE_R, true) && step_one() &&
              PushKey(SDL_SCANCODE_R, false),
        "Wave 48 fires and reloads against AGENT_A");
    const auto mut_hud_span = Access::EnhancedHudPixels(app);
    Check(Access::NonSandboxMuzzleFlashRemainingSeconds(app) > 0.0F &&
              Access::NonSandboxHitMarkerRemainingSeconds(app) > 0.0F &&
              Access::NonSandboxReloadAnimRemainingSeconds(app) > 1.0F &&
              Access::NonSandboxActiveTracerCount(app) >= 1U &&
              Access::NonSandboxRecoilState(app).pitch_radians > 0.0F &&
              Access::HasCaptionStripTexture(app) &&
              !Access::CaptionStripLastLine(app).empty() &&
              mut_hud_span.size() == baseline_hud_px.size() &&
              !std::equal(mut_hud_span.begin(), mut_hud_span.end(),
                  baseline_hud_px.begin(), baseline_hud_px.end()),
        "Wave 48 all 5 transient combat VFX timers, active caption, and mutated HUD are live prior to Pause");

    // Open Pause Menu via P and confirm 6 simulation frames freeze all 5 transient timers identically.
    Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open(),
        "Wave 48 P opens PcPauseMenu cleanly");
    const float frozen_muzzle = Access::NonSandboxMuzzleFlashRemainingSeconds(app);
    const float frozen_hit = Access::NonSandboxHitMarkerRemainingSeconds(app);
    const float frozen_reload = Access::NonSandboxReloadAnimRemainingSeconds(app);
    const std::size_t frozen_tracers = Access::NonSandboxActiveTracerCount(app);
    const float frozen_pitch = Access::NonSandboxRecoilState(app).pitch_radians;
    for (int i = 0; i < 6; ++i)
        Check(step_one(), "Wave 48 paused freeze frame advances cleanly");
    Check(Access::NonSandboxMuzzleFlashRemainingSeconds(app) == frozen_muzzle &&
              Access::NonSandboxHitMarkerRemainingSeconds(app) == frozen_hit &&
              Access::NonSandboxReloadAnimRemainingSeconds(app) == frozen_reload &&
              Access::NonSandboxActiveTracerCount(app) == frozen_tracers &&
              Access::NonSandboxRecoilState(app).pitch_radians == frozen_pitch,
        "Wave 48 PcPauseMenu freezes muzzle flash, hit marker, reload, tracer, and recoil timers across 6 frames");

    // Navigate Pause Menu: DOWN (MissionSelect row 1) -> RETURN (enter MissionSelect, MINSK pre-selected) -> RETURN (restart).
    Check(tap_zero_sim(SDL_SCANCODE_DOWN) &&
              tap_zero_sim(SDL_SCANCODE_RETURN) &&
              app.pause_menu_open(),
        "Wave 48 DOWN + RETURN enters Pause MissionSelect cleanly");
    Check(tap_zero_sim(SDL_SCANCODE_RETURN) && !app.pause_menu_open(),
        "Wave 48 second RETURN confirms MINSK restart and closes Pause Menu");

    // Zero post-confirm sim steps and NO manual RefreshEnhancedHudDirect: verify full reset & auto-refreshed HUD!
    const auto restarted_hud_span = Access::EnhancedHudPixels(app);
    Check(Access::NonSandboxMuzzleFlashRemainingSeconds(app) == 0.0F &&
              Access::NonSandboxHitMarkerRemainingSeconds(app) == 0.0F &&
              Access::NonSandboxReloadAnimRemainingSeconds(app) == 0.0F &&
              Access::NonSandboxActiveTracerCount(app) == 0U &&
              Access::NonSandboxRecoilState(app).pitch_radians == 0.0F &&
              !Access::HasCaptionStripTexture(app) &&
              Access::CaptionStripLastLine(app).empty(),
        "Wave 48 Pause MissionSelect restart immediately clears all 5 transient VFX timers and stale caption");
    Check(!restarted_hud_span.empty() &&
              restarted_hud_span.size() == baseline_hud_px.size() &&
              std::equal(restarted_hud_span.begin(), restarted_hud_span.end(),
                  baseline_hud_px.begin(), baseline_hud_px.end()),
        "Wave 48 Pause MissionSelect restart auto-refreshes CustomIpca HUD to clean baseline byte-for-byte without manual refresh");

    // Step 1 frame on restarted mission: stale HOSTILE ALERTED never re-surfaces, hit marker stays 0, 3D draws live.
    Check(step_one() &&
              Access::CaptionStripLastLine(app).find("HOSTILE ALERTED") == std::string::npos &&
              Access::NonSandboxHitMarkerRemainingSeconds(app) == 0.0F &&
              !Access::ActiveMeshDrawList(app).commands().empty(),
        "Wave 48 restarted mission frame 1 stays free of stale HOSTILE ALERTED / hit marker with live 3D draws");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 48 interactive Pause MissionSelect test tears down with 0 caption or GPU mesh leaks");
}

void TestWave49PauseReturnToTitleClearsHudAndCaptionsParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave49_return_title_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 49 copies isolated wave30_full_parity_root fixture cleanly");
        if (copy_ec)
            return;
    }

    omega::runtime::RuntimeSettings w49_settings = settings;
    w49_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w49_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w49_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(), "Wave 49 MINSK content + config start cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w49_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt);
    Check(created.has_value(), "Wave 49 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 49 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w49_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap_zero_sim = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
        return app.Run(1).has_value();
    };

    // Fire against AGENT_A at (0, 12, 0) so muzzle flash, hit marker, and alert caption are live.
    Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
              PushKey(SDL_SCANCODE_F, false),
        "Wave 49 fires against AGENT_A to seed live VFX and caption");
    Check(Access::NonSandboxMuzzleFlashRemainingSeconds(app) > 0.0F &&
              Access::NonSandboxHitMarkerRemainingSeconds(app) > 0.0F &&
              Access::HasCaptionStripTexture(app) &&
              !Access::CaptionStripLastLine(app).empty(),
        "Wave 49 muzzle flash, hit marker, and active caption are live prior to Pause");

    // Open Pause (P), wrap UP x2 (0 -> 7 Quit -> 6 ReturnToTitle), confirm with RETURN.
    Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open(),
        "Wave 49 P opens PcPauseMenu cleanly");
    Check(tap_zero_sim(SDL_SCANCODE_UP) &&
              tap_zero_sim(SDL_SCANCODE_UP) &&
              tap_zero_sim(SDL_SCANCODE_RETURN),
        "Wave 49 UP x2 + RETURN selects ReturnToTitle cleanly");

    Check(!app.pause_menu_open() &&
              Access::CurrentFrontEndMode(app) == omega::app::FrontEndMode::Title &&
              !app.enhanced_hud_active() &&
              Access::EnhancedHudPixels(app).empty() &&
              !Access::HasCaptionStripTexture(app) &&
              Access::CaptionStripLastLine(app).empty() &&
              Access::NonSandboxMuzzleFlashRemainingSeconds(app) == 0.0F &&
              Access::NonSandboxHitMarkerRemainingSeconds(app) == 0.0F,
        "Wave 49 ReturnToTitle switches to Title and clears Enhanced HUD, caption strip, subtitle queue, muzzle flash, and hit marker");

    // Step 1 Title frame: confirm stale HOSTILE ALERTED never re-surfaces and Enhanced HUD stays off.
    Check(app.Run(1).has_value() &&
              Access::CaptionStripLastLine(app).find("HOSTILE ALERTED") == std::string::npos &&
              !app.enhanced_hud_active(),
        "Wave 49 Title frame 1 stays free of stale HOSTILE ALERTED caption and Enhanced HUD");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 49 ReturnToTitle parity test tears down with 0 caption or GPU mesh leaks");
}

void TestWave50DebriefExitAndPauseSubmenuCleanupParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave50_exit_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        // Remove ITALY so MINSK is the sole mounted level (available_level_codes.size() == 1U).
        std::error_code rm_ec;
        std::filesystem::remove_all(root / "GAMEDATA" / "ITALY", rm_ec);
        Check(!copy_ec && !rm_ec,
            "Wave 50 creates isolated single-level MINSK fixture cleanly");
        if (copy_ec || rm_ec)
            return;
    }

    omega::runtime::RuntimeSettings w50_settings = settings;
    w50_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w50_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w50_settings.accessibility.audio_cue_captions = true;

    const auto make_app = [&]() -> std::optional<omega::app::OmegaApp> {
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        if (!started || !cfg)
            return std::nullopt;
        auto created = Access::CreateNonSandbox(
            std::move(*cfg), w50_settings, std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, std::nullopt);
        if (!created)
            return std::nullopt;
        return std::move(*created);
    };

    // Part A: Single-level Debrief ENTER exit clears HUD, captions, and transient VFX timers.
    {
        auto opt_app = make_app();
        Check(opt_app.has_value(), "Wave 50 Part A app creates cleanly");
        if (opt_app)
        {
            auto app = std::move(*opt_app);
            Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
                "Wave 50 Part A enters DiagnosticPlay cleanly");

            const ScopedWindowFocusLossDisabled focus_guard;
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
            const auto step_one = [&]() {
                Access::SetNextRunElapsedOverride(app, w50_settings.frame.simulation_step);
                return app.Run(1).has_value();
            };
            const auto tap_zero_sim = [&](const SDL_Scancode code) {
                if (!PushKey(code, true) || !PushKey(code, false))
                    return false;
                Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
                return app.Run(1).has_value();
            };

            Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F, false),
                "Wave 50 Part A fires at AGENT_A to seed live VFX and caption");
            Check(Access::NonSandboxMuzzleFlashRemainingSeconds(app) > 0.0F &&
                      Access::NonSandboxHitMarkerRemainingSeconds(app) > 0.0F &&
                      Access::HasCaptionStripTexture(app) &&
                      !Access::CaptionStripLastLine(app).empty(),
                "Wave 50 Part A muzzle flash, hit marker, and active caption are live prior to Debrief");

            Access::TriggerNonSandboxDebrief(app);
            Check(Access::RefreshDebriefDirect(app) &&
                      app.non_sandbox_debrief_open() &&
                      app.pc_debrief_panel_active(),
                "Wave 50 Part A Debrief opens cleanly");

            Check(tap_zero_sim(SDL_SCANCODE_RETURN),
                "Wave 50 Part A RETURN exits single-level Debrief cleanly");
            Check(!app.non_sandbox_debrief_open() &&
                      !app.pc_debrief_panel_active() &&
                      Access::CurrentFrontEndMode(app) != omega::app::FrontEndMode::DiagnosticPlay &&
                      !app.enhanced_hud_active() &&
                      Access::EnhancedHudPixels(app).empty() &&
                      !Access::HasCaptionStripTexture(app) &&
                      Access::CaptionStripLastLine(app).empty() &&
                      Access::NonSandboxMuzzleFlashRemainingSeconds(app) == 0.0F &&
                      Access::NonSandboxHitMarkerRemainingSeconds(app) == 0.0F,
                "Wave 50 Part A single-level Debrief ENTER exit clears HUD, captions, and transient VFX timers");

            Access::ReleaseDiagnosticScene(app);
            Check(!Access::HasCaptionStripTexture(app) &&
                      Access::HostMeshSnapshot(app).resident_slots == 0U,
                "Wave 50 Part A tears down with 0 caption or GPU mesh leaks");
        }
    }

    // Part B: Live Pause -> SaveLoad transition (zero redundant HUD) + ESC exit from Debrief.
    {
        auto opt_app = make_app();
        Check(opt_app.has_value(), "Wave 50 Part B app creates cleanly");
        if (opt_app)
        {
            auto app = std::move(*opt_app);
            Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
                "Wave 50 Part B enters DiagnosticPlay cleanly");

            const ScopedWindowFocusLossDisabled focus_guard;
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
            const auto step_one = [&]() {
                Access::SetNextRunElapsedOverride(app, w50_settings.frame.simulation_step);
                return app.Run(1).has_value();
            };
            const auto tap_zero_sim = [&](const SDL_Scancode code) {
                if (!PushKey(code, true) || !PushKey(code, false))
                    return false;
                Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
                return app.Run(1).has_value();
            };

            Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
                      PushKey(SDL_SCANCODE_F, false),
                "Wave 50 Part B fires at AGENT_A to seed live VFX and caption");
            Check(Access::NonSandboxMuzzleFlashRemainingSeconds(app) > 0.0F &&
                      Access::NonSandboxHitMarkerRemainingSeconds(app) > 0.0F &&
                      Access::HasCaptionStripTexture(app),
                "Wave 50 Part B VFX and caption are live before opening Pause");

            // Pause (P) -> DOWN x2 (SaveLoad row 2) -> RETURN transitions cleanly with Enhanced HUD off.
            Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open() &&
                      tap_zero_sim(SDL_SCANCODE_DOWN) &&
                      tap_zero_sim(SDL_SCANCODE_DOWN) &&
                      tap_zero_sim(SDL_SCANCODE_RETURN),
                "Wave 50 Part B navigates Pause -> SaveLoad via DOWN x2 + RETURN");
            Check(!app.pause_menu_open() &&
                      app.save_slots_panel_open() &&
                      !app.enhanced_hud_active(),
                "Wave 50 Part B Pause -> SaveLoad keeps Enhanced HUD inactive without throwaway upload");

            Check(tap_zero_sim(SDL_SCANCODE_F8) && !app.save_slots_panel_open(),
                "Wave 50 Part B F8 closes SaveSlots panel cleanly");

            // Open Debrief while VFX/caption are still live, then press ESC to exit DiagnosticPlay.
            Access::TriggerNonSandboxDebrief(app);
            Check(Access::RefreshDebriefDirect(app) && app.non_sandbox_debrief_open(),
                "Wave 50 Part B opens Debrief cleanly");
            Check(tap_zero_sim(SDL_SCANCODE_ESCAPE),
                "Wave 50 Part B ESC exits DiagnosticPlay from Debrief cleanly");
            Check(Access::CurrentFrontEndMode(app) != omega::app::FrontEndMode::DiagnosticPlay &&
                      !app.non_sandbox_debrief_open() &&
                      !app.pc_debrief_panel_active() &&
                      !app.enhanced_hud_active() &&
                      !Access::HasCaptionStripTexture(app) &&
                      Access::CaptionStripLastLine(app).empty() &&
                      Access::NonSandboxMuzzleFlashRemainingSeconds(app) == 0.0F &&
                      Access::NonSandboxHitMarkerRemainingSeconds(app) == 0.0F,
                "Wave 50 Part B ESC exit from Debrief clears HUD, captions, and transient VFX timers");

            Access::ReleaseDiagnosticScene(app);
            Check(!Access::HasCaptionStripTexture(app) &&
                      Access::HostMeshSnapshot(app).resident_slots == 0U,
                "Wave 50 Part B tears down with 0 caption or GPU mesh leaks");
        }
    }
}

void TestWave51CoopNpcDamageObjectiveSyncAndSquadHudParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // Part 1: Full non-sandbox OOCOOP01 drain/sync, .GUN reload duration curves,
    //         Enhanced HUD squad strip & Pause Dossier telemetry, and 640x448 PNG export.
    {
        const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
        const std::filesystem::path root = work_dir / "wave51_coop_root";
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 51 copies isolated wave30_full_parity_root fixture cleanly");
        if (!copy_ec)
        {
            omega::runtime::RuntimeSettings w51_settings = settings;
            w51_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
            w51_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
            w51_settings.accessibility.audio_cue_captions = true;

            omega::runtime::LaunchOptions opts{};
            opts.data_root = root;
            opts.level_code = "MINSK";
            auto started = omega::runtime::StartContent(opts);
            auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
            Check(started.has_value() && cfg.has_value(),
                "Wave 51 MINSK content + config start cleanly");
            if (started && cfg)
            {
                auto created = Access::CreateNonSandbox(
                    std::move(*cfg), w51_settings, std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    {}, std::nullopt, std::nullopt);
                Check(created.has_value(), "Wave 51 non-sandbox host app creates cleanly");
                if (created)
                {
                    auto app = std::move(*created);
                    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                              .has_value(),
                        "Wave 51 enters DiagnosticPlay cleanly");

                    const ScopedWindowFocusLossDisabled focus_guard;
                    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                    const auto step_one = [&]() {
                        Access::SetNextRunElapsedOverride(app, w51_settings.frame.simulation_step);
                        return app.Run(1).has_value();
                    };
                    const auto tap_zero_sim = [&](const SDL_Scancode code) {
                        if (!PushKey(code, true) || !PushKey(code, false))
                            return false;
                        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
                        return app.Run(1).has_value();
                    };

                    // Keep player clear of infiltrate zone so bit 0 starts incomplete.
                    Access::SetNonSandboxPlayerPosition(
                        app, omega::asset::Float3IR{.x = 0.0F, .y = -8.0F, .z = 0.0F});
                    Check(step_one(), "Wave 51 baseline step succeeds");

                    // 1. Verify .GUN reload_duration_seconds drives NonSandboxReloadAnimRemainingSeconds.
                    const float gun_reload_primary =
                        Access::NonSandboxSlotWeaponReloadDuration(app, 0U);
                    const float gun_reload_sidearm =
                        Access::NonSandboxSlotWeaponReloadDuration(app, 1U);
                    Check(gun_reload_primary >= 0.90F && gun_reload_primary <= 2.40F &&
                              gun_reload_sidearm >= 0.90F && gun_reload_sidearm <= 2.40F &&
                              gun_reload_sidearm < gun_reload_primary,
                        "Wave 51 .GUN reload_duration_seconds populates bounded Carbine & Sidearm curves");

                    Check(PushKey(SDL_SCANCODE_F, true) && step_one() &&
                              PushKey(SDL_SCANCODE_F, false) && step_one() &&
                              PushKey(SDL_SCANCODE_R, true) && step_one() &&
                              PushKey(SDL_SCANCODE_R, false),
                        "Wave 51 fires and reloads Primary to verify .GUN reload curve");
                    const float active_reload_primary =
                        Access::NonSandboxReloadAnimRemainingSeconds(app);
                    Check(active_reload_primary >= 0.90F && active_reload_primary <= 2.40F &&
                              std::fabs(active_reload_primary - gun_reload_primary) < 0.10F,
                        "Wave 51 Primary reload timer matches .GUN reload_duration_seconds");

                    Check(PushKey(SDL_SCANCODE_2, true) && step_one() &&
                              PushKey(SDL_SCANCODE_2, false) &&
                              PushKey(SDL_SCANCODE_F, true) && step_one() &&
                              PushKey(SDL_SCANCODE_F, false) && step_one() &&
                              PushKey(SDL_SCANCODE_R, true) && step_one() &&
                              PushKey(SDL_SCANCODE_R, false),
                        "Wave 51 switches to Sidearm, fires, and reloads");
                    const float active_reload_sidearm =
                        Access::NonSandboxReloadAnimRemainingSeconds(app);
                    Check(active_reload_sidearm >= 0.90F && active_reload_sidearm <= 2.40F &&
                              std::fabs(active_reload_sidearm - gun_reload_sidearm) < 0.10F &&
                              active_reload_sidearm < active_reload_primary,
                        "Wave 51 Sidearm reload timer matches .GUN curve (< Primary)");

                    // Capture 0-peer HUD & Pause Dossier baselines.
                    Access::RefreshEnhancedHudDirect(app);
                    const auto hud_no_peer_span = Access::EnhancedHudPixels(app);
                    const std::vector<std::uint8_t> hud_no_peer(
                        hud_no_peer_span.begin(), hud_no_peer_span.end());
                    Check(hud_no_peer.size() == 640U * 448U * 4U,
                        "Wave 51 0-peer EnhancedHudPixels has 640x448 RGBA8 layout");

                    Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open(),
                        "Wave 51 opens Pause Menu for 0-peer Dossier baseline");
                    const auto pause_no_peer_span = Access::PcPauseMenuPixels(app);
                    const std::vector<std::uint8_t> pause_no_peer(
                        pause_no_peer_span.begin(), pause_no_peer_span.end());
                    Check(!pause_no_peer.empty() &&
                              tap_zero_sim(SDL_SCANCODE_P) && !app.pause_menu_open(),
                        "Wave 51 captures 0-peer Pause Dossier baseline and closes Pause");

                    // 2. Start loopback UDP host (app) + client (ext_client).
                    auto app_host = std::make_unique<omega::multiplayer_net::MpSessionRunner>();
                    const omega::multiplayer_net::MpSessionRunnerHostConfig host_cfg{
                        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
                        .session_id = 5101U,
                        .lobby_name = "W51COOP",
                        .host_player_name = "AlphaHost",
                        .match_seed = 51U,
                        .tick_rate_hz = 60U,
                        .auto_start_when_ready = true,
                        .min_players_to_auto_start = 2U,
                    };
                    Check(app_host->StartHost(host_cfg, 0U).has_value() &&
                              app_host->SetReady(true, app_host->current_time_ms()).has_value(),
                        "Wave 51 loopback host runner starts cleanly");
                    const std::uint16_t host_port = app_host->bound_endpoint().port;

                    omega::multiplayer_net::MpSessionRunner ext_client;
                    const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
                        .host_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(host_port),
                        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
                        .player_name = "BravoClient",
                        .client_nonce = 5177U,
                        .auto_ready = true,
                        .interpolation_delay_ms = 0U,
                    };
                    Check(ext_client.StartClient(client_cfg, 0U).has_value(),
                        "Wave 51 loopback client runner starts cleanly");

                    bool in_match = false;
                    for (int i = 0; i < 80 && !in_match; ++i)
                    {
                        static_cast<void>(app_host->Step(0.02, {}));
                        static_cast<void>(ext_client.Step(0.02, {}));
                        if (app_host->ViewModel().state ==
                                omega::multiplayer::MpSessionState::InMatch &&
                            ext_client.ViewModel().state ==
                                omega::multiplayer::MpSessionState::InMatch)
                        {
                            in_match = true;
                        }
                    }
                    Check(in_match &&
                              Access::AttachNonSandboxMpSessionForTest(
                                  app, std::move(app_host), true),
                        "Wave 51 loopback host attaches to OmegaApp in InMatch state");

                    std::uint32_t client_tick = 10U;
                    std::uint32_t ev_seq = 0U;
                    float client_hp = 82.0F;
                    std::uint8_t client_flags = static_cast<std::uint8_t>(
                        omega::multiplayer::kSandboxPoseFlagMoving |
                        omega::multiplayer::kSandboxPoseFlagFiring);

                    const auto make_client_pose = [&]() {
                        return omega::multiplayer::SandboxActorPoseFrame{
                            .peer_slot = 1U,
                            .tick = ++client_tick,
                            .pos = {4.0F, 6.0F, 0.0F},
                            .yaw_radians = 0.25F,
                            .anim_phase = 0.20F,
                            .hp = client_hp,
                            .flags = client_flags,
                            .objective_mask = 0U,
                        };
                    };

                    for (int i = 0; i < 16; ++i)
                    {
                        static_cast<void>(ext_client.Step(0.02, make_client_pose()));
                        Check(step_one(), "Wave 51 healthy peer pose delivery step succeeds");
                    }

                    // 3. Verify HUD changes with healthy connected peer + export validated 640x448 PNG.
                    Access::RefreshEnhancedHudDirect(app);
                    const auto hud_healthy_span = Access::EnhancedHudPixels(app);
                    const std::vector<std::uint8_t> hud_healthy(
                        hud_healthy_span.begin(), hud_healthy_span.end());
                    Check(hud_healthy.size() == 640U * 448U * 4U &&
                              hud_healthy != hud_no_peer,
                        "Wave 51 EnhancedHudPixels updates cleanly when co-op squadmate connects");

                    const auto png_bytes = omega::asset::ExportRgba8ToPng(
                        640U, 448U, std::span<const std::uint8_t>{hud_healthy});
                    Check(png_bytes.has_value() &&
                              omega::asset::ValidatePngContainer(*png_bytes).has_value(),
                        "Wave 51 640x448 Co-Op Squad HUD exports and validates cleanly as PNG");
                    if (png_bytes.has_value())
                    {
                        std::string out_env_val;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
                        if (const char* const out_env =
                                std::getenv("OPENOMEGA_TEST_W51_HUD_PNG");
                            out_env != nullptr && *out_env != '\0')
                        {
                            out_env_val = out_env;
                        }
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
                        if (!out_env_val.empty())
                        {
                            const std::filesystem::path out_path(out_env_val);
                            std::error_code dir_ec;
                            if (out_path.has_parent_path())
                                std::filesystem::create_directories(out_path.parent_path(), dir_ec);
                            Check(WriteFileBytes(out_path, *png_bytes),
                                "Wave 51 writes optional OPENOMEGA_TEST_W51_HUD_PNG capture cleanly");
                        }
                    }

                    // 4. Verify Pause Dossier renders distinct squad HP pixels when peer connected.
                    Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open(),
                        "Wave 51 opens Pause Menu with live co-op peer");
                    const auto pause_with_peer_span = Access::PcPauseMenuPixels(app);
                    const std::vector<std::uint8_t> pause_with_peer(
                        pause_with_peer_span.begin(), pause_with_peer_span.end());
                    Check(pause_with_peer.size() == pause_no_peer.size() &&
                              pause_with_peer != pause_no_peer &&
                              tap_zero_sim(SDL_SCANCODE_P) && !app.pause_menu_open(),
                        "Wave 51 Pause Dossier renders distinct squad telemetry when peer is connected");

                    // 5. Client drops HP / enters Neutralized (DOWN) -> HUD pixels update again.
                    client_hp = 0.0F;
                    client_flags = omega::multiplayer::kSandboxPoseFlagNeutralized;
                    for (int i = 0; i < 16; ++i)
                    {
                        static_cast<void>(ext_client.Step(0.02, make_client_pose()));
                        Check(step_one(), "Wave 51 downed peer pose delivery step succeeds");
                    }
                    Access::RefreshEnhancedHudDirect(app);
                    const auto hud_downed_span = Access::EnhancedHudPixels(app);
                    const std::vector<std::uint8_t> hud_downed(
                        hud_downed_span.begin(), hud_downed_span.end());
                    Check(hud_downed.size() == hud_healthy.size() &&
                              hud_downed != hud_healthy,
                        "Wave 51 EnhancedHudPixels updates cleanly when peer enters DOWN state");

                    // 6. Client sends OOCOOP01 NpcDamaged (Neutralized) -> host applies damage & caption.
                    // Expire earlier spawn-in STAGE 2/3 Objective (3U) caption so Alert (2U) surfaces cleanly.
                    Access::AdvanceSubtitlesAndRefresh(app, 3500U);
                    const std::size_t live_npcs_before = Access::NonSandboxLiveNpcCount(app);
                    const std::uint64_t hits_before = Access::NonSandboxMpRemoteNpcHitsApplied(app);
                    Check(live_npcs_before >= 1U, "Wave 51 host has live NPC prior to remote hit");
                    const omega::multiplayer::CoopGameplayEvent npc_kill_ev{
                        .peer_slot = 1U,
                        .event_seq = ++ev_seq,
                        .tick = client_tick + 1U,
                        .kind = omega::multiplayer::CoopEventKind::NpcDamaged,
                        .flags = omega::multiplayer::kCoopEventFlagNeutralized,
                        .weapon_item_id = 1U,
                        .target_index = 0U,
                        .mask = 0U,
                        .vec_a = {0.0F, 0.0F, 0.0F},
                        .vec_b = {0.0F, 0.0F, 0.0F},
                        .scalar_a = 120.0F,
                        .scalar_b = 0.0F,
                    };
                    Check(ext_client.QueueLocalCoopEvent(npc_kill_ev).has_value(),
                        "Wave 51 client queues OOCOOP01 NpcDamaged (Neutralized) cleanly");
                    for (int i = 0;
                         i < 24 && Access::NonSandboxMpRemoteNpcHitsApplied(app) == hits_before;
                         ++i)
                    {
                        static_cast<void>(ext_client.Step(0.02, make_client_pose()));
                        Check(step_one(), "Wave 51 NpcDamaged delivery step succeeds");
                    }
                    Check(Access::NonSandboxMpRemoteNpcHitsApplied(app) >= hits_before + 1ULL &&
                              Access::NonSandboxLiveNpcCount(app) + 1U == live_npcs_before &&
                              Access::CaptionStripLastLine(app).find("HOSTILE DOWN") !=
                                  std::string_view::npos,
                        "Wave 51 OOCOOP01 NpcDamaged neutralizes host NPC and emits HOSTILE DOWN caption");

                    // 7. Client sends OOCOOP01 ObjectiveCompleted -> host syncs shared objective mask.
                    // Move player outside extract_point {0, 10, 0} radius (18m) so StepWorld does
                    // not self-complete extract_node before SyncSharedObjectiveMask receives 0x4U.
                    Access::SetNonSandboxPlayerPosition(
                        app, omega::asset::Float3IR{.x = 0.0F, .y = -24.0F, .z = 0.0F});
                    const std::size_t obj_before = Access::NonSandboxCompletedObjectiveCount(app);
                    const std::uint64_t syncs_before = Access::NonSandboxMpCoopObjectiveSyncs(app);
                    const omega::multiplayer::CoopGameplayEvent obj_ev{
                        .peer_slot = 1U,
                        .event_seq = ++ev_seq,
                        .tick = client_tick + 1U,
                        .kind = omega::multiplayer::CoopEventKind::ObjectiveCompleted,
                        .flags = 0U,
                        .weapon_item_id = 0U,
                        .target_index = 1U,
                        .mask = 0x4U,
                        .vec_a = {0.0F, 0.0F, 0.0F},
                        .vec_b = {0.0F, 0.0F, 0.0F},
                        .scalar_a = 0.0F,
                        .scalar_b = 0.0F,
                    };
                    Check(ext_client.QueueLocalCoopEvent(obj_ev).has_value(),
                        "Wave 51 client queues OOCOOP01 ObjectiveCompleted cleanly");
                    for (int i = 0;
                         i < 24 && Access::NonSandboxMpCoopObjectiveSyncs(app) == syncs_before;
                         ++i)
                    {
                        static_cast<void>(ext_client.Step(0.02, make_client_pose()));
                        Check(step_one(), "Wave 51 ObjectiveCompleted delivery step succeeds");
                    }
                    Check(Access::NonSandboxMpCoopObjectiveSyncs(app) >= syncs_before + 1ULL &&
                              Access::NonSandboxCompletedObjectiveCount(app) > obj_before &&
                              Access::CaptionStripLastLine(app).find("OBJECTIVE SYNCED") !=
                                  std::string_view::npos,
                        "Wave 51 OOCOOP01 ObjectiveCompleted advances host mission graph and emits OBJECTIVE SYNCED caption");

                    ext_client.Stop(ext_client.current_time_ms());
                    Access::ReleaseDiagnosticScene(app);
                    Check(!Access::HasCaptionStripTexture(app) &&
                              Access::HostMeshSnapshot(app).resident_slots == 0U,
                        "Wave 51 Part 1 tears down with 0 caption or GPU mesh leaks");
                }
            }
        }
    }

    // Part 2: Remote peer .SKA pose evaluation on multi-clip YEMEN1 (Moving -> Neutralized) + 0 leaks.
    {
        const std::filesystem::path src_root = work_dir / "wave32_full_tracks_abcd_root";
        const std::filesystem::path root = work_dir / "wave51_ska_peer_root";
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 51 Part 2 copies isolated wave32_full_tracks_abcd_root cleanly");
        if (!copy_ec)
        {
            omega::runtime::RuntimeSettings w51_ska_settings = settings;
            w51_ska_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
            omega::runtime::LaunchOptions opts{};
            opts.data_root = root;
            opts.level_code = "YEMEN1";
            auto started = omega::runtime::StartContent(opts);
            auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
            Check(started.has_value() && cfg.has_value(),
                "Wave 51 Part 2 YEMEN1 startup and config parse succeed");
            if (started && cfg)
            {
                auto created = Access::CreateNonSandbox(
                    std::move(*cfg), w51_ska_settings, std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    {}, std::nullopt, std::nullopt);
                Check(created.has_value(), "Wave 51 Part 2 YEMEN1 app creates cleanly");
                if (created)
                {
                    auto app = std::move(*created);
                    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                              .has_value(),
                        "Wave 51 Part 2 enters DiagnosticPlay cleanly");
                    const auto step_one = [&]() {
                        Access::SetNextRunElapsedOverride(
                            app, w51_ska_settings.frame.simulation_step);
                        return app.Run(1).has_value();
                    };

                    auto app_host = std::make_unique<omega::multiplayer_net::MpSessionRunner>();
                    const omega::multiplayer_net::MpSessionRunnerHostConfig host_cfg{
                        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
                        .session_id = 5102U,
                        .lobby_name = "W51SKA",
                        .host_player_name = "AlphaHost",
                        .match_seed = 52U,
                        .tick_rate_hz = 60U,
                        .auto_start_when_ready = true,
                        .min_players_to_auto_start = 2U,
                    };
                    Check(app_host->StartHost(host_cfg, 0U).has_value() &&
                              app_host->SetReady(true, app_host->current_time_ms()).has_value(),
                        "Wave 51 Part 2 host runner starts cleanly");
                    const std::uint16_t host_port = app_host->bound_endpoint().port;

                    omega::multiplayer_net::MpSessionRunner ext_client;
                    const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
                        .host_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(host_port),
                        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
                        .player_name = "BravoPeer",
                        .client_nonce = 5188U,
                        .auto_ready = true,
                        .interpolation_delay_ms = 0U,
                    };
                    Check(ext_client.StartClient(client_cfg, 0U).has_value(),
                        "Wave 51 Part 2 client runner starts cleanly");
                    bool in_match = false;
                    for (int i = 0; i < 80 && !in_match; ++i)
                    {
                        static_cast<void>(app_host->Step(0.02, {}));
                        static_cast<void>(ext_client.Step(0.02, {}));
                        if (app_host->ViewModel().state ==
                                omega::multiplayer::MpSessionState::InMatch &&
                            ext_client.ViewModel().state ==
                                omega::multiplayer::MpSessionState::InMatch)
                        {
                            in_match = true;
                        }
                    }
                    Check(in_match &&
                              Access::AttachNonSandboxMpSessionForTest(
                                  app, std::move(app_host), true),
                        "Wave 51 Part 2 attaches InMatch host runner cleanly");

                    std::uint32_t c_tick = 1U;
                    for (int i = 0; i < 16; ++i)
                    {
                        const omega::multiplayer::SandboxActorPoseFrame pose{
                            .peer_slot = 1U,
                            .tick = ++c_tick,
                            .pos = {4.0F, 8.0F, 0.0F},
                            .yaw_radians = 0.0F,
                            .anim_phase = 0.15F,
                            .hp = 100.0F,
                            .flags = omega::multiplayer::kSandboxPoseFlagMoving,
                            .objective_mask = 0U,
                        };
                        static_cast<void>(ext_client.Step(0.02, pose));
                        Check(step_one(), "Wave 51 Part 2 Moving peer pose step succeeds");
                    }
                    const bool peer_gpu_valid_moving =
                        Access::NonSandboxRemotePeerPoseGpuValid(app, 0U);
                    const std::size_t clip_moving =
                        Access::NonSandboxRemotePeerActiveClipIndex(app, 0U);

                    for (int i = 0; i < 16; ++i)
                    {
                        const omega::multiplayer::SandboxActorPoseFrame pose{
                            .peer_slot = 1U,
                            .tick = ++c_tick,
                            .pos = {4.0F, 8.0F, 0.0F},
                            .yaw_radians = 0.0F,
                            .anim_phase = 0.15F,
                            .hp = 0.0F,
                            .flags = omega::multiplayer::kSandboxPoseFlagNeutralized,
                            .objective_mask = 0U,
                        };
                        static_cast<void>(ext_client.Step(0.02, pose));
                        Check(step_one(), "Wave 51 Part 2 Neutralized peer pose step succeeds");
                    }
                    const bool peer_gpu_valid_downed =
                        Access::NonSandboxRemotePeerPoseGpuValid(app, 0U);
                    const std::size_t clip_downed =
                        Access::NonSandboxRemotePeerActiveClipIndex(app, 0U);
                    Check(peer_gpu_valid_moving && peer_gpu_valid_downed &&
                              clip_moving != clip_downed,
                        "Wave 51 Part 2 remote peer .SKA GPU slot activates and switches clip Moving -> Neutralized");

                    ext_client.Stop(ext_client.current_time_ms());
                    Access::ReleaseDiagnosticScene(app);
                    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
                        "Wave 51 Part 2 releases remote peer .SKA GPU pose slots with 0 leaks");
                }
            }
        }
    }
}

void TestWave52NonSandboxThrowablesCoopTossAndMovieSubtitlesParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave52_throwables_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        std::error_code dir_ec;
        std::filesystem::create_directories(root / "ZMEDIA", dir_ec);
        const std::string movie_sub_text =
            "# synthetic wave 52 movie subtitle fixture\n"
            "0:01:00 0:03:50 [OP_CTRL]\n"
            "Signal lock confirmed.\n";
        std::vector<std::byte> sub_bytes;
        sub_bytes.reserve(movie_sub_text.size());
        for (const char ch : movie_sub_text)
            sub_bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
        const std::vector<HogMember> zmovie_members{
            {.name = "INTRO_W52.PSS", .payload = {std::byte{0x00}, std::byte{0x01}}},
            {.name = "INTRO_W52.SUB", .payload = sub_bytes},
        };
        const bool wrote_zmovies =
            WriteFileBytes(root / "ZMEDIA" / "ZMOVIES.HOG", MakeHog(zmovie_members));
        Check(!copy_ec && !dir_ec && wrote_zmovies,
            "Wave 52 isolated MINSK + ZMOVIES.HOG subtitle fixture writes cleanly");
        if (copy_ec || dir_ec || !wrote_zmovies)
            return;
    }

    omega::runtime::RuntimeSettings w52_settings = settings;
    w52_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w52_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w52_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(),
        "Wave 52 MINSK content + config start cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w52_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt);
    Check(created.has_value(), "Wave 52 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 52 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w52_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };
    const auto tap_zero_sim = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
        return app.Run(1).has_value();
    };

    // Position player at (0, -9, kMissionPlayerColliderRadius) above F000.COL z=0 floor facing +Y
    // (19m > 18m clear of extract_point at (0, 10, 0), and landing zone ~+11.6m lands right beside AGENT_A).
    Access::SetNonSandboxPlayerPosition(
        app, omega::asset::Float3IR{.x = 0.0F, .y = -9.0F, .z = omega::app::kMissionPlayerColliderRadius});
    Check(Access::SetNonSandboxAimForward(app, {0.0F, 1.0F, 0.0F}) && step_one(),
        "Wave 52 positions player facing AGENT_A cleanly");

    // Capture baseline checkpoint (F6) and expire spawn-in Objective / checkpoint captions.
    Check(tap_zero_sim(SDL_SCANCODE_F6), "Wave 52 F6 captures baseline checkpoint cleanly");
    Access::AdvanceSubtitlesAndRefresh(app, 3500U);

    // 1. Live G throw key spawns active throwable, emits GRENADE OUT caption, and draws 3D projectile.
    Check(PushKey(SDL_SCANCODE_G, true) && step_one() && PushKey(SDL_SCANCODE_G, false),
        "Wave 52 G throw key spawns non-sandbox arcing throwable");
    const auto proj_mesh = Access::NonSandboxPickupMeshHandle(app);
    bool saw_amber_throwable_draw = false;
    for (const auto& cmd : Access::ActiveMeshDrawList(app).commands())
    {
        if (proj_mesh.valid() && cmd.mesh == proj_mesh &&
            cmd.color.red == 255U && cmd.color.green == 196U && cmd.color.blue == 64U)
        {
            saw_amber_throwable_draw = true;
            break;
        }
    }
    Check(Access::NonSandboxActiveThrowableCount(app) == 1U &&
              Access::NonSandboxThrowablesSpawned(app) == 1U &&
              Access::CaptionStripLastLine(app).find("GRENADE OUT") != std::string_view::npos &&
              saw_amber_throwable_draw,
        "Wave 52 G throw spawns active throwable, emits GRENADE OUT caption, and draws 3D projectile");

    // 2. F7 checkpoint restore clears mid-flight throwable immediately.
    Check(tap_zero_sim(SDL_SCANCODE_F7) &&
              Access::NonSandboxActiveThrowableCount(app) == 0U,
        "Wave 52 F7 checkpoint restore clears mid-flight throwable immediately");

    // 3. Loopback UDP ThrowableToss from client spawns remote visual throwable with 0 host NPC damage.
    const std::size_t live_npcs_before = Access::NonSandboxLiveNpcCount(app);
    Check(live_npcs_before >= 1U, "Wave 52 host has live AGENT_A prior to remote ThrowableToss");
    auto app_host = std::make_unique<omega::multiplayer_net::MpSessionRunner>();
    const omega::multiplayer_net::MpSessionRunnerHostConfig host_cfg{
        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
        .session_id = 5201U,
        .lobby_name = "W52TOSS",
        .host_player_name = "AlphaHost",
        .match_seed = 52U,
        .tick_rate_hz = 60U,
        .auto_start_when_ready = true,
        .min_players_to_auto_start = 2U,
    };
    Check(app_host->StartHost(host_cfg, 0U).has_value() &&
              app_host->SetReady(true, app_host->current_time_ms()).has_value(),
        "Wave 52 loopback host starts cleanly");
    const std::uint16_t host_port = app_host->bound_endpoint().port;

    omega::multiplayer_net::MpSessionRunner ext_client;
    const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
        .host_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(host_port),
        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
        .player_name = "BravoClient",
        .client_nonce = 5277U,
        .auto_ready = true,
        .interpolation_delay_ms = 0U,
    };
    Check(ext_client.StartClient(client_cfg, 0U).has_value(),
        "Wave 52 loopback client starts cleanly");
    bool in_match = false;
    for (int i = 0; i < 80 && !in_match; ++i)
    {
        static_cast<void>(app_host->Step(0.02, {}));
        static_cast<void>(ext_client.Step(0.02, {}));
        if (app_host->ViewModel().state == omega::multiplayer::MpSessionState::InMatch &&
            ext_client.ViewModel().state == omega::multiplayer::MpSessionState::InMatch)
        {
            in_match = true;
        }
    }
    Check(in_match && Access::AttachNonSandboxMpSessionForTest(app, std::move(app_host), true),
        "Wave 52 loopback host attaches in InMatch state cleanly");

    std::uint32_t client_tick = 1U;
    const omega::multiplayer::CoopGameplayEvent remote_toss{
        .peer_slot = 1U,
        .event_seq = 1U,
        .tick = 2U,
        .kind = omega::multiplayer::CoopEventKind::ThrowableToss,
        .flags = 0U,
        .weapon_item_id = 0U,
        .target_index = 0U,
        .mask = 0U,
        .vec_a = {0.0F, 11.5F, 1.5F},
        .vec_b = {0.0F, 0.0F, 0.0F},
        .scalar_a = 0.25F,
        .scalar_b = 0.0F,
    };
    Check(ext_client.QueueLocalCoopEvent(remote_toss).has_value(),
        "Wave 52 client queues OOCOOP01 ThrowableToss cleanly");
    bool saw_remote_throwable = false;
    for (int i = 0; i < 24 && !saw_remote_throwable; ++i)
    {
        const omega::multiplayer::SandboxActorPoseFrame peer_pose{
            .peer_slot = 1U,
            .tick = ++client_tick,
            .pos = {4.0F, 6.0F, 0.0F},
            .yaw_radians = 0.0F,
            .anim_phase = 0.10F,
            .hp = 100.0F,
            .flags = omega::multiplayer::kSandboxPoseFlagMoving,
            .objective_mask = 0U,
        };
        static_cast<void>(ext_client.Step(0.02, peer_pose));
        Check(step_one(), "Wave 52 remote ThrowableToss delivery step succeeds");
        if (Access::NonSandboxActiveThrowableCount(app) >= 1U)
            saw_remote_throwable = true;
    }
    for (int i = 0; i < 24; ++i)
        Check(step_one(), "Wave 52 remote visual throwable fuse step succeeds");
    Check(saw_remote_throwable &&
              Access::NonSandboxActiveThrowableCount(app) == 0U &&
              Access::NonSandboxLiveNpcCount(app) == live_npcs_before,
        "Wave 52 remote OOCOOP01 ThrowableToss spawns visual throwable and detonates without damaging host NPCs");

    ext_client.Stop(ext_client.current_time_ms());

    // 4. Local throws advance past 1.25s fuse -> detonate, neutralize AGENT_A, emit DETONATION caption.
    Check(tap_zero_sim(SDL_SCANCODE_F7),
        "Wave 52 restores checkpoint before local splash test so AGENT_A starts at origin");
    Access::SetNonSandboxPlayerPosition(
        app, omega::asset::Float3IR{.x = 0.0F, .y = -9.0F, .z = omega::app::kMissionPlayerColliderRadius});
    Check(Access::SetNonSandboxAimForward(app, {0.0F, 1.0F, 0.0F}),
        "Wave 52 resets player aim toward AGENT_A for splash test");
    Access::AdvanceSubtitlesAndRefresh(app, 3500U);

    const std::uint32_t det_before = Access::NonSandboxThrowableDetonations(app);
    Check(PushKey(SDL_SCANCODE_G, true) && step_one() && PushKey(SDL_SCANCODE_G, false) &&
              step_one() &&
              PushKey(SDL_SCANCODE_G, true) && step_one() && PushKey(SDL_SCANCODE_G, false) &&
              step_one() &&
              PushKey(SDL_SCANCODE_G, true) && step_one() && PushKey(SDL_SCANCODE_G, false),
        "Wave 52 launches three local arcing throwables toward AGENT_A");
    for (int i = 0; i < 96; ++i)
    {
        Check(step_one(), "Wave 52 fuse flight step succeeds");
        if (Access::NonSandboxThrowableDetonations(app) >= det_before + 3U)
            break;
    }
    Check(Access::NonSandboxThrowableDetonations(app) >= det_before + 3U &&
              Access::NonSandboxThrowableSplashHits(app) >= 2U &&
              Access::NonSandboxLiveNpcCount(app) + 1U == live_npcs_before &&
              Access::CaptionStripLastLine(app).find("DETONATION") != std::string_view::npos,
        "Wave 52 local throwables detonate after 1.25s fuse, neutralize AGENT_A via splash, and emit DETONATION caption");

    // 5. Part 2: Movie .SUB paired timed caption parity + stale-alert preemption + clean teardown.
    Access::LoadMovieSubtitlesForStemForTest(app, "INTRO_W52.PSS");
    Check(Access::MovieSubtitleCount(app) == 1U &&
              !Access::HasCaptionStripTexture(app) &&
              Access::CaptionStripLastLine(app).empty(),
        "Wave 52 LoadMovieSubtitlesForStem clears stale DETONATION caption and loads INTRO_W52.SUB from ZMOVIES.HOG");
    Access::AdvanceMovieSubtitlesForTest(app, 1200U);
    Check(Access::HasCaptionStripTexture(app) &&
              Access::CaptionStripLastLine(app).find("Signal lock confirmed.") !=
                  std::string_view::npos &&
              Access::CaptionStripLastLine(app).find("[[") == std::string_view::npos,
        "Wave 52 AdvanceMovieSubtitles surfaces paired .SUB cue cleanly without double brackets");
    Access::ClearMovieSubtitlesForTest(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::CaptionStripLastLine(app).empty() &&
              Access::MovieSubtitleCount(app) == 0U,
        "Wave 52 ClearMovieSubtitles releases caption strip and clears movie cues cleanly");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 52 tears down with 0 caption or GPU mesh leaks");
}

void TestWave53SpatialSndOcclusionSubBracketsAndDiscUiParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave53_parity_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 53 copies isolated wave30_full_parity_root fixture cleanly");
        if (copy_ec)
            return;
    }

    // 1. Real BVH-wall-occluded & stereo-panned .SND emitters + live .SUB bracket trimming +
    //    PcControlsPanel VanillaDisc Pages 0/1/2/3 (OptionsMenu + OptionsAdvanced fallback) + 0 leaks.
    {
        omega::runtime::RuntimeSettings w53_settings = settings;
        w53_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        w53_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        w53_settings.accessibility.audio_cue_captions = true;

        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(),
            "Wave 53 MINSK content + config start cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateNonSandbox(
                std::move(*cfg), w53_settings, std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                {}, std::nullopt, std::nullopt);
            Check(created.has_value(), "Wave 53 non-sandbox app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                          .has_value(),
                    "Wave 53 enters DiagnosticPlay cleanly");

                const ScopedWindowFocusLossDisabled focus_guard;
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                const auto step_one = [&]() {
                    Access::SetNextRunElapsedOverride(app, w53_settings.frame.simulation_step);
                    return app.Run(1).has_value();
                };

                // Verify real collision BVH triangles (F000.COL walkable floor at z = 0) are mounted.
                Check(Access::NonSandboxCollisionBvhTriangleCount(app) > 0U,
                    "Wave 53 MINSK collision BVH has real floor geometry for occlusion raycasts");

                // Listener standing cleanly on z=0 floor (center z = kMissionPlayerColliderRadius = 1.6m -> ear z = 2.5m), facing +Y.
                // All 3 emitters sit at ~8.0m from ear:
                //   [0] Right unoccluded (+8, -9, +2.5): pan = +1.0, occluded = false
                //   [1] Left unoccluded  (-8, -9, +2.5): pan = -1.0, occluded = false
                //   [2] Below z=0 floor  (0, -2.0, -1.5): dist = hypot(7.0, 4.0) = 8.06m,
                //       ray crosses F000.COL z=0 triangle -> occluded = true, gain = 0.38x open!
                Access::SetNonSandboxPlayerPosition(
                    app, omega::asset::Float3IR{
                             .x = 0.0F,
                             .y = -9.0F,
                             .z = omega::app::kMissionPlayerColliderRadius,
                         });
                Check(Access::SetNonSandboxAimForward(app, {0.0F, 1.0F, 0.0F}),
                    "Wave 53 aligns listener aim along +Y cleanly");
                const std::array<omega::asset::Float3IR, 3U> emitters{{
                    {.x = 8.0F, .y = -9.0F, .z = 2.5F},
                    {.x = -8.0F, .y = -9.0F, .z = 2.5F},
                    {.x = 0.0F, .y = -2.0F, .z = -1.5F},
                }};
                Check(Access::SeedNonSandboxAmbientEmittersForTest(app, emitters) && step_one(),
                    "Wave 53 seeds 3 spatial .SND emitters and steps cleanly");

                const auto right_tel = Access::NonSandboxAmbientEmitterTelemetry(app, 0U);
                const auto left_tel = Access::NonSandboxAmbientEmitterTelemetry(app, 1U);
                const auto occ_tel = Access::NonSandboxAmbientEmitterTelemetry(app, 2U);
                Check(Access::NonSandboxSpatialEmitterTriggers(app) == 3U &&
                          Access::NonSandboxSpatialEmitterOccludedTriggers(app) >= 1U &&
                          right_tel.has_value() && left_tel.has_value() && occ_tel.has_value() &&
                          !right_tel->occluded && right_tel->pan > 0.8F && right_tel->gain > 0.0F &&
                          !left_tel->occluded && left_tel->pan < -0.8F && left_tel->gain > 0.0F &&
                          occ_tel->occluded && occ_tel->gain > 0.0F &&
                          occ_tel->gain < right_tel->gain * 0.6F,
                    "Wave 53 spatial .SND emitters pan right/left cleanly and attenuate via real BVH occlusion");

                // 2a. Live level .SUB caption with bracketed "[OP_CTRL]" trims outer brackets cleanly.
                Access::AdvanceSubtitlesAndRefresh(app, 4000U);
                Access::SeedNonSandboxLevelSubtitlesForTest(app, {
                    omega::retail::SubCueIR{
                        .start_ms = 0U,
                        .end_ms = 4000U,
                        .speaker_tag = "[OP_CTRL]",
                        .text = "Perimeter sweep active.",
                    },
                });
                Check(step_one() &&
                          Access::HasCaptionStripTexture(app) &&
                          Access::CaptionStripLastLine(app).find("[OP_CTRL] ") !=
                              std::string_view::npos &&
                          Access::CaptionStripLastLine(app).find("[[") == std::string_view::npos,
                    "Wave 53 live level .SUB trims outer brackets on [OP_CTRL] without double brackets");

                // 3. PcControlsPanel in VanillaDisc cycles Pages 0/1/2/3 cleanly (OptionsMenu + OptionsAdvanced fallback).
                std::vector<std::uint8_t> page0_rgba;
                std::vector<std::uint8_t> page3_rgba;
                for (std::uint8_t page = 0U; page < 4U; ++page)
                {
                    Access::OpenPcControlsPageForTest(app, page);
                    const auto px_bytes = Access::PcControlsPixels(app);
                    bool any_nonzero = false;
                    for (const std::byte b : px_bytes)
                    {
                        if (b != std::byte{0U})
                        {
                            any_nonzero = true;
                            break;
                        }
                    }
                    Check(Access::PcControlsOpen(app) &&
                              Access::PcControlsPage(app) == page &&
                              px_bytes.size() == 640U * 448U * 4U && any_nonzero,
                        "Wave 53 VanillaDisc PcControlsPanel renders non-empty 640x448 frame on page");
                    if (page == 0U || page == 3U)
                    {
                        auto& dst = (page == 0U) ? page0_rgba : page3_rgba;
                        dst.resize(px_bytes.size());
                        for (std::size_t bi = 0U; bi < px_bytes.size(); ++bi)
                            dst[bi] = static_cast<std::uint8_t>(px_bytes[bi]);
                    }
                }
                Check(page0_rgba.size() == page3_rgba.size() && page0_rgba != page3_rgba,
                    "Wave 53 VanillaDisc PcControlsPanel Page 3 (Graphics/OptionsAdvanced) renders distinct frame from Page 0");

                const auto ctrl_png = omega::asset::ExportRgba8ToPng(
                    640U, 448U, std::span<const std::uint8_t>{page3_rgba});
                Check(ctrl_png.has_value() &&
                          omega::asset::ValidatePngContainer(*ctrl_png).has_value(),
                    "Wave 53 VanillaDisc PcControlsPanel Page 3 exports and validates cleanly as PNG");
                if (ctrl_png.has_value())
                {
                    std::string out_env_val;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
                    if (const char* const out_env =
                            std::getenv("OPENOMEGA_TEST_W53_CONTROLS_PNG");
                        out_env != nullptr && *out_env != '\0')
                    {
                        out_env_val = out_env;
                    }
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
                    if (!out_env_val.empty())
                    {
                        const std::filesystem::path out_path(out_env_val);
                        std::error_code dir_ec;
                        if (out_path.has_parent_path())
                            std::filesystem::create_directories(out_path.parent_path(), dir_ec);
                        Check(WriteFileBytes(out_path, *ctrl_png),
                            "Wave 53 writes optional OPENOMEGA_TEST_W53_CONTROLS_PNG capture cleanly");
                    }
                }

                Access::ClosePcControlsForTest(app);
                Access::ReleaseDiagnosticScene(app);
                Check(!Access::PcControlsOpen(app) &&
                          !Access::HasCaptionStripTexture(app) &&
                          Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 53 Part 1 closes PcControls and tears down with 0 GPU leaks");
            }
        }
    }

    // 2b. HudCaptions preview .SUB bracket trimming (DeveloperDiagnostics).
    {
        const ScopedProcessEnvVar env_guard("OPENOMEGA_PREVIEW_IPCA_VIEW", "hud_captions");
        omega::runtime::RuntimeSettings prev_settings = settings;
        prev_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        prev_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        prev_settings.accessibility.audio_cue_captions = true;

        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(),
            "Wave 53 HudCaptions preview content + config start cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateNonSandbox(
                std::move(*cfg), prev_settings, std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                {}, std::nullopt, std::nullopt);
            Check(created.has_value(), "Wave 53 HudCaptions preview app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Access::SeedNonSandboxLevelSubtitlesForTest(app, {
                    omega::retail::SubCueIR{
                        .start_ms = 0U,
                        .end_ms = 5000U,
                        .speaker_tag = "[OP_CTRL]",
                        .text = "Preview channel clear.",
                    },
                });
                Check(app.Run(2).has_value() && Access::HasCaptionStripTexture(app),
                    "Wave 53 HudCaptions preview runs cleanly");
                // Expire the 3200ms Objective cue to reveal the 6500ms first_cue Action caption.
                Access::AdvanceSubtitlesAndRefresh(app, 3500U);
                Check(Access::HasCaptionStripTexture(app) &&
                          Access::CaptionStripLastLine(app).find("[OP_CTRL] Preview channel clear.") !=
                              std::string_view::npos &&
                          Access::CaptionStripLastLine(app).find("[[") == std::string_view::npos,
                    "Wave 53 HudCaptions preview trims outer brackets on [OP_CTRL] without double brackets");

                Access::ReleaseDiagnosticScene(app);
                Check(!Access::HasCaptionStripTexture(app) &&
                          Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 53 Part 2b HudCaptions preview tears down with 0 GPU leaks");
            }
        }
    }
}

void TestWave54PauseDossierTabsMedalsAndDiscSubViewsParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave54_pause_tabs_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec, "Wave 54 copies isolated wave30_full_parity_root fixture cleanly");
        if (copy_ec)
            return;
    }

    omega::runtime::RuntimeSettings w54_settings = settings;
    w54_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w54_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w54_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(),
        "Wave 54 MINSK content + config start cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w54_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt);
    Check(created.has_value(), "Wave 54 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 54 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const auto tap_zero_sim = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
        return app.Run(1).has_value();
    };
    const auto capture_pause = [&]() -> std::vector<std::uint8_t> {
        const auto px = Access::PcPauseMenuPixels(app);
        return std::vector<std::uint8_t>(px.begin(), px.end());
    };
    const auto has_nonzero_pixels = [](const std::vector<std::uint8_t>& px) noexcept {
        for (const std::uint8_t b : px)
        {
            if (b != 0U)
                return true;
        }
        return false;
    };

    // Seed progressed campaign summary (5/18 completed -> FieldVeteran + FirstDeployment medals).
    {
        omega::profiles::CampaignProgress prog{};
        for (std::uint16_t m = 0U; m < 5U; ++m)
        {
            prog.missions.push_back(omega::profiles::MissionProgressRecord{
                .mission_slot = m,
                .status = omega::profiles::MissionProgressStatus::Completed,
                .best_score = 1000U,
                .best_time_milliseconds = 180000U + static_cast<std::uint32_t>(m) * 15000U,
                .checkpoint_mask = 0x7U,
            });
        }
        Access::SeedCampaignSummaryForTest(app, prog);
    }

    // 1. CustomIpca: open Pause (starts on Tab 0), cycle ] 0->1->2->3->0 and [ 0->3->2.
    Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open() &&
              Access::PauseMenuDossierTab(app) == 0U,
        "Wave 54 Pause Menu opens on Dossier Tab 0 (Objectives)");
    const auto custom_tab0 = capture_pause();
    Check(custom_tab0.size() == 640U * 448U * 4U && has_nonzero_pixels(custom_tab0),
        "Wave 54 CustomIpca Pause Tab 0 renders non-empty 640x448 frame");

    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 1U,
        "Wave 54 ] advances Pause Dossier Tab 0 -> 1 (Briefing)");
    const auto custom_tab1 = capture_pause();

    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 2U,
        "Wave 54 ] advances Pause Dossier Tab 1 -> 2 (Loadout)");
    const auto custom_tab2 = capture_pause();

    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 3U,
        "Wave 54 ] advances Pause Dossier Tab 2 -> 3 (Agency)");
    const auto custom_tab3 = capture_pause();

    Check(custom_tab1.size() == custom_tab0.size() && has_nonzero_pixels(custom_tab1) &&
              custom_tab2.size() == custom_tab0.size() && has_nonzero_pixels(custom_tab2) &&
              custom_tab3.size() == custom_tab0.size() && has_nonzero_pixels(custom_tab3) &&
              custom_tab1 != custom_tab0 && custom_tab2 != custom_tab1 &&
              custom_tab3 != custom_tab2 && custom_tab3 != custom_tab0,
        "Wave 54 CustomIpca Pause Tabs 0/1/2/3 render pairwise distinct 640x448 frames");

    // Validate Tab 3 (Agency) PNG export + optional OPENOMEGA_TEST_W54_PAUSE_TAB_PNG capture.
    const auto tab3_png = omega::asset::ExportRgba8ToPng(
        640U, 448U, std::span<const std::uint8_t>{custom_tab3});
    Check(tab3_png.has_value() &&
              omega::asset::ValidatePngContainer(*tab3_png).has_value(),
        "Wave 54 Pause Dossier Tab 3 (Agency) exports and validates cleanly as PNG");
    if (tab3_png.has_value())
    {
        std::string out_env_val;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
        if (const char* const out_env = std::getenv("OPENOMEGA_TEST_W54_PAUSE_TAB_PNG");
            out_env != nullptr && *out_env != '\0')
        {
            out_env_val = out_env;
        }
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        if (!out_env_val.empty())
        {
            const std::filesystem::path out_path(out_env_val);
            std::error_code dir_ec;
            if (out_path.has_parent_path())
                std::filesystem::create_directories(out_path.parent_path(), dir_ec);
            Check(WriteFileBytes(out_path, *tab3_png),
                "Wave 54 writes optional OPENOMEGA_TEST_W54_PAUSE_TAB_PNG capture cleanly");
        }
    }

    // Wrap forward 3 -> 0 (byte-exact with initial Tab 0) and backward 0 -> 3 -> 2.
    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 0U &&
              capture_pause() == custom_tab0,
        "Wave 54 ] wraps Pause Dossier Tab 3 -> 0 with byte-exact Tab 0 baseline");
    Check(tap_zero_sim(SDL_SCANCODE_LEFTBRACKET) && Access::PauseMenuDossierTab(app) == 3U &&
              tap_zero_sim(SDL_SCANCODE_LEFTBRACKET) && Access::PauseMenuDossierTab(app) == 2U,
        "Wave 54 [ wraps Pause Dossier Tab 0 -> 3 -> 2 cleanly");

    // 2. WCAG high_contrast: all 4 tabs render distinct non-empty 640x448 frames.
    {
        omega::runtime::AccessibilitySettings hc = w54_settings.accessibility;
        hc.high_contrast_hud = true;
        Access::ApplyAccessibilityLiveForTest(app, hc);
        Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 3U,
            "Wave 54 high_contrast advances to Tab 3");
        const auto hc_tab3 = capture_pause();
        Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 0U,
            "Wave 54 high_contrast wraps to Tab 0");
        const auto hc_tab0 = capture_pause();
        Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 1U,
            "Wave 54 high_contrast advances to Tab 1");
        const auto hc_tab1 = capture_pause();
        Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 2U,
            "Wave 54 high_contrast advances to Tab 2");
        const auto hc_tab2 = capture_pause();
        Check(has_nonzero_pixels(hc_tab0) && has_nonzero_pixels(hc_tab1) &&
                  has_nonzero_pixels(hc_tab2) && has_nonzero_pixels(hc_tab3) &&
                  hc_tab1 != hc_tab0 && hc_tab2 != hc_tab1 && hc_tab3 != hc_tab2 &&
                  hc_tab3 != custom_tab3,
            "Wave 54 WCAG high_contrast Pause Tabs 0/1/2/3 render distinct frames from each other and standard palette");
        hc.high_contrast_hud = false;
        Access::ApplyAccessibilityLiveForTest(app, hc);
    }

    // 3. VanillaDisc: fail-soft fallback when BRIEFING/EQSETUP/STATS HOGs are absent,
    //    then genuine ComposeRetailSubViewFrame composition when disc bundles are installed.
    Check(tap_zero_sim(SDL_SCANCODE_HOME),
        "Wave 54 HOME toggles VanillaDisc live inside Pause Menu");
    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 3U,
        "Wave 54 VanillaDisc fallback navigates to Tab 3");
    const auto vd_fb_tab3 = capture_pause();
    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 0U,
        "Wave 54 VanillaDisc fallback wraps to Tab 0");
    const auto vd_fb_tab0 = capture_pause();
    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 1U,
        "Wave 54 VanillaDisc fallback advances to Tab 1");
    const auto vd_fb_tab1 = capture_pause();
    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 2U,
        "Wave 54 VanillaDisc fallback advances to Tab 2");
    const auto vd_fb_tab2 = capture_pause();
    Check(has_nonzero_pixels(vd_fb_tab0) && has_nonzero_pixels(vd_fb_tab1) &&
              has_nonzero_pixels(vd_fb_tab2) && has_nonzero_pixels(vd_fb_tab3) &&
              vd_fb_tab1 != vd_fb_tab0 && vd_fb_tab2 != vd_fb_tab1 && vd_fb_tab3 != vd_fb_tab2,
        "Wave 54 VanillaDisc fail-soft fallback renders distinct non-empty Tabs 0/1/2/3");

    // Install synthetic clean-room disc sub-view bundles and confirm genuine ComposeRetailSubViewFrame path.
    Access::InstallVanillaDiscSubViewBundleForTest(
        app, omega::content::RetailUiScreenKey::Briefing, MakeSyntheticVanillaFontTitleBundle());
    Access::InstallVanillaDiscSubViewBundleForTest(
        app, omega::content::RetailUiScreenKey::EquipSetup, MakeSyntheticVanillaFontTitleBundle());
    Access::InstallVanillaDiscSubViewBundleForTest(
        app, omega::content::RetailUiScreenKey::Stats, MakeSyntheticVanillaFontTitleBundle());
    Check(Access::RefreshPauseMenuDirectForTest(app),
        "Wave 54 refreshes Pause Menu Tab 2 with installed EquipSetup disc bundle");
    const auto vd_disc_tab2 = capture_pause();
    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 3U,
        "Wave 54 VanillaDisc advances to Tab 3 with installed Stats disc bundle");
    const auto vd_disc_tab3 = capture_pause();
    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 0U &&
              tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) && Access::PauseMenuDossierTab(app) == 1U,
        "Wave 54 VanillaDisc cycles to Tab 1 with installed Briefing disc bundle");
    const auto vd_disc_tab1 = capture_pause();
    Check(has_nonzero_pixels(vd_disc_tab1) && has_nonzero_pixels(vd_disc_tab2) &&
              has_nonzero_pixels(vd_disc_tab3) &&
              vd_disc_tab1 != vd_fb_tab1 && vd_disc_tab2 != vd_fb_tab2 &&
              vd_disc_tab3 != vd_fb_tab3 && vd_disc_tab1 != vd_disc_tab2 &&
              vd_disc_tab2 != vd_disc_tab3,
        "Wave 54 VanillaDisc genuine ComposeRetailSubViewFrame composes distinct Tabs 1/2/3 over disc bundles");

    // 4. Close Pause (P) and verify 0 GPU leaks on teardown.
    Check(tap_zero_sim(SDL_SCANCODE_P) && !app.pause_menu_open(),
        "Wave 54 P closes Pause Menu cleanly");
    Access::ReleaseDiagnosticScene(app);
    Check(!app.pause_menu_open() &&
              !Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 54 tears down with 0 GPU mesh or caption leaks");
}

void TestWave55DebriefMedalsThrowableBounceAndDiscModalBackdropsParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave30_full_parity_root";
    const std::filesystem::path root = work_dir / "wave55_parity_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        std::error_code dir_ec;
        std::filesystem::create_directories(root / "GAMEDATA" / "FRONTEND", dir_ec);
        std::filesystem::create_directories(root / "GAMEDATA" / "COMMON", dir_ec);

        auto write_u16 = [](std::vector<std::byte>& b, const std::size_t off, const std::uint16_t v) {
            b[off] = static_cast<std::byte>(v & 0xFFU);
            b[off + 1U] = static_cast<std::byte>((v >> 8U) & 0xFFU);
        };
        auto write_u32 = [](std::vector<std::byte>& b, const std::size_t off, const std::uint32_t v) {
            for (unsigned s = 0U; s < 32U; s += 8U)
                b[off + s / 8U] = static_cast<std::byte>((v >> s) & 0xFFU);
        };
        auto write_u64 = [](std::vector<std::byte>& b, const std::size_t off, const std::uint64_t v) {
            for (unsigned s = 0U; s < 64U; s += 8U)
                b[off + s / 8U] = static_cast<std::byte>((v >> s) & 0xFFU);
        };
        auto write_f32 = [&](std::vector<std::byte>& b, const std::size_t off, const float v) {
            write_u32(b, off, std::bit_cast<std::uint32_t>(v));
        };
        auto append_u16 = [](std::vector<std::byte>& b, const std::uint16_t v) {
            b.push_back(static_cast<std::byte>(v & 0xFFU));
            b.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
        };
        auto append_u32 = [](std::vector<std::byte>& b, const std::uint32_t v) {
            for (unsigned s = 0U; s < 32U; s += 8U)
                b.push_back(static_cast<std::byte>((v >> s) & 0xFFU));
        };
        auto append_f32 = [&](std::vector<std::byte>& b, const float v) {
            append_u32(b, std::bit_cast<std::uint32_t>(v));
        };
        auto append_cstr = [](std::vector<std::byte>& b, const std::string_view s) {
            for (const char ch : s)
                b.push_back(static_cast<std::byte>(ch));
            b.push_back(std::byte{0});
        };
        auto align4 = [](std::vector<std::byte>& b) {
            while ((b.size() & 3U) != 0U)
                b.push_back(std::byte{0});
        };
        auto align16 = [](std::vector<std::byte>& b) {
            while ((b.size() & 15U) != 0U)
                b.push_back(std::byte{0});
        };

        const auto make_indexed_tdx = [&](const std::uint8_t seed, const bool bright_font) {
            constexpr std::size_t kHdr = 64U;
            constexpr std::size_t kPalObj = kHdr + 0x40U;
            constexpr std::size_t kPriObj = kHdr + 0xC0U;
            constexpr std::size_t kPalData = kHdr + 0x120U;
            constexpr std::size_t kPriData = kHdr + 0x520U;
            constexpr std::uint16_t width = 32U;
            constexpr std::uint16_t height = 32U;
            constexpr std::uint16_t up_w = 16U;
            constexpr std::uint16_t up_h = 16U;
            constexpr std::uint32_t pri_bytes = up_w * up_h * 4U;
            constexpr std::uint32_t pal_bytes = 16U * 16U * 4U;
            constexpr std::uint32_t stride = 0x520U + pri_bytes;
            std::vector<std::byte> b(kHdr + stride, std::byte{0});
            write_u16(b, 0x00U, 5U);
            write_u16(b, 0x02U, 5U);
            write_u16(b, 0x04U, width);
            write_u16(b, 0x06U, height);
            write_u16(b, 0x08U, 8U);
            write_u16(b, 0x0AU, 0x13U);
            write_u16(b, 0x0CU, 2U);
            write_u16(b, 0x0EU, 4U);
            write_u16(b, 0x10U, 16U);
            write_u16(b, 0x12U, 16U);
            write_u16(b, 0x14U, 32U);
            write_u16(b, 0x18U, 1U);
            write_u16(b, 0x1AU, 4U);
            write_u16(b, 0x22U, 1U);
            write_u16(b, 0x24U, 1U);
            write_u16(b, 0x26U, 1U);
            write_u16(b, 0x34U, 128U);
            write_u16(b, 0x36U, 128U);
            write_u32(b, 0x38U, stride);
            write_u32(b, kHdr + 0x00U, 0x20U);
            write_u32(b, kHdr + 0x14U, 0x20U);
            write_u32(b, kHdr + 0x18U, 0xA0U);
            write_u32(b, kHdr + 0x1CU, 0x20U);
            for (const std::size_t p : {kHdr + 0x20U, kHdr + 0xA0U})
            {
                write_u32(b, p + 0x00U, (1U << 28U) | 6U);
                write_u64(b, p + 0x10U, (1ULL << 60U) | 4U);
                write_u64(b, p + 0x18U, 0x0EULL);
            }
            auto write_pkt = [&](const std::size_t obj, const std::uint16_t w,
                                 const std::uint16_t h, const std::uint32_t payload) {
                const std::uint32_t qw = payload / 16U;
                write_u32(b, obj + 0x04U, 1U << 16U);
                write_u64(b, obj + 0x08U, 0x50U);
                write_u64(b, obj + 0x18U, 0x51U);
                write_u32(b, obj + 0x20U, w);
                write_u32(b, obj + 0x24U, h);
                write_u64(b, obj + 0x28U, 0x52U);
                write_u64(b, obj + 0x38U, 0x53U);
                write_u32(b, obj + 0x40U, qw);
                write_u32(b, obj + 0x44U, 0x08000000U);
                write_u32(b, obj + 0x50U, 0x30000000U | qw);
            };
            write_pkt(kPriObj, up_w, up_h, pri_bytes);
            write_pkt(kPalObj, 16U, 16U, pal_bytes);
            for (std::uint32_t i = 0U; i < 256U; ++i)
            {
                b[kPalData + i * 4U] = bright_font ? std::byte{0xFF} : static_cast<std::byte>(i & 0xFFU);
                b[kPalData + i * 4U + 1U] = bright_font ? std::byte{0xFF} : static_cast<std::byte>(seed);
                b[kPalData + i * 4U + 2U] = bright_font ? std::byte{0xFF} : std::byte{0x44};
                b[kPalData + i * 4U + 3U] = std::byte{0x80};
            }
            for (std::uint32_t i = 0U; i < pri_bytes; ++i)
                b[kPriData + i] = static_cast<std::byte>((i + seed) & 0xFFU);
            return b;
        };

        const auto make_fnt = [&]() {
            constexpr std::string_view kAtlas = "SYNTH001.TDX";
            constexpr std::size_t kGlyphOff = 19U;
            constexpr std::size_t kGlyphCount = 95U;
            constexpr std::size_t kGlyphStride = 16U;
            constexpr std::size_t kStructuralEnd = kGlyphOff + kGlyphCount * kGlyphStride + 2U;
            constexpr std::size_t kAlignedSize = (kStructuralEnd + 15U) & ~std::size_t{15U};
            std::vector<std::byte> b(kAlignedSize, std::byte{0});
            write_u16(b, 0U, 3U);
            b[2U] = std::byte{13};
            for (std::size_t i = 0U; i < kAtlas.size(); ++i)
                b[3U + i] = static_cast<std::byte>(kAtlas[i]);
            b[16U] = std::byte{4};
            b[17U] = std::byte{12};
            b[18U] = static_cast<std::byte>(kGlyphCount);
            for (std::size_t g = 0U; g < kGlyphCount; ++g)
            {
                const std::size_t go = kGlyphOff + g * kGlyphStride;
                write_f32(b, go + 0U, 0.0F);
                write_f32(b, go + 4U, 0.25F);
                write_f32(b, go + 8U, 0.0F);
                write_f32(b, go + 12U, 0.5F);
            }
            b[kGlyphOff + kGlyphCount * kGlyphStride] = std::byte{6};
            b[kGlyphOff + kGlyphCount * kGlyphStride + 1U] = std::byte{0};
            return b;
        };

        const auto make_strings = [&]() {
            std::vector<std::byte> b;
            append_u32(b, 1U);
            align4(b);
            const std::size_t k_off = b.size();
            b.resize(k_off + 16U, std::byte{0});
            const std::string_view key = "SubViewOk";
            for (std::size_t i = 0U; i < key.size(); ++i)
                b[k_off + i] = static_cast<std::byte>(key[i]);
            const std::string_view val = "SYNTHETIC MODAL LABEL";
            append_u32(b, static_cast<std::uint32_t>(val.size() + 1U));
            append_cstr(b, val);
            align4(b);
            return b;
        };

        const auto make_gui = [&](const std::string_view id) {
            std::vector<std::byte> b{
                std::byte{'G'}, std::byte{'U'}, std::byte{'I'},
                std::byte{0x7E}, std::byte{0x34}, std::byte{0x12}};
            auto append_node = [&](const std::string_view factory, const std::string_view node_id,
                                   const float left, const float top,
                                   const float width, const float height,
                                   const bool is_text, const std::uint16_t children) {
                append_cstr(b, factory);
                append_cstr(b, "");
                append_cstr(b, node_id);
                align4(b);
                append_f32(b, left);
                append_f32(b, top);
                append_f32(b, width);
                append_f32(b, height);
                append_u16(b, 1U);
                append_u16(b, 0U);
                if (is_text)
                {
                    append_cstr(b, "$SubViewOk");
                    append_cstr(b, "default");
                    align4(b);
                    append_f32(b, 1.0F);
                    append_f32(b, 1.0F);
                    append_f32(b, 1.0F);
                    append_u32(b, 0U);
                }
                append_u16(b, children);
            };
            append_node("GuiWidget", id, -320.0F, -224.0F, 640.0F, 448.0F, false, 1U);
            append_node("GuiTextWidget", "modal_lbl", -120.0F, 20.0F, 240.0F, 40.0F, true, 0U);
            align16(b);
            return b;
        };

        const auto make_ie = [&](const std::string_view id, const std::string_view tex_stem) {
            std::vector<std::byte> b{
                std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44}};
            auto append_ie = [&](const std::string_view node_id, const std::string_view tex,
                                 const std::uint32_t children) {
                append_cstr(b, node_id);
                append_cstr(b, tex);
                align4(b);
                for (unsigned i = 0U; i < 12U; ++i)
                    append_f32(b, static_cast<float>(i));
                for (unsigned i = 0U; i < 6U; ++i)
                    append_u32(b, 0U);
                append_u32(b, children);
            };
            append_ie(std::string(id) + "_root", "", 1U);
            append_ie("panel_bg", tex_stem, 0U);
            align16(b);
            return b;
        };

        const auto make_modal_hog = [&](const std::string_view stem,
                                        const std::string_view tex_stem,
                                        const std::uint8_t seed) {
            const std::vector<HogMember> members{
                HogMember{.name = std::string(stem) + ".GUI", .payload = make_gui(stem)},
                HogMember{.name = std::string(stem) + ".IE", .payload = make_ie(stem, tex_stem)},
                HogMember{.name = std::string(tex_stem) + ".TDX",
                    .payload = make_indexed_tdx(seed, false)},
            };
            return MakeHog(members);
        };

        const std::vector<HogMember> ntsc_members{
            {.name = "GAMEOPT.HOG", .payload = make_modal_hog("GAMEOPT", "OPT1TX", 0x18U)},
            {.name = "GAMEOPT2.HOG", .payload = make_modal_hog("GAMEOPT2", "OPT2TX", 0x28U)},
            {.name = "AGENTOPN.HOG", .payload = make_modal_hog("AGENTOPN", "AGNTTX", 0x38U)},
            {.name = "SHELL.HOG", .payload = make_modal_hog("SHELL", "SHLLTX", 0x48U)},
            {.name = "JOINMIS.HOG", .payload = make_modal_hog("JOINMIS", "JOINTX", 0x58U)},
        };
        const std::vector<HogMember> fonts_members{
            {.name = "DEFAULT.FNT", .payload = make_fnt()},
            {.name = "SYNTH001.TDX", .payload = make_indexed_tdx(0xFFU, true)},
        };
        const bool wrote_ntsc =
            WriteFileBytes(root / "GAMEDATA" / "FRONTEND" / "NTSC.HOG", MakeHog(ntsc_members)) &&
            WriteFileBytes(root / "GAMEDATA" / "COMMON" / "FONTS.HOG", MakeHog(fonts_members)) &&
            WriteFileBytes(root / "GAMEDATA" / "COMMON" / "STRINGS.DAT", make_strings());
        Check(!copy_ec && !dir_ec && wrote_ntsc,
            "Wave 55 isolated MINSK + 5-modal NTSC.HOG fixture writes cleanly");
        if (copy_ec || dir_ec || !wrote_ntsc)
            return;
    }

    omega::runtime::RuntimeSettings w55_settings = settings;
    w55_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w55_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w55_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(),
        "Wave 55 MINSK content + config start cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w55_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, std::nullopt);
    Check(created.has_value(), "Wave 55 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 55 enters DiagnosticPlay cleanly");

    const ScopedWindowFocusLossDisabled focus_guard;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const auto step_one = [&]() {
        Access::SetNextRunElapsedOverride(app, w55_settings.frame.simulation_step);
        return app.Run(1).has_value();
    };

    // Part A: Throwable bounce audio & caption before 1.25s fuse detonation.
    // Stand at (-32, 16, 1.6) abeam AGENT_A's (0, 12)<->(0, 20) patrol (|cos(angle)| <= 0.125 < 0.5,
    // outside its 120-deg cone both ways so HOSTILE ALERTED never preempts Action GRENADE BOUNCE;
    // throw along -Y lands ~(-32, -4.8, 0) inside [-40, +40] and >36m from AGENT_A).
    Access::SetNonSandboxPlayerPosition(
        app, omega::asset::Float3IR{
                 .x = -32.0F,
                 .y = 16.0F,
                 .z = omega::app::kMissionPlayerColliderRadius,
             });
    Check(Access::SetNonSandboxAimForward(app, {0.0F, -1.0F, 0.0F}) && step_one(),
        "Wave 55 Part A positions player abeam patrol on floor cleanly");
    Access::AdvanceSubtitlesAndRefresh(app, 3500U);

    Check(PushKey(SDL_SCANCODE_G, true) && step_one() && PushKey(SDL_SCANCODE_G, false),
        "Wave 55 Part A launches non-sandbox arcing throwable via G");
    bool saw_bounce_before_detonation = false;
    for (int i = 0; i < 72; ++i)
    {
        Check(step_one(), "Wave 55 Part A pre-detonation flight step succeeds");
        if (Access::NonSandboxThrowableBounceCues(app) >= 1U &&
            Access::NonSandboxThrowableDetonations(app) == 0U)
        {
            saw_bounce_before_detonation =
                Access::CaptionStripLastLine(app).find("GRENADE BOUNCE") !=
                std::string_view::npos;
            break;
        }
    }
    Check(saw_bounce_before_detonation && Access::NonSandboxThrowableBounceCues(app) >= 1U,
        "Wave 55 Part A grenade bounce emits audio cue and GRENADE BOUNCE caption before fuse detonation");
    for (int i = 0; i < 40 && Access::NonSandboxThrowableDetonations(app) == 0U; ++i)
        Check(step_one(), "Wave 55 Part A fuse completion step succeeds");
    Check(Access::NonSandboxThrowableDetonations(app) >= 1U &&
              Access::CaptionStripLastLine(app).find("DETONATION") != std::string_view::npos,
        "Wave 55 Part A detonation follows GRENADE BOUNCE cleanly");

    // Part B: Post-Mission Debrief Agency Medals & FNV-1a dirty hash invalidation.
    Access::TriggerNonSandboxDebrief(app);
    Check(Access::RefreshDebriefDirect(app), "Wave 55 Part B opens Debrief cleanly (0 medals)");
    const auto debrief_0_span = Access::PcDebriefPixels(app);
    const std::vector<std::uint8_t> debrief_0(debrief_0_span.begin(), debrief_0_span.end());
    Check(debrief_0.size() == 640U * 448U * 4U,
        "Wave 55 Part B baseline CustomIpca Debrief has 640x448 RGBA8 pixels");

    {
        omega::profiles::CampaignProgress prog{};
        for (std::uint16_t m = 0U; m < 2U; ++m)
        {
            prog.missions.push_back(omega::profiles::MissionProgressRecord{
                .mission_slot = m,
                .status = omega::profiles::MissionProgressStatus::Completed,
                .best_score = 2000U,
                .best_time_milliseconds = 175000U + static_cast<std::uint32_t>(m) * 15000U,
                .checkpoint_mask = 0x7U,
            });
        }
        Access::SeedCampaignSummaryForTest(app, prog);
    }
    Check(Access::RefreshDebriefDirect(app),
        "Wave 55 Part B refreshes Debrief after campaign medals update");
    const auto debrief_medals_span = Access::PcDebriefPixels(app);
    const std::vector<std::uint8_t> debrief_medals(
        debrief_medals_span.begin(), debrief_medals_span.end());
    Check(debrief_medals.size() == debrief_0.size() && debrief_medals != debrief_0,
        "Wave 55 Part B Debrief Agency Medals invalidate FNV-1a dirty hash and update CustomIpca pixels");

    const auto debrief_png = omega::asset::ExportRgba8ToPng(
        640U, 448U, std::span<const std::uint8_t>{debrief_medals});
    Check(debrief_png.has_value() &&
              omega::asset::ValidatePngContainer(*debrief_png).has_value(),
        "Wave 55 Part B CustomIpca Debrief with Agency Medals exports and validates cleanly as PNG");
    if (debrief_png.has_value())
    {
        std::string out_env_val;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
        if (const char* const out_env = std::getenv("OPENOMEGA_TEST_W55_DEBRIEF_PNG");
            out_env != nullptr && *out_env != '\0')
        {
            out_env_val = out_env;
        }
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        if (!out_env_val.empty())
        {
            const std::filesystem::path out_path(out_env_val);
            std::error_code dir_ec;
            if (out_path.has_parent_path())
                std::filesystem::create_directories(out_path.parent_path(), dir_ec);
            Check(WriteFileBytes(out_path, *debrief_png),
                "Wave 55 Part B writes optional OPENOMEGA_TEST_W55_DEBRIEF_PNG capture cleanly");
        }
    }

    app.ToggleUiThemeLive();
    Check(Access::RefreshDebriefDirect(app),
        "Wave 55 Part B refreshes Debrief under VanillaDisc");
    const auto debrief_vd_span = Access::PcDebriefPixels(app);
    const std::vector<std::uint8_t> debrief_vd(debrief_vd_span.begin(), debrief_vd_span.end());
    Check(debrief_vd.size() == debrief_medals.size() && debrief_vd != debrief_medals,
        "Wave 55 Part B VanillaDisc Debrief renders distinct valid 640x448 frame");

    // Part C: Suppress baked PS2 static GUI text across ALL 5 VanillaDisc modal backdrops.
    constexpr std::array<omega::content::RetailUiScreenKey, 5U> kModalKeys{{
        omega::content::RetailUiScreenKey::OptionsMenu,
        omega::content::RetailUiScreenKey::OptionsAdvanced,
        omega::content::RetailUiScreenKey::AgentMenu,
        omega::content::RetailUiScreenKey::ShellModal,
        omega::content::RetailUiScreenKey::MpJoinLobby,
    }};
    for (const omega::content::RetailUiScreenKey key : kModalKeys)
    {
        const omega::app::VanillaDiscPanelStyle style =
            Access::BuildVanillaDiscPanelStyleForTest(app, key, true, false);
        const auto loaded = Access::LoadRetailUiScreenForTest(app, key);
        Check(style.disc_backdrop_rgba8 != nullptr &&
                  style.disc_backdrop_width == 640U &&
                  style.disc_backdrop_height == 448U &&
                  loaded.has_value(),
            "Wave 55 Part C BuildVanillaDiscPanelStyle composes 640x448 backdrop for modal screen");
        if (style.disc_backdrop_rgba8 != nullptr && loaded.has_value())
        {
            const auto suppressed = omega::frontend::presentation::ComposeRetailSubViewFrame(
                *loaded, nullptr,
                omega::frontend::presentation::RetailSubViewFrameParams{
                    .adapt_ps2_text_for_pc = true,
                    .suppress_static_gui_text = true,
                });
            const auto unsuppressed = omega::frontend::presentation::ComposeRetailSubViewFrame(
                *loaded, nullptr,
                omega::frontend::presentation::RetailSubViewFrameParams{
                    .adapt_ps2_text_for_pc = true,
                    .suppress_static_gui_text = false,
                });
            const std::size_t expected_bytes =
                static_cast<std::size_t>(style.disc_backdrop_width) *
                style.disc_backdrop_height * 4U;
            const std::span<const std::uint8_t> actual_px(
                style.disc_backdrop_rgba8, expected_bytes);
            const bool matches_suppressed = suppressed.has_value() &&
                suppressed->pixels.size() == expected_bytes &&
                std::equal(actual_px.begin(), actual_px.end(), suppressed->pixels.begin());
            const bool differs_unsuppressed = unsuppressed.has_value() &&
                suppressed.has_value() &&
                suppressed->pixels != unsuppressed->pixels;
            Check(matches_suppressed && differs_unsuppressed,
                "Wave 55 Part C modal backdrop matches suppress_static_gui_text=true and omits baked PS2 static text");
        }
    }

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 55 tears down with 0 GPU mesh or caption leaks");
}

void TestWave56CommandCenterMedalsSubViewsNpcReloadAndDebriefParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // Part A: Command Center Agency Medals + 4-tab sub-view cycling (Hub/Briefing/Medals/Dossier),
    // conflict-free A/D/Tab vs [/] zone keys, FNV-1a dirty hash, VanillaDisc ComposeRetailSubViewFrame
    // + fallback, CustomIpca/WCAG TacticalMenuScreen::Briefing, and reset to Hub on exit.
    {
        omega::runtime::RuntimeSettings cc_settings = settings;
        cc_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
        omega::persistence::SaveDatabaseLimits cc_limits{};
        cc_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        auto cc_persistence = omega::app::NativePersistence::Bootstrap(
            work_dir / "wave56_cc_persistence_db", cc_limits);
        auto cfg_cc = omega::runtime::ParseConfigText("");
        Check(cc_persistence.has_value() && cfg_cc.has_value(),
            "Wave 56 Command Center persistence + config bootstrap cleanly");
        if (cc_persistence && cfg_cc)
        {
            auto created_cc = Access::CreateNonSandbox(
                std::move(*cfg_cc), cc_settings, omega::runtime::ContentStartupState{},
                false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                {}, std::nullopt, std::nullopt,
                std::make_unique<omega::app::NativePersistence>(std::move(*cc_persistence)));
            Check(created_cc.has_value(), "Wave 56 Command Center app creates cleanly");
            if (created_cc)
            {
                auto app_cc = std::move(*created_cc);
                Access::InstallRetailBundleForTest(app_cc,
                    omega::content::FrontEndScreenKey::Title,
                    MakeSyntheticVanillaFontTitleBundle());
                const auto p1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstProfile});
                const auto p2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveProfile,
                    .profile_slot = omega::app::FrontEndProfileSlot::First});
                const auto c1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
                const auto c2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveCharacter,
                    .character_slot = omega::app::FrontEndCharacterSlot::First});
                Check(p1.has_value() && p2.has_value() && c1.has_value() && c2.has_value(),
                    "Wave 56 Command Center confirms profile + character cleanly");

                Access::SetFrontEndModeForTest(app_cc, omega::app::FrontEndMode::BriefingRoom);
                Check(app_cc.Run(1).has_value() && app_cc.vanilla_command_center_active() &&
                          app_cc.command_center_sub_view_tab() ==
                              omega::gameplay::CommandCenterSubViewTab::Hub,
                    "Wave 56 BriefingRoom opens on CommandCenterSubViewTab::Hub");

                const auto hub_0medals_span = Access::VanillaCommandCenterPixels(app_cc);
                const std::vector<std::uint8_t> hub_0medals(
                    hub_0medals_span.begin(), hub_0medals_span.end());

                // Seed 18/18 campaign progress -> medals summary line updates Command Center pixels.
                omega::profiles::CampaignProgress prog_full{};
                for (std::uint16_t s = 0U; s < 18U; ++s)
                {
                    prog_full.missions.push_back(omega::profiles::MissionProgressRecord{
                        .mission_slot = s,
                        .status = omega::profiles::MissionProgressStatus::Completed,
                        .best_score = 2000U,
                        .best_time_milliseconds = 180'000U,
                        .checkpoint_mask = 0x7U,
                    });
                }
                Access::SeedCampaignSummaryForTest(app_cc, prog_full);
                Check(app_cc.Run(1).has_value(),
                    "Wave 56 Command Center refreshes after 18/18 campaign medals update");
                const auto hub_medals_span = Access::VanillaCommandCenterPixels(app_cc);
                const std::vector<std::uint8_t> hub_medals(
                    hub_medals_span.begin(), hub_medals_span.end());
                Check(!hub_0medals.empty() && hub_medals.size() == hub_0medals.size() &&
                          hub_medals != hub_0medals,
                    "Wave 56 Command Center FNV-1a dirty hash invalidates and renders agency_medals_line");

                const ScopedWindowFocusLossDisabled focus_guard_cc;
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

                // Confirm conflict-free D/A/Tab cycling vs [/] zone cycling.
                const std::size_t zone_before = app_cc.briefing_room_session().selected_index();
                Check(PushKey(SDL_SCANCODE_D, true) && PushKey(SDL_SCANCODE_D, false) &&
                          app_cc.Run(1).has_value() &&
                          app_cc.command_center_sub_view_tab() ==
                              omega::gameplay::CommandCenterSubViewTab::Briefing &&
                          app_cc.briefing_room_session().selected_index() == zone_before,
                    "Wave 56 D key steps Command Center Hub -> Briefing without touching zone selection");
                const auto fb_brief_span = Access::VanillaCommandCenterPixels(app_cc);
                const std::vector<std::uint8_t> fb_brief(
                    fb_brief_span.begin(), fb_brief_span.end());
                Check(fb_brief.size() == hub_medals.size() && fb_brief != hub_medals,
                    "Wave 56 VanillaDisc fail-soft fallback updates tab hint pixels on Briefing tab");

                Check(PushKey(SDL_SCANCODE_D, true) && PushKey(SDL_SCANCODE_D, false) &&
                          app_cc.Run(1).has_value() &&
                          app_cc.command_center_sub_view_tab() ==
                              omega::gameplay::CommandCenterSubViewTab::Medals,
                    "Wave 56 second D steps Briefing -> Medals");
                const auto fb_medals_span = Access::VanillaCommandCenterPixels(app_cc);
                const std::vector<std::uint8_t> fb_medals(
                    fb_medals_span.begin(), fb_medals_span.end());
                Check(fb_medals != fb_brief,
                    "Wave 56 VanillaDisc fail-soft fallback renders distinct Medals tab hint");

                Check(PushKey(SDL_SCANCODE_D, true) && PushKey(SDL_SCANCODE_D, false) &&
                          app_cc.Run(1).has_value() &&
                          app_cc.command_center_sub_view_tab() ==
                              omega::gameplay::CommandCenterSubViewTab::Dossier,
                    "Wave 56 third D steps Medals -> Dossier");
                Check(PushKey(SDL_SCANCODE_A, true) && PushKey(SDL_SCANCODE_A, false) &&
                          app_cc.Run(1).has_value() &&
                          app_cc.command_center_sub_view_tab() ==
                              omega::gameplay::CommandCenterSubViewTab::Medals,
                    "Wave 56 A key steps backward Dossier -> Medals");

                // Install synthetic clean-room disc sub-view bundles and verify genuine ComposeRetailSubViewFrame path.
                Access::InstallVanillaDiscSubViewBundleForTest(app_cc,
                    omega::content::RetailUiScreenKey::Briefing,
                    MakeSyntheticVanillaFontTitleBundle());
                Access::InstallVanillaDiscSubViewBundleForTest(app_cc,
                    omega::content::RetailUiScreenKey::Medals,
                    MakeSyntheticVanillaFontTitleBundle());
                Access::InstallVanillaDiscSubViewBundleForTest(app_cc,
                    omega::content::RetailUiScreenKey::Dossiers,
                    MakeSyntheticVanillaFontTitleBundle());
                Check(app_cc.Run(1).has_value(),
                    "Wave 56 Command Center refreshes Medals tab with installed disc bundle");
                const auto disc_medals_span = Access::VanillaCommandCenterPixels(app_cc);
                const std::vector<std::uint8_t> disc_medals(
                    disc_medals_span.begin(), disc_medals_span.end());
                app_cc.StepCommandCenterSubViewTabLive(1); // Dossier
                const auto disc_dossier_span = Access::VanillaCommandCenterPixels(app_cc);
                const std::vector<std::uint8_t> disc_dossier(
                    disc_dossier_span.begin(), disc_dossier_span.end());
                app_cc.StepCommandCenterSubViewTabLive(2); // Briefing (Dossier -> Hub -> Briefing)
                const auto disc_brief_span = Access::VanillaCommandCenterPixels(app_cc);
                const std::vector<std::uint8_t> disc_brief(
                    disc_brief_span.begin(), disc_brief_span.end());
                Check(disc_medals != fb_medals && disc_brief != fb_brief &&
                          disc_medals != disc_dossier && disc_dossier != disc_brief,
                    "Wave 56 VanillaDisc Command Center composes distinct Briefing/Medals/Dossier disc sub-views");

                // CustomIpca + WCAG TacticalBriefing IPCA preview reflects medals + sub_view_tab_hint.
                app_cc.ToggleUiThemeLive(); // CustomIpca
                Access::SetIpcaPreviewModeForTest(
                    app_cc, omega::app::OmegaApp::IpcaPreviewViewMode::TacticalBriefing);
                app_cc.ResetCommandCenterSubViewTab();
                Check(Access::RefreshIpcaPreviewDirectForTest(app_cc),
                    "Wave 56 CustomIpca TacticalBriefing preview builds cleanly on Hub");
                const auto custom_hub_span = Access::IpcaPreviewPixels(app_cc);
                const std::vector<std::byte> custom_hub(
                    custom_hub_span.begin(), custom_hub_span.end());
                app_cc.StepCommandCenterSubViewTabLive(1); // Briefing
                const auto custom_brief_span = Access::IpcaPreviewPixels(app_cc);
                const std::vector<std::byte> custom_brief(
                    custom_brief_span.begin(), custom_brief_span.end());
                Check(!custom_hub.empty() && custom_brief.size() == custom_hub.size() &&
                          custom_brief != custom_hub,
                    "Wave 56 CustomIpca TacticalBriefing dirty hash & TacticalMenuScreen::Briefing update on tab step");

                // Exiting BriefingRoom back to Title resets CommandCenterSubViewTab to Hub cleanly.
                Access::SetIpcaPreviewModeForTest(
                    app_cc, omega::app::OmegaApp::IpcaPreviewViewMode::None);
                Access::SetFrontEndModeForTest(app_cc, omega::app::FrontEndMode::Title);
                Check(app_cc.Run(1).has_value() &&
                          app_cc.command_center_sub_view_tab() ==
                              omega::gameplay::CommandCenterSubViewTab::Hub &&
                          !app_cc.vanilla_command_center_active(),
                    "Wave 56 exiting BriefingRoom to Title resets CommandCenterSubViewTab to Hub cleanly");
                Access::ReleaseDiagnosticScene(app_cc);
            }
        }
    }

    // Part B: Non-sandbox per-weapon-archetype NPC reload pose cycle (outside TacticalWorldSnapshot)
    // + 6-medal Debrief rw-20 verification + optional OPENOMEGA_TEST_W56_DEBRIEF_PNG seam.
    {
        const std::filesystem::path root = work_dir / "wave55_parity_root";
        omega::runtime::RuntimeSettings run_settings = settings;
        run_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        run_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
        run_settings.accessibility.audio_cue_captions = true;

        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(),
            "Wave 56 resolves mounted MINSK startup cleanly");
        if (!started || !cfg)
            return;
        auto created = Access::CreateNonSandbox(
            std::move(*cfg), run_settings, std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, std::nullopt);
        Check(created.has_value(), "Wave 56 non-sandbox app creates cleanly");
        if (!created)
            return;
        auto app = std::move(*created);
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 56 enters DiagnosticPlay cleanly");

        const ScopedWindowFocusLossDisabled focus_guard;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        const auto step_one = [&]() {
            Access::SetNextRunElapsedOverride(app, run_settings.frame.simulation_step);
            return app.Run(1).has_value();
        };

        const auto snap_before = Access::CaptureNonSandboxWorldSnapshotForTest(app);
        Check(snap_before.has_value() && Access::NonSandboxNpcReloadPoseTransitions(app) == 0U,
            "Wave 56 initial NPC reload transition counter starts at 0");

        // Drive 6 discrete NPC weapon cooldown pulses on NPC 0 so even Carbine (5 shots) /
        // SMG (6 shots) transitions into visual reload pose without modifying TacticalWorldSnapshot rules.
        bool entered_visual_reload = false;
        for (int pulse = 0; pulse < 6; ++pulse)
        {
            Check(Access::SeedNonSandboxNpcWeaponCooldownPulseForTest(app, 0U, 0.0F) &&
                      step_one() &&
                      Access::SeedNonSandboxNpcWeaponCooldownPulseForTest(app, 0U, 0.50F) &&
                      step_one(),
                "Wave 56 steps NPC discrete firing cooldown pulse cleanly");
            if (Access::NonSandboxNpcReloadPoseTransitions(app) >= 1U &&
                Access::NonSandboxNpcVisualReloadRemaining(app, 0U) > 0.0F)
            {
                entered_visual_reload = true;
                break;
            }
        }
        Check(entered_visual_reload && Access::NonSandboxNpcReloadPoseTransitions(app) >= 1U,
            "Wave 56 NPC discrete shot burst transitions into visual reload pose outside TacticalWorldSnapshot");

        // Verify alive buckets (including Reloading bucket 5) stay strictly isolated from Downed (4).
        if (const auto b2s = Access::NonSandboxNpcVariantBucketToSlot(app, 0U); b2s.has_value())
        {
            Check((*b2s)[5U] < 4U && (*b2s)[4U] < 4U,
                "Wave 56 NPC Reloading bucket 5U maps to a valid bounded pose slot");
        }

        // 6-medal CustomIpca Debrief check + optional OPENOMEGA_TEST_W56_DEBRIEF_PNG export seam.
        {
            omega::profiles::CampaignProgress prog_all{};
            for (std::uint16_t m = 0U; m < 18U; ++m)
            {
                prog_all.missions.push_back(omega::profiles::MissionProgressRecord{
                    .mission_slot = m,
                    .status = omega::profiles::MissionProgressStatus::Completed,
                    .best_score = 2000U,
                    .best_time_milliseconds = 160'000U,
                    .checkpoint_mask = 0x7U,
                });
            }
            Access::SeedCampaignSummaryForTest(app, prog_all);
            Check(Access::SeedNonSandboxSixMedalSessionStatsForTest(app),
                "Wave 56 seeds 6-medal tactical mission world stats via RestoreCheckpoint cleanly");
            Access::TriggerNonSandboxDebrief(app);
            Check(Access::RefreshDebriefDirect(app),
                "Wave 56 6-medal CustomIpca Debrief refreshes cleanly");
            const auto debrief_6_span = Access::PcDebriefPixels(app);
            const std::vector<std::uint8_t> debrief_6(
                debrief_6_span.begin(), debrief_6_span.end());
            const auto png_6 = omega::asset::ExportRgba8ToPng(
                640U, 448U, std::span<const std::uint8_t>{debrief_6});
            Check(debrief_6.size() == 640U * 448U * 4U && png_6.has_value() &&
                      omega::asset::ValidatePngContainer(*png_6).has_value(),
                "Wave 56 6-medal CustomIpca Debrief exports and validates cleanly as PNG");
            if (png_6.has_value())
            {
                std::string out_env_val;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
                if (const char* const out_env = std::getenv("OPENOMEGA_TEST_W56_DEBRIEF_PNG");
                    out_env != nullptr && *out_env != '\0')
                {
                    out_env_val = out_env;
                }
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
                if (!out_env_val.empty())
                {
                    const std::filesystem::path out_path(out_env_val);
                    std::error_code dir_ec;
                    if (out_path.has_parent_path())
                        std::filesystem::create_directories(out_path.parent_path(), dir_ec);
                    Check(WriteFileBytes(out_path, *png_6),
                        "Wave 56 writes optional OPENOMEGA_TEST_W56_DEBRIEF_PNG capture cleanly");
                }
            }
        }

        Access::ReleaseDiagnosticScene(app);
        Check(!Access::HasCaptionStripTexture(app) &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "Wave 56 non-sandbox test tears down with 0 GPU mesh or caption leaks");
    }
}

void TestWave57PauseLoadoutModifyAndCommandCenterRanksParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave55_parity_root";
    omega::runtime::RuntimeSettings w57_settings = settings;
    w57_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w57_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
    w57_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    const ScopedWindowFocusLossDisabled focus_guard;

    // 1. Pause Loadout EQSETUP <-> EQMODIFY toggle on R (kSandboxReloadAction).
    {
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(),
            "Wave 57 resolves mounted MINSK startup cleanly");
        if (!started || !cfg)
            return;

        auto created = Access::CreateNonSandbox(
            std::move(*cfg), w57_settings, std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, std::nullopt);
        Check(created.has_value(), "Wave 57 non-sandbox app creates cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 57 enters DiagnosticPlay cleanly");

        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        const auto tap_zero_sim = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
        return app.Run(1).has_value();
    };
    const auto capture_pause = [&]() {
        const auto sp = Access::PcPauseMenuPixels(app);
        return std::vector<std::uint8_t>(sp.begin(), sp.end());
    };

    // Install synthetic clean-room disc sub-view bundles for Pause Loadout (EQSETUP/EQMODIFY)
    // and Command Center Medals/Ranks (MEDALS/RANKS).
    Access::InstallVanillaDiscSubViewBundleForTest(app,
        omega::content::RetailUiScreenKey::EquipSetup, MakeSyntheticVanillaFontTitleBundle());
    Access::InstallVanillaDiscSubViewBundleForTest(app,
        omega::content::RetailUiScreenKey::EquipModify, MakeSyntheticVanillaFontTitleBundle());
    Access::InstallVanillaDiscSubViewBundleForTest(app,
        omega::content::RetailUiScreenKey::Medals, MakeSyntheticVanillaFontTitleBundle());
    Access::InstallVanillaDiscSubViewBundleForTest(app,
        omega::content::RetailUiScreenKey::Ranks, MakeSyntheticVanillaFontTitleBundle());

    // 1. Pause Loadout EQSETUP <-> EQMODIFY toggle on R (kSandboxReloadAction).
    Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open() &&
              Access::PauseMenuDossierTab(app) == 0U &&
              !Access::PauseMenuLoadoutModifySubview(app),
        "Wave 57 P opens Pause Menu on Tab 0 with loadout_modify_subview=false");
    Check(tap_zero_sim(SDL_SCANCODE_R) && !Access::PauseMenuLoadoutModifySubview(app),
        "Wave 57 R is a no-op on Pause Tab 0 (Objectives)");
    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
              tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
              Access::PauseMenuDossierTab(app) == 2U &&
              !Access::PauseMenuLoadoutModifySubview(app),
        "Wave 57 navigates to Pause Tab 2 (Loadout EQSETUP)");
    const auto px_eqsetup = capture_pause();

    Check(tap_zero_sim(SDL_SCANCODE_R) && Access::PauseMenuLoadoutModifySubview(app),
        "Wave 57 R toggles Pause Loadout EQSETUP -> EQMODIFY");
    const auto px_eqmodify = capture_pause();
    Check(!px_eqsetup.empty() && px_eqmodify.size() == px_eqsetup.size() &&
              px_eqmodify != px_eqsetup,
        "Wave 57 Pause Loadout EQMODIFY renders distinct .GUN tuning telemetry pixels");

    Check(tap_zero_sim(SDL_SCANCODE_R) && !Access::PauseMenuLoadoutModifySubview(app),
        "Wave 57 second R toggles Pause Loadout EQMODIFY -> EQSETUP");
    const auto px_eqsetup_back = capture_pause();
    Check(px_eqsetup_back == px_eqsetup,
        "Wave 57 toggling back to EQSETUP reproduces exact baseline pixels");

    // Switching tab away from Loadout resets loadout_modify_subview to false.
    Check(tap_zero_sim(SDL_SCANCODE_R) && Access::PauseMenuLoadoutModifySubview(app) &&
              tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
              Access::PauseMenuDossierTab(app) == 3U &&
              !Access::PauseMenuLoadoutModifySubview(app),
        "Wave 57 leaving Pause Loadout tab automatically resets loadout_modify_subview");
    Check(tap_zero_sim(SDL_SCANCODE_P) && !app.pause_menu_open(),
        "Wave 57 P closes Pause Menu cleanly");
    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 57 Part 1 Pause Loadout Modify tears down with 0 GPU mesh or caption leaks");
    }

    // 2. Command Center Medals tab MEDALS <-> RANKS toggle on R (kSandboxReloadAction).
    {
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        omega::persistence::SaveDatabaseLimits cc_limits{};
        cc_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        auto cc_persistence = omega::app::NativePersistence::Bootstrap(
            work_dir / "wave57_cc_persistence_db", cc_limits);
        auto started_cc = omega::runtime::StartContent(opts);
        auto cfg_cc = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(cc_persistence.has_value() && started_cc.has_value() && cfg_cc.has_value(),
            "Wave 57 Part 2 Command Center persistence + content + config bootstrap cleanly");
        if (!cc_persistence || !started_cc || !cfg_cc)
            return;

        auto created_cc = Access::CreateNonSandbox(
            std::move(*cfg_cc), w57_settings, std::move(*started_cc), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, std::nullopt,
            std::make_unique<omega::app::NativePersistence>(std::move(*cc_persistence)));
        Check(created_cc.has_value(), "Wave 57 Part 2 Command Center app creates cleanly");
        if (!created_cc)
            return;

        auto app_cc = std::move(*created_cc);
        Access::InstallRetailBundleForTest(app_cc,
            omega::content::FrontEndScreenKey::Title, MakeSyntheticVanillaFontTitleBundle());
        Access::InstallVanillaDiscSubViewBundleForTest(app_cc,
            omega::content::RetailUiScreenKey::Medals, MakeSyntheticVanillaFontTitleBundle());
        Access::InstallVanillaDiscSubViewBundleForTest(app_cc,
            omega::content::RetailUiScreenKey::Ranks, MakeSyntheticVanillaFontTitleBundle());
        const auto p1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::CreateFirstProfile});
        const auto p2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::SetActiveProfile,
            .profile_slot = omega::app::FrontEndProfileSlot::First});
        const auto c1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
        const auto c2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::SetActiveCharacter,
            .character_slot = omega::app::FrontEndCharacterSlot::First});
        Check(p1.has_value() && p2.has_value() && c1.has_value() && c2.has_value(),
            "Wave 57 Part 2 confirms profile + character cleanly");

        const auto tap_cc = [&](const SDL_Scancode code) {
            if (!PushKey(code, true) || !PushKey(code, false))
                return false;
            Access::SetNextRunElapsedOverride(app_cc, std::chrono::nanoseconds{0});
            return app_cc.Run(1).has_value();
        };

        Access::SetFrontEndModeForTest(app_cc, omega::app::FrontEndMode::BriefingRoom);
        Check(app_cc.Run(1).has_value() && app_cc.vanilla_command_center_active() &&
                  app_cc.command_center_sub_view_tab() ==
                      omega::gameplay::CommandCenterSubViewTab::Hub &&
                  !app_cc.command_center_show_ranks(),
            "Wave 57 enters BriefingRoom on Hub with command_center_show_ranks=false");
        Check(tap_cc(SDL_SCANCODE_R) && !app_cc.command_center_show_ranks(),
            "Wave 57 R is a no-op on Command Center Hub tab");

        Check(tap_cc(SDL_SCANCODE_D) && tap_cc(SDL_SCANCODE_D) &&
                  app_cc.command_center_sub_view_tab() ==
                      omega::gameplay::CommandCenterSubViewTab::Medals &&
                  !app_cc.command_center_show_ranks(),
            "Wave 57 steps Command Center Hub -> Briefing -> Medals cleanly");
        const auto cc_medals_span = Access::VanillaCommandCenterPixels(app_cc);
        const std::vector<std::uint8_t> cc_medals_px(
            cc_medals_span.begin(), cc_medals_span.end());

        Check(tap_cc(SDL_SCANCODE_R) && app_cc.command_center_show_ranks(),
            "Wave 57 R toggles Command Center Medals -> Ranks ladder (RANKS.HOG)");
        const auto cc_ranks_span = Access::VanillaCommandCenterPixels(app_cc);
        const std::vector<std::uint8_t> cc_ranks_px(cc_ranks_span.begin(), cc_ranks_span.end());
        Check(!cc_medals_px.empty() && cc_ranks_px.size() == cc_medals_px.size() &&
                  cc_ranks_px != cc_medals_px,
            "Wave 57 Command Center Ranks ladder invalidates FNV-1a dirty hash and renders distinct 8-tier rows");

        // Verify IpcaPreviewPanel (CustomIpca TacticalBriefing) dirty hash also reflects show_ranks.
        app_cc.ToggleUiThemeLive(); // CustomIpca
        Access::SetIpcaPreviewModeForTest(
            app_cc, omega::app::OmegaApp::IpcaPreviewViewMode::TacticalBriefing);
        Check(Access::RefreshIpcaPreviewDirectForTest(app_cc),
            "Wave 57 CustomIpca TacticalBriefing preview builds on Ranks view");
        const auto ipca_ranks_span = Access::IpcaPreviewPixels(app_cc);
        const std::vector<std::byte> ipca_ranks(ipca_ranks_span.begin(), ipca_ranks_span.end());
        app_cc.ToggleCommandCenterRanksViewLive(); // back to Medals
        Check(!app_cc.command_center_show_ranks() &&
                  Access::RefreshIpcaPreviewDirectForTest(app_cc),
            "Wave 57 CustomIpca TacticalBriefing preview refreshes back to Medals view");
        const auto ipca_medals_span = Access::IpcaPreviewPixels(app_cc);
        const std::vector<std::byte> ipca_medals(
            ipca_medals_span.begin(), ipca_medals_span.end());
        Check(!ipca_ranks.empty() && ipca_medals.size() == ipca_ranks.size() &&
                  ipca_medals != ipca_ranks,
            "Wave 57 IpcaPreviewPanel dirty hash and sub_view_tab_hint update between RANKS and MEDALS");

        // Leaving BriefingRoom resets both command_center_sub_view_tab and command_center_show_ranks.
        app_cc.ToggleCommandCenterRanksViewLive();
        Check(app_cc.command_center_show_ranks(), "Wave 57 re-enables Ranks view before exit check");
        Access::SetIpcaPreviewModeForTest(
            app_cc, omega::app::OmegaApp::IpcaPreviewViewMode::None);
        Access::SetFrontEndModeForTest(app_cc, omega::app::FrontEndMode::Title);
        Check(app_cc.Run(1).has_value() &&
                  app_cc.command_center_sub_view_tab() ==
                      omega::gameplay::CommandCenterSubViewTab::Hub &&
                  !app_cc.command_center_show_ranks(),
            "Wave 57 exiting BriefingRoom to Title resets both sub_view_tab and show_ranks");

        Access::ReleaseDiagnosticScene(app_cc);
        Check(!Access::HasCaptionStripTexture(app_cc) &&
                  Access::HostMeshSnapshot(app_cc).resident_slots == 0U,
            "Wave 57 Part 2 Command Center tears down with 0 GPU mesh or caption leaks");
    }
}

void TestWave58PauseSlotPreviewAndCommandCenterTelemetryParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave55_parity_root";
    omega::runtime::RuntimeSettings w58_settings = settings;
    w58_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w58_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
    w58_settings.accessibility.audio_cue_captions = true;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    const ScopedWindowFocusLossDisabled focus_guard;

    // 1. Pause Loadout Q/E read-only weapon slot preview (0->1->2->0) without mutating live slot.
    {
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(),
            "Wave 58 resolves mounted MINSK startup cleanly");
        if (!started || !cfg)
            return;

        auto created = Access::CreateNonSandbox(
            std::move(*cfg), w58_settings, std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, std::nullopt);
        Check(created.has_value(), "Wave 58 non-sandbox app creates cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 58 enters DiagnosticPlay cleanly");

        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        const auto tap_zero_sim = [&](const SDL_Scancode code) {
            if (!PushKey(code, true) || !PushKey(code, false))
                return false;
            Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
            return app.Run(1).has_value();
        };
        const auto capture_pause = [&]() {
            const auto sp = Access::PcPauseMenuPixels(app);
            return std::vector<std::uint8_t>(sp.begin(), sp.end());
        };

        Access::InstallVanillaDiscSubViewBundleForTest(app,
            omega::content::RetailUiScreenKey::EquipSetup, MakeSyntheticVanillaFontTitleBundle());
        Access::InstallVanillaDiscSubViewBundleForTest(app,
            omega::content::RetailUiScreenKey::EquipModify, MakeSyntheticVanillaFontTitleBundle());

        Check(Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
            "Wave 58 starts with Primary live loadout slot");
        Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open() &&
                  Access::PauseMenuDossierTab(app) == 0U &&
                  !Access::PauseMenuLoadoutPreviewSlot(app).has_value(),
            "Wave 58 P opens Pause Menu on Tab 0 with empty loadout_preview_slot");
        Check(tap_zero_sim(SDL_SCANCODE_E) && tap_zero_sim(SDL_SCANCODE_Q) &&
                  !Access::PauseMenuLoadoutPreviewSlot(app).has_value(),
            "Wave 58 Q/E are no-ops on Pause Tab 0 (Objectives)");

        Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
                  tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
                  Access::PauseMenuDossierTab(app) == 2U,
            "Wave 58 navigates to Pause Tab 2 (Loadout EQSETUP)");
        const auto px_slot0 = capture_pause();

        Check(tap_zero_sim(SDL_SCANCODE_E) &&
                  Access::PauseMenuLoadoutPreviewSlot(app) ==
                      std::optional<std::uint8_t>{std::uint8_t{1U}} &&
                  Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
            "Wave 58 E steps Loadout preview 0->1 (SIDEARM) without mutating live loadout slot");
        const auto px_slot1 = capture_pause();
        Check(!px_slot0.empty() && px_slot1.size() == px_slot0.size() && px_slot1 != px_slot0,
            "Wave 58 Loadout preview slot 1 renders distinct SIDEARM telemetry");

        Check(tap_zero_sim(SDL_SCANCODE_E) &&
                  Access::PauseMenuLoadoutPreviewSlot(app) ==
                      std::optional<std::uint8_t>{std::uint8_t{2U}} &&
                  Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
            "Wave 58 E steps Loadout preview 1->2 (GADGET) without mutating live loadout slot");
        const auto px_slot2 = capture_pause();
        Check(px_slot2 != px_slot1 && px_slot2 != px_slot0,
            "Wave 58 Loadout preview slot 2 renders distinct GADGET telemetry");

        Check(tap_zero_sim(SDL_SCANCODE_E) &&
                  Access::PauseMenuLoadoutPreviewSlot(app) ==
                      std::optional<std::uint8_t>{std::uint8_t{0U}} &&
                  capture_pause() == px_slot0,
            "Wave 58 E wraps Loadout preview 2->0 reproducing baseline PRIMARY pixels");
        Check(tap_zero_sim(SDL_SCANCODE_Q) &&
                  Access::PauseMenuLoadoutPreviewSlot(app) ==
                      std::optional<std::uint8_t>{std::uint8_t{2U}} &&
                  capture_pause() == px_slot2,
            "Wave 58 Q wraps Loadout preview backward 0->2 reproducing GADGET pixels");

        // R toggles EQMODIFY while preserving preview slot; E steps inside EQMODIFY cleanly.
        Check(tap_zero_sim(SDL_SCANCODE_R) && Access::PauseMenuLoadoutModifySubview(app) &&
                  Access::PauseMenuLoadoutPreviewSlot(app) ==
                      std::optional<std::uint8_t>{std::uint8_t{2U}},
            "Wave 58 R toggles EQMODIFY while preserving preview slot 2");
        const auto px_mod_slot2 = capture_pause();
        Check(tap_zero_sim(SDL_SCANCODE_E) &&
                  Access::PauseMenuLoadoutPreviewSlot(app) ==
                      std::optional<std::uint8_t>{std::uint8_t{0U}} &&
                  Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
            "Wave 58 E cycles EQMODIFY preview slot 2->0 without mutating live loadout");
        const auto px_mod_slot0 = capture_pause();
        Check(px_mod_slot0 != px_mod_slot2 && px_mod_slot2 != px_slot2,
            "Wave 58 EQMODIFY reflects per-slot stats and real spread cleanly");

        // Leaving Loadout tab resets both loadout_preview_slot and loadout_modify_subview.
        Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
                  Access::PauseMenuDossierTab(app) == 3U &&
                  !Access::PauseMenuLoadoutPreviewSlot(app).has_value() &&
                  !Access::PauseMenuLoadoutModifySubview(app),
            "Wave 58 leaving Pause Loadout resets both loadout_preview_slot and loadout_modify_subview");

        Check(tap_zero_sim(SDL_SCANCODE_P) && !app.pause_menu_open(),
            "Wave 58 P closes Pause Menu cleanly");
        Access::ReleaseDiagnosticScene(app);
        Check(!Access::HasCaptionStripTexture(app) &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "Wave 58 Part 1 tears down with 0 GPU mesh or caption leaks");
    }

    // 2. Command Center BRIEFING.HOG & DOSSIERS.HOG live campaign telemetry & dirty hashes.
    {
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        omega::persistence::SaveDatabaseLimits cc_limits{};
        cc_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        auto cc_persistence = omega::app::NativePersistence::Bootstrap(
            work_dir / "wave58_cc_persistence_db", cc_limits);
        auto started_cc = omega::runtime::StartContent(opts);
        auto cfg_cc = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(cc_persistence.has_value() && started_cc.has_value() && cfg_cc.has_value(),
            "Wave 58 Part 2 Command Center persistence + content + config bootstrap cleanly");
        if (!cc_persistence || !started_cc || !cfg_cc)
            return;

        auto created_cc = Access::CreateNonSandbox(
            std::move(*cfg_cc), w58_settings, std::move(*started_cc), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, std::nullopt,
            std::make_unique<omega::app::NativePersistence>(std::move(*cc_persistence)));
        Check(created_cc.has_value(), "Wave 58 Part 2 Command Center app creates cleanly");
        if (!created_cc)
            return;

        auto app_cc = std::move(*created_cc);
        Access::InstallRetailBundleForTest(app_cc,
            omega::content::FrontEndScreenKey::Title, MakeSyntheticVanillaFontTitleBundle());
        Access::InstallVanillaDiscSubViewBundleForTest(app_cc,
            omega::content::RetailUiScreenKey::Briefing, MakeSyntheticVanillaFontTitleBundle());
        Access::InstallVanillaDiscSubViewBundleForTest(app_cc,
            omega::content::RetailUiScreenKey::Dossiers, MakeSyntheticVanillaFontTitleBundle());
        const auto p1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::CreateFirstProfile});
        const auto p2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::SetActiveProfile,
            .profile_slot = omega::app::FrontEndProfileSlot::First});
        const auto c1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
        const auto c2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::SetActiveCharacter,
            .character_slot = omega::app::FrontEndCharacterSlot::First});
        Check(p1.has_value() && p2.has_value() && c1.has_value() && c2.has_value(),
            "Wave 58 Part 2 confirms profile + character cleanly");

        const auto capture_cc = [&]() {
            const auto sp = Access::VanillaCommandCenterPixels(app_cc);
            return std::vector<std::uint8_t>(sp.begin(), sp.end());
        };

        Access::SetFrontEndModeForTest(app_cc, omega::app::FrontEndMode::BriefingRoom);
        Check(app_cc.Run(1).has_value() && app_cc.vanilla_command_center_active(),
            "Wave 58 enters BriefingRoom cleanly");
        app_cc.StepCommandCenterSubViewTabLive(1); // Hub -> Briefing
        Check(app_cc.command_center_sub_view_tab() ==
                  omega::gameplay::CommandCenterSubViewTab::Briefing,
            "Wave 58 activates Command Center Briefing sub-view");
        const auto brief_empty = capture_cc();

        const auto* const active_scene = app_cc.briefing_room_session().selected_scene();
        const std::uint16_t active_slot =
            (active_scene != nullptr) ? active_scene->mission_slot : std::uint16_t{0U};

        omega::profiles::CampaignProgress prog_v1{};
        prog_v1.missions.push_back(omega::profiles::MissionProgressRecord{
            .mission_slot = active_slot,
            .status = omega::profiles::MissionProgressStatus::Completed,
            .best_score = 4250U,
            .best_time_milliseconds = 125'000U,
            .checkpoint_mask = 0x7U,
        });
        Access::SeedCampaignSummaryForTest(app_cc, prog_v1);
        Check(app_cc.Run(1).has_value(),
            "Wave 58 Command Center Briefing refreshes after per-sector progress save");
        const auto brief_v1 = capture_cc();
        Check(!brief_empty.empty() && brief_v1.size() == brief_empty.size() &&
                  brief_v1 != brief_empty,
            "Wave 58 Command Center Briefing renders live MissionProgressRecord telemetry");

        // Mutate ONLY best_score and checkpoint_mask (same completed count) to prove FNV-1a invalidates.
        omega::profiles::CampaignProgress prog_v2 = prog_v1;
        prog_v2.missions[0U].best_score = 9999U;
        prog_v2.missions[0U].checkpoint_mask = 0x1FU;
        Access::SeedCampaignSummaryForTest(app_cc, prog_v2);
        Check(app_cc.Run(1).has_value(),
            "Wave 58 Command Center Briefing refreshes when score/checkpoints change");
        const auto brief_v2 = capture_cc();
        Check(brief_v2 != brief_v1,
            "Wave 58 Command Center Briefing FNV-1a dirty hash invalidates on per-sector score/checkpoints");

        // Verify IpcaPreviewPanel TacticalBriefing dirty hash also tracks per-sector score/checkpoints.
        Access::SetIpcaPreviewModeForTest(
            app_cc, omega::app::OmegaApp::IpcaPreviewViewMode::TacticalBriefing);
        Check(Access::RefreshIpcaPreviewDirectForTest(app_cc),
            "Wave 58 IpcaPreviewPanel builds VanillaDisc Briefing with v2 sector stats");
        const auto ipca_v2_span = Access::IpcaPreviewPixels(app_cc);
        const std::vector<std::byte> ipca_v2(ipca_v2_span.begin(), ipca_v2_span.end());
        Access::SeedCampaignSummaryForTest(app_cc, prog_v1);
        Check(Access::RefreshIpcaPreviewDirectForTest(app_cc),
            "Wave 58 IpcaPreviewPanel refreshes when sector stats revert to v1");
        const auto ipca_v1_span = Access::IpcaPreviewPixels(app_cc);
        const std::vector<std::byte> ipca_v1(ipca_v1_span.begin(), ipca_v1_span.end());
        Check(!ipca_v2.empty() && ipca_v1.size() == ipca_v2.size() && ipca_v1 != ipca_v2,
            "Wave 58 IpcaPreviewPanel FNV-1a dirty hash invalidates on per-sector score/checkpoints");
        Access::SetIpcaPreviewModeForTest(
            app_cc, omega::app::OmegaApp::IpcaPreviewViewMode::None);

        // Verify Dossier sub-view renders career objectives/checkpoints/score/play time & invalidates.
        app_cc.StepCommandCenterSubViewTabLive(2); // Briefing -> Medals -> Dossier
        Check(app_cc.command_center_sub_view_tab() ==
                  omega::gameplay::CommandCenterSubViewTab::Dossier &&
                  app_cc.Run(1).has_value(),
            "Wave 58 activates Command Center Dossier sub-view");
        const auto dossier_v1 = capture_cc();
        omega::profiles::CampaignProgress prog_v3 = prog_v2;
        prog_v3.missions[0U].best_time_milliseconds = 240'000U;
        prog_v3.missions[0U].checkpoint_mask = 0xFFU;
        Access::SeedCampaignSummaryForTest(app_cc, prog_v3);
        Check(app_cc.Run(1).has_value(),
            "Wave 58 Command Center Dossier refreshes when career totals change");
        const auto dossier_v3 = capture_cc();
        Check(!dossier_v1.empty() && dossier_v3.size() == dossier_v1.size() &&
                  dossier_v3 != dossier_v1,
            "Wave 58 Command Center Dossier renders career telemetry and invalidates FNV-1a dirty hash");

        Access::ReleaseDiagnosticScene(app_cc);
        Check(!Access::HasCaptionStripTexture(app_cc) &&
                  Access::HostMeshSnapshot(app_cc).resident_slots == 0U,
            "Wave 58 Part 2 tears down with 0 GPU mesh or caption leaks");
    }
}

void TestWave59CustomIpcaLoadoutEqModifyAndCommandCenterSubViewsParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    // 1. ParseIpcaPreviewViewSpec accepts movie_browser alias + Wave 59 sub-state tokens.
    {
        using Mode = omega::app::OmegaApp::IpcaPreviewViewMode;
        Check(omega::app::OmegaApp::ParseIpcaPreviewViewSpec("movie_browser") == Mode::Movies &&
                  omega::app::OmegaApp::ParseIpcaPreviewViewSpec("MOVIE-BROWSER") == Mode::Movies &&
                  omega::app::OmegaApp::ParseIpcaPreviewViewSpec("movies") == Mode::Movies &&
                  omega::app::OmegaApp::ParseIpcaPreviewViewSpec("pause_loadout") ==
                      Mode::PauseLoadout &&
                  omega::app::OmegaApp::ParseIpcaPreviewViewSpec("pause-eqmodify") ==
                      Mode::PauseEqModify &&
                  omega::app::OmegaApp::ParseIpcaPreviewViewSpec("briefing_sub") ==
                      Mode::BriefingSub &&
                  omega::app::OmegaApp::ParseIpcaPreviewViewSpec("briefing_medals") ==
                      Mode::BriefingMedals &&
                  omega::app::OmegaApp::ParseIpcaPreviewViewSpec("briefing_ranks") ==
                      Mode::BriefingRanks &&
                  omega::app::OmegaApp::ParseIpcaPreviewViewSpec("briefing_dossier") ==
                      Mode::BriefingDossier,
            "Wave 59 ParseIpcaPreviewViewSpec parses movie_browser alias and pause/briefing sub-state tokens");
    }

    const std::filesystem::path root = work_dir / "wave55_parity_root";
    omega::runtime::RuntimeSettings w59_settings = settings;
    w59_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w59_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w59_settings.accessibility.audio_cue_captions = true;
    w59_settings.accessibility.high_contrast_hud = false;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    const ScopedWindowFocusLossDisabled focus_guard;

    // 2. CustomIpca + WCAG Pause 3:LOADOUT Q/E [PREVIEW] + R EQMODIFY without mutating live slot.
    {
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(),
            "Wave 59 Part 2 resolves mounted MINSK startup cleanly");
        if (!started || !cfg)
            return;

        auto created = Access::CreateNonSandbox(
            std::move(*cfg), w59_settings, std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, std::nullopt);
        Check(created.has_value(), "Wave 59 CustomIpca non-sandbox app creates cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 59 CustomIpca enters DiagnosticPlay cleanly");

        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        const auto tap_zero_sim = [&](const SDL_Scancode code) {
            if (!PushKey(code, true) || !PushKey(code, false))
                return false;
            Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
            return app.Run(1).has_value();
        };
        const auto capture_pause = [&]() {
            const auto sp = Access::PcPauseMenuPixels(app);
            return std::vector<std::uint8_t>(sp.begin(), sp.end());
        };

        Check(Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
            "Wave 59 CustomIpca starts with live Primary loadout slot");
        Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open() &&
                  tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
                  tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
                  Access::PauseMenuDossierTab(app) == 2U,
            "Wave 59 CustomIpca opens Pause Menu on Tab 2 (Loadout)");
        const auto px_custom_slot0 = capture_pause();

        Check(tap_zero_sim(SDL_SCANCODE_E) &&
                  Access::PauseMenuLoadoutPreviewSlot(app) ==
                      std::optional<std::uint8_t>{std::uint8_t{1U}} &&
                  Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
            "Wave 59 CustomIpca E previews SIDEARM without mutating live active_slot");
        const auto px_custom_slot1 = capture_pause();
        Check(!px_custom_slot0.empty() && px_custom_slot1.size() == px_custom_slot0.size() &&
                  px_custom_slot1 != px_custom_slot0,
            "Wave 59 CustomIpca Loadout [PREVIEW] slot 1 renders distinct pixels");

        Check(tap_zero_sim(SDL_SCANCODE_R) && Access::PauseMenuLoadoutModifySubview(app),
            "Wave 59 CustomIpca R toggles EQMODIFY sub-view cleanly");
        const auto px_custom_eqmod_slot1 = capture_pause();
        Check(px_custom_eqmod_slot1 != px_custom_slot1,
            "Wave 59 CustomIpca EQMODIFY renders distinct barrel/spread/curve telemetry");

        Check(tap_zero_sim(SDL_SCANCODE_E) && tap_zero_sim(SDL_SCANCODE_E) &&
                  Access::PauseMenuLoadoutPreviewSlot(app) ==
                      std::optional<std::uint8_t>{std::uint8_t{0U}} &&
                  Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
            "Wave 59 CustomIpca E wraps EQMODIFY preview back to slot 0 without mutating live slot");
        const auto px_custom_eqmod_slot0 = capture_pause();
        Check(px_custom_eqmod_slot0 != px_custom_eqmod_slot1 &&
                  px_custom_eqmod_slot0 != px_custom_slot0,
            "Wave 59 CustomIpca EQMODIFY slot 0 renders distinct ballistics vs slot 1 and EQSETUP");

        // Toggle WCAG high-contrast live and verify FNV-1a dirty hash refreshes immediately.
        omega::runtime::AccessibilitySettings wcag = w59_settings.accessibility;
        wcag.high_contrast_hud = true;
        Access::ApplyAccessibilityLiveForTest(app, wcag);
        const auto px_wcag_eqmod = capture_pause();
        Check(px_wcag_eqmod != px_custom_eqmod_slot0,
            "Wave 59 WCAG high-contrast Pause EQMODIFY refreshes via FNV-1a dirty hash");
        Check(tap_zero_sim(SDL_SCANCODE_R) && !Access::PauseMenuLoadoutModifySubview(app),
            "Wave 59 WCAG R returns from EQMODIFY to EQSETUP");
        const auto px_wcag_eqsetup = capture_pause();
        Check(px_wcag_eqsetup != px_wcag_eqmod,
            "Wave 59 WCAG Pause EQSETUP differs distinctly from EQMODIFY");

        Check(tap_zero_sim(SDL_SCANCODE_P) && !app.pause_menu_open(),
            "Wave 59 CustomIpca/WCAG Pause closes cleanly");
        Access::ReleaseDiagnosticScene(app);
        Check(!Access::HasCaptionStripTexture(app) &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "Wave 59 Part 2 tears down with 0 GPU mesh or caption leaks");
    }

    // 3. CustomIpca + WCAG Command Center 4-tab sub-views + Hub 0-texture residency + preview tokens.
    {
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        omega::persistence::SaveDatabaseLimits cc_limits{};
        cc_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        auto cc_persistence = omega::app::NativePersistence::Bootstrap(
            work_dir / "wave59_cc_persistence_db", cc_limits);
        auto started_cc = omega::runtime::StartContent(opts);
        auto cfg_cc = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(cc_persistence.has_value() && started_cc.has_value() && cfg_cc.has_value(),
            "Wave 59 Part 3 Command Center persistence + content + config bootstrap cleanly");
        if (!cc_persistence || !started_cc || !cfg_cc)
            return;

        auto created_cc = Access::CreateNonSandbox(
            std::move(*cfg_cc), w59_settings, std::move(*started_cc), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, std::nullopt,
            std::make_unique<omega::app::NativePersistence>(std::move(*cc_persistence)));
        Check(created_cc.has_value(), "Wave 59 Part 3 CustomIpca Command Center app creates cleanly");
        if (!created_cc)
            return;

        auto app_cc = std::move(*created_cc);
        const auto p1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::CreateFirstProfile});
        const auto p2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::SetActiveProfile,
            .profile_slot = omega::app::FrontEndProfileSlot::First});
        const auto c1 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
        const auto c2 = Access::ApplyCommand(app_cc, omega::app::FrontEndCommand{
            .type = omega::app::FrontEndCommandType::SetActiveCharacter,
            .character_slot = omega::app::FrontEndCharacterSlot::First});
        Check(p1.has_value() && p2.has_value() && c1.has_value() && c2.has_value(),
            "Wave 59 Part 3 confirms profile + character cleanly");

        const auto capture_cc = [&]() {
            const auto sp = Access::VanillaCommandCenterPixels(app_cc);
            return std::vector<std::uint8_t>(sp.begin(), sp.end());
        };
        const std::size_t tex_slots_before =
            Access::HostGpuSnapshot(app_cc).textures.resident_slots;

        Access::SetFrontEndModeForTest(app_cc, omega::app::FrontEndMode::BriefingRoom);
        Check(app_cc.Run(1).has_value() &&
                  !app_cc.command_center_panel_active() &&
                  Access::HostGpuSnapshot(app_cc).textures.resident_slots == tex_slots_before,
            "Wave 59 CustomIpca BriefingRoom Hub allocates 0 extra GPU textures");

        app_cc.StepCommandCenterSubViewTabLive(1); // Hub -> Briefing
        Check(app_cc.command_center_sub_view_tab() ==
                  omega::gameplay::CommandCenterSubViewTab::Briefing &&
                  app_cc.command_center_panel_active() &&
                  &Access::ActiveFrontEndDrawList(app_cc) ==
                      Access::VanillaCommandCenterDrawListAddr(app_cc) &&
                  Access::HostGpuSnapshot(app_cc).textures.resident_slots ==
                      tex_slots_before + 1U,
            "Wave 59 CustomIpca Briefing sub-view activates live 960x540 Command Center panel");
        const auto px_brief_empty = capture_cc();

        const auto* const active_scene = app_cc.briefing_room_session().selected_scene();
        const std::uint16_t active_slot =
            (active_scene != nullptr) ? active_scene->mission_slot : std::uint16_t{0U};
        omega::profiles::CampaignProgress prog{};
        prog.missions.push_back(omega::profiles::MissionProgressRecord{
            .mission_slot = active_slot,
            .status = omega::profiles::MissionProgressStatus::Completed,
            .best_score = 7150U,
            .best_time_milliseconds = 98'000U,
            .checkpoint_mask = 0xFU,
        });
        Access::SeedCampaignSummaryForTest(app_cc, prog);
        Check(app_cc.Run(1).has_value(), "Wave 59 CustomIpca Briefing refreshes after progress update");
        const auto px_brief_seeded = capture_cc();
        Check(!px_brief_empty.empty() && px_brief_seeded.size() == px_brief_empty.size() &&
                  px_brief_seeded != px_brief_empty,
            "Wave 59 CustomIpca Briefing sub-view renders live per-sector telemetry");

        app_cc.StepCommandCenterSubViewTabLive(1); // Briefing -> Medals
        const auto px_medals = capture_cc();
        Check(app_cc.command_center_sub_view_tab() ==
                  omega::gameplay::CommandCenterSubViewTab::Medals &&
                  px_medals != px_brief_seeded,
            "Wave 59 CustomIpca Medals sub-view renders distinct medal card");

        app_cc.ToggleCommandCenterRanksViewLive(); // Medals -> Ranks
        const auto px_ranks = capture_cc();
        Check(app_cc.command_center_show_ranks() && px_ranks != px_medals,
            "Wave 59 CustomIpca R toggles Ranks R1..R8 ladder cleanly");

        app_cc.StepCommandCenterSubViewTabLive(1); // Medals -> Dossier
        const auto px_dossier = capture_cc();
        Check(app_cc.command_center_sub_view_tab() ==
                  omega::gameplay::CommandCenterSubViewTab::Dossier &&
                  px_dossier != px_ranks && px_dossier != px_medals,
            "Wave 59 CustomIpca Dossier sub-view renders distinct career totals");

        // Toggle WCAG high-contrast live on Command Center Dossier and verify 0 texture leaks.
        omega::runtime::AccessibilitySettings wcag_cc = w59_settings.accessibility;
        wcag_cc.high_contrast_hud = true;
        Access::ApplyAccessibilityLiveForTest(app_cc, wcag_cc);
        const auto px_dossier_wcag = capture_cc();
        Check(app_cc.command_center_panel_active() &&
                  px_dossier_wcag != px_dossier &&
                  Access::HostGpuSnapshot(app_cc).textures.resident_slots ==
                      tex_slots_before + 1U,
            "Wave 59 WCAG Command Center Dossier re-renders with high-contrast palette and 0 leaks");

        wcag_cc.high_contrast_hud = false;
        Access::ApplyAccessibilityLiveForTest(app_cc, wcag_cc);
        app_cc.StepCommandCenterSubViewTabLive(1); // Dossier -> Hub
        Check(app_cc.command_center_sub_view_tab() ==
                  omega::gameplay::CommandCenterSubViewTab::Hub &&
                  !app_cc.command_center_panel_active() &&
                  Access::HostGpuSnapshot(app_cc).textures.resident_slots == tex_slots_before,
            "Wave 59 returning to CustomIpca Hub releases live Command Center texture with 0 leaks");

        // Verify new briefing preview tokens render distinct sub-views cleanly.
        const auto capture_preview = [&](const omega::app::OmegaApp::IpcaPreviewViewMode m) {
            Access::SetIpcaPreviewModeForTest(app_cc, m);
            Check(Access::RefreshIpcaPreviewDirectForTest(app_cc),
                "Wave 59 briefing preview token refreshes cleanly");
            const auto sp = Access::IpcaPreviewPixels(app_cc);
            return std::vector<std::byte>(sp.begin(), sp.end());
        };
        const auto prev_sub = capture_preview(omega::app::OmegaApp::IpcaPreviewViewMode::BriefingSub);
        const auto prev_medals =
            capture_preview(omega::app::OmegaApp::IpcaPreviewViewMode::BriefingMedals);
        const auto prev_ranks =
            capture_preview(omega::app::OmegaApp::IpcaPreviewViewMode::BriefingRanks);
        const auto prev_dossier =
            capture_preview(omega::app::OmegaApp::IpcaPreviewViewMode::BriefingDossier);
        Check(!prev_sub.empty() && prev_sub != prev_medals && prev_medals != prev_ranks &&
                  prev_ranks != prev_dossier && prev_dossier != prev_sub,
            "Wave 59 briefing_sub/briefing_medals/briefing_ranks/briefing_dossier preview tokens render distinct frames");

        Access::SetIpcaPreviewModeForTest(
            app_cc, omega::app::OmegaApp::IpcaPreviewViewMode::None);
        const bool preview_after_clear = Access::RefreshIpcaPreviewDirectForTest(app_cc);
        Check(!preview_after_clear && !app_cc.ipca_preview_panel_active() &&
                  Access::HostGpuSnapshot(app_cc).textures.resident_slots == tex_slots_before,
            "Wave 59 clearing preview mode releases preview texture with 0 leaks");

        Access::ReleaseDiagnosticScene(app_cc);
        Check(!Access::HasCaptionStripTexture(app_cc) &&
                  Access::HostMeshSnapshot(app_cc).resident_slots == 0U,
            "Wave 59 Part 3 tears down with 0 GPU mesh or caption leaks");
    }
}

void TestWave60CodexNonSandboxCameraGroundR3AndMouseUiParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave55_parity_root";
    omega::runtime::RuntimeSettings w60_settings = settings;
    w60_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w60_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w60_settings.accessibility.audio_cue_captions = true;
    w60_settings.accessibility.high_contrast_hud = false;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    const ScopedWindowFocusLossDisabled focus_guard;

    // 1. Track A (visual-BVH follow-camera occlusion + cutout_fade gating) &
    //    Track D (letterbox-aware mouse click routing for Pause, SaveSlots, and Debrief).
    {
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(),
            "Wave 60 Part 1 resolves mounted MINSK startup cleanly");
        if (!started || !cfg)
            return;

        auto created = Access::CreateNonSandbox(
            std::move(*cfg), w60_settings, std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, work_dir / "wave60_mouse_bindings.cfg");
        Check(created.has_value(), "Wave 60 Track A/D non-sandbox app creates cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 60 Track A/D enters DiagnosticPlay cleanly");
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        const auto step_zero = [&]() {
            Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
            return app.Run(1).has_value();
        };
        const auto tap_key = [&](const SDL_Scancode code) {
            if (!PushKey(code, true) || !PushKey(code, false))
                return false;
            return step_zero();
        };

        // --- Track A: visual-only VUM wall shortens arm + cutout_fade gated by IsCutout & follow mode ---
        Access::ClearCameraGeometryForTest(app);
        Check(step_zero(), "Wave 60 Track A baseline follow-camera frame runs");
        const float dist_unoccluded = Access::ActiveCameraDistanceToNonSandboxPlayer(app);
        Check(dist_unoccluded > 6.5F,
            "Wave 60 Track A unoccluded non-sandbox follow camera sits at full third-person arm distance");

        Check(Access::InstallWave60VisualCameraWallAndCutoutForTest(app) && step_zero(),
            "Wave 60 Track A installs visual-only VUM wall and cutout texture slot cleanly");
        const float dist_occluded = Access::ActiveCameraDistanceToNonSandboxPlayer(app);
        Check(dist_occluded > 3.5F && dist_occluded < dist_unoccluded - 1.5F,
            "Wave 60 Track A visual-BVH ShortenArm pulls follow camera forward in front of visual-only wall");

        const auto player_pos = Access::NonSandboxPlayerPosition(app);
        const auto& follow_cmds = Access::ActiveMeshDrawList(app).commands();
        const bool has_cutout_cmd = !follow_cmds.empty();
        Check(has_cutout_cmd &&
                  follow_cmds[0U].cutout_fade.radius == 4.0F &&
                  std::fabs(follow_cmds[0U].cutout_fade.center.x - player_pos.x) < 1.0e-3F &&
                  std::fabs(follow_cmds[0U].cutout_fade.center.y - player_pos.y) < 1.0e-3F &&
                  std::fabs(follow_cmds[0U].cutout_fade.center.z - player_pos.z) < 1.0e-3F,
            "Wave 60 Track A sets cutout_fade radius=4.0 centered on player for cutout material in follow mode");

        // Unconditionally prove opaque (non-cutout) material slot leaves cutout_fade at 0.0F, then restore slot 1.
        Check(Access::SetNonSandboxEnvironmentTextureSlotForTest(app, 0U, 0U) && step_zero() &&
                  !Access::ActiveMeshDrawList(app).commands().empty() &&
                  Access::ActiveMeshDrawList(app).commands()[0U].cutout_fade.radius == 0.0F,
            "Wave 60 Track A leaves cutout_fade disabled (0.0) on opaque non-cutout material");
        Check(Access::SetNonSandboxEnvironmentTextureSlotForTest(app, 0U, 1U) && step_zero() &&
                  !Access::ActiveMeshDrawList(app).commands().empty() &&
                  Access::ActiveMeshDrawList(app).commands()[0U].cutout_fade.radius == 4.0F,
            "Wave 60 Track A re-enables cutout_fade (4.0) when slot 0 is restored to cutout material");

        Check(Access::CycleNonSandboxPopCameraForTest(app) &&
                  Access::NonSandboxActivePopCameraIndex(app).has_value(),
            "Wave 60 Track A switches into F11 POP CAM preset cleanly");
        const auto& pop_cmds = Access::ActiveMeshDrawList(app).commands();
        Check(!pop_cmds.empty() && pop_cmds[0U].cutout_fade.radius == 0.0F,
            "Wave 60 Track A disables foreground cutout_fade (0.0) in F11 POP CAM preset");

        Access::ClearNonSandboxPopCameraIndexForTest(app);
        Check(step_zero() && !Access::ActiveMeshDrawList(app).commands().empty() &&
                  Access::ActiveMeshDrawList(app).commands()[0U].cutout_fade.radius == 4.0F,
            "Wave 60 Track A restores foreground cutout_fade (4.0) when returning to follow mode");

        // --- Track D: Letterbox-aware mouse click routing for Pause, SaveSlots, and Debrief ---
        struct ActiveWindowMetrics final
        {
            SDL_WindowID id = 0U;
            int win_w = 0;
            int win_h = 0;
            int pix_w = 0;
            int pix_h = 0;
        };
        ActiveWindowMetrics win{};
        {
            int count = 0;
            SDL_Window** windows = SDL_GetWindows(&count);
            if (windows != nullptr)
            {
                for (int i = 0; i < count; ++i)
                {
                    if (windows[i] == nullptr)
                        continue;
                    const SDL_WindowID wid = SDL_GetWindowID(windows[i]);
                    int lw = 0;
                    int lh = 0;
                    int pw = 0;
                    int ph = 0;
                    if (wid != 0U && SDL_GetWindowSize(windows[i], &lw, &lh) &&
                        SDL_GetWindowSizeInPixels(windows[i], &pw, &ph) &&
                        lw > 0 && lh > 0 && pw > 0 && ph > 0)
                    {
                        win = ActiveWindowMetrics{wid, lw, lh, pw, ph};
                        break;
                    }
                }
                SDL_free(windows);
            }
        }
        Check(win.id != 0U, "Wave 60 Track D resolves active SDL window geometry for mouse clicks");
        const auto click_panel_640x448 = [&](const float panel_x, const float panel_y) {
            if (win.id == 0U)
                return false;
            const auto plan = omega::runtime::PlanTextureBlit(
                {0U, 0U, 640U, 448U},
                {0U, 0U, omega::runtime::kNormalizedRenderExtent,
                    omega::runtime::kNormalizedRenderExtent},
                omega::runtime::RenderTextureFitMode::Contain,
                static_cast<std::uint32_t>(win.pix_w),
                static_cast<std::uint32_t>(win.pix_h));
            if (!plan)
                return false;
            const double dest_x = plan->destination.left +
                (static_cast<double>(panel_x) / 640.0) *
                    (plan->destination.right - plan->destination.left);
            const double dest_y = plan->destination.top +
                (static_cast<double>(panel_y) / 448.0) *
                    (plan->destination.bottom - plan->destination.top);
            const float wx = static_cast<float>(
                dest_x * static_cast<double>(win.win_w) / static_cast<double>(win.pix_w));
            const float wy = static_cast<float>(
                dest_y * static_cast<double>(win.win_h) / static_cast<double>(win.pix_h));
            SDL_Event down{};
            down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
            down.button.windowID = win.id;
            down.button.button = SDL_BUTTON_LEFT;
            down.button.down = true;
            down.button.x = wx;
            down.button.y = wy;
            SDL_Event up{};
            up.type = SDL_EVENT_MOUSE_BUTTON_UP;
            up.button.windowID = win.id;
            up.button.button = SDL_BUTTON_LEFT;
            up.button.down = false;
            up.button.x = wx;
            up.button.y = wy;
            if (!SDL_PushEvent(&down) || !SDL_PushEvent(&up))
                return false;
            return step_zero();
        };

        // 1) PcPauseMenu mouse clicks: DossierTab -> Loadout Next/Prev -> EQMODIFY -> SaveLoad
        // OpenPauseMenu() issues RequestControlReset() so held gameplay fire/move inputs do not
        // leak into the opening frame; step one settle frame before injecting modal clicks.
        Check(tap_key(SDL_SCANCODE_P) && app.pause_menu_open() && step_zero(),
            "Wave 60 Track D opens CustomIpca Pause Menu cleanly");
        Check(click_panel_640x448(493.0F, 88.0F) && Access::PauseMenuDossierTab(app) == 2U,
            "Wave 60 Track D clicking Pause Tab 2 switches dossier to Loadout");
        Check(click_panel_640x448(423.0F, 376.0F) &&
                  Access::PauseMenuLoadoutPreviewSlot(app) ==
                      std::optional<std::uint8_t>{std::uint8_t{1U}} &&
                  Access::NonSandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
            "Wave 60 Track D clicking Loadout Next previews slot 1 without mutating live slot");
        Check(click_panel_640x448(388.0F, 376.0F) &&
                  Access::PauseMenuLoadoutPreviewSlot(app) ==
                      std::optional<std::uint8_t>{std::uint8_t{0U}},
            "Wave 60 Track D clicking Loadout Prev returns preview to slot 0");
        Check(click_panel_640x448(500.0F, 376.0F) && Access::PauseMenuLoadoutModifySubview(app),
            "Wave 60 Track D clicking EQMODIFY toggles Loadout modify sub-view");
        Check(click_panel_640x448(120.0F, 169.0F) && !app.pause_menu_open() &&
                  app.save_slots_panel_open(),
            "Wave 60 Track D clicking Pause MainOption 2 (SaveLoad) opens Save Slots modal");

        // 2) PcSaveSlots mouse clicks: SlotRow 2 + AgentBadge body cycle + Esc close
        Check(Access::PcSaveSlotsSelectedSlot(app) == 0U &&
                  click_panel_640x448(320.0F, 170.0F) &&
                  Access::PcSaveSlotsSelectedSlot(app) == 2U,
            "Wave 60 Track D clicking Save Slots row 2 selects slot 2");
        const std::uint32_t variant_before = app.active_agent_variant_index();
        Check(click_panel_640x448(546.0F, 33.0F) &&
                  app.active_agent_variant_index() != variant_before,
            "Wave 60 Track D clicking Save Slots AgentBadge cycles active agent variant live");
        Check(tap_key(SDL_SCANCODE_ESCAPE) && !app.save_slots_panel_open(),
            "Wave 60 Track D Esc closes Save Slots modal cleanly");

        // 3) PcDebrief mouse clicks: TabObjectives -> TabSummary -> ReturnBriefing
        Access::TriggerNonSandboxDebrief(app);
        Check(Access::RefreshDebriefDirect(app) && app.non_sandbox_debrief_open() &&
                  app.pc_debrief_panel_active() &&
                  Access::NonSandboxDebriefTab(app) == omega::gameplay::DebriefTab::Completed,
            "Wave 60 Track D opens non-sandbox Debrief on Completed summary tab");
        Check(click_panel_640x448(562.0F, 56.0F) &&
                  Access::NonSandboxDebriefTab(app) == omega::gameplay::DebriefTab::Failed &&
                  app.non_sandbox_debrief_open(),
            "Wave 60 Track D clicking Debrief Objectives tab switches to Failed without exiting");
        Check(click_panel_640x448(463.0F, 56.0F) &&
                  Access::NonSandboxDebriefTab(app) == omega::gameplay::DebriefTab::Completed &&
                  app.non_sandbox_debrief_open(),
            "Wave 60 Track D clicking Debrief Summary tab returns to Completed cleanly");

        const bool has_next_mission = Access::NonSandboxAvailableLevelCount(app) > 1U;
        std::optional<float> return_briefing_x{};
        for (float probe_x = 40.0F; probe_x <= 600.0F; probe_x += 4.0F)
        {
            if (omega::app::PcDebriefHitAt(probe_x, 390.0F, has_next_mission, false).kind ==
                omega::app::PcDebriefHitKind::ReturnBriefing)
            {
                return_briefing_x = probe_x;
                break;
            }
        }
        Check(return_briefing_x.has_value(),
            "Wave 60 Track D locates ReturnBriefing footer pill via PcDebriefHitAt");
        if (return_briefing_x.has_value())
        {
            Check(click_panel_640x448(*return_briefing_x, 390.0F) &&
                      !app.non_sandbox_debrief_open() && !app.pc_debrief_panel_active(),
                "Wave 60 Track D clicking Debrief ReturnBriefing closes Debrief and exits play");
        }

        Access::ReleaseDiagnosticScene(app);
        Check(!Access::HasCaptionStripTexture(app) &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "Wave 60 Part 1 tears down with 0 GPU mesh or caption leaks");
    }

    // 2. Track C: Non-sandbox unbound R3 controller checkpoint prompt (pause, Save, Load, Cancel, Focus-Loss).
    {
        omega::test::VirtualPadFixture pad;
        Check(pad.initialized && pad.id != 0U,
            "Wave 60 Track C isolated virtual gamepad initializes cleanly");
        if (pad.initialized && pad.id != 0U)
        {
            auto started = omega::runtime::StartContent(opts);
            auto cfg = omega::runtime::ParseConfigText(
                "log.minimum_severity=warning\ninput.gamepad_enabled=true\n");
            Check(started.has_value() && cfg.has_value(),
                "Wave 60 Track C resolves mounted MINSK with gamepad enabled");
            if (started && cfg)
            {
                omega::runtime::RuntimeSettings r3_settings = w60_settings;
                r3_settings.gamepad_enabled = true;
                auto created = Access::CreateNonSandbox(
                    std::move(*cfg), r3_settings, std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    {}, std::nullopt, work_dir / "wave60_r3_bindings.cfg");
                Check(created.has_value(), "Wave 60 Track C non-sandbox app creates cleanly");
                if (created)
                {
                    auto app = std::move(*created);
                    Check(SDL_GetGamepadFromID(pad.id) != nullptr &&
                              app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay)
                                  .has_value(),
                        "Wave 60 Track C owns primary virtual gamepad in DiagnosticPlay");
                    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

                    const auto step_ms = [&](const int ms) {
                        Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{ms});
                        return app.Run(1).has_value();
                    };
                    const auto push_pad = [&](const SDL_GamepadButton btn, const bool down) {
                        SDL_Event ev{};
                        ev.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
                        ev.gbutton.which = pad.id;
                        ev.gbutton.button = static_cast<Uint8>(btn);
                        ev.gbutton.down = down;
                        return SDL_PushEvent(&ev);
                    };
                    const auto tap_pad = [&](const SDL_GamepadButton btn, const int ms = 0) {
                        return push_pad(btn, true) && step_ms(ms) &&
                            push_pad(btn, false) && step_ms(0);
                    };

                    Check(step_ms(50) && Access::NonSandboxMissionElapsedMs(app) > 0U &&
                              app.enhanced_hud_active(),
                        "Wave 60 Track C non-sandbox mission clock advances with Enhanced HUD active before R3 prompt");

                    // Open R3 prompt and verify simulation freezes + Enhanced HUD yields to prompt strip.
                    Check(tap_pad(SDL_GAMEPAD_BUTTON_RIGHT_STICK, 50) &&
                              Access::NonSandboxCheckpointPromptOpen(app) &&
                              !app.enhanced_hud_active(),
                        "Wave 60 Track C unbound R3 opens non-sandbox checkpoint prompt and hides Enhanced HUD");
                    const std::uint32_t paused_elapsed = Access::NonSandboxMissionElapsedMs(app);
                    Check(step_ms(50) && step_ms(50) &&
                              Access::NonSandboxCheckpointPromptOpen(app) &&
                              !app.enhanced_hud_active() &&
                              Access::NonSandboxMissionElapsedMs(app) == paused_elapsed,
                        "Wave 60 Track C non-sandbox simulation remains paused while R3 prompt is open");

                    // South saves checkpoint, closes prompt, and restores Enhanced HUD.
                    Check(tap_pad(SDL_GAMEPAD_BUTTON_SOUTH) &&
                              !Access::NonSandboxCheckpointPromptOpen(app) &&
                              app.enhanced_hud_active() &&
                              Access::NonSandboxCheckpointCaptures(app) == 1U,
                        "Wave 60 Track C South saves non-sandbox checkpoint, closes prompt, and restores Enhanced HUD");

                    // Advance clock + inject transient muzzle flash, then restore via R3 -> West.
                    Check(step_ms(100) && Access::NonSandboxMissionElapsedMs(app) > paused_elapsed,
                        "Wave 60 Track C simulation resumes after prompt closes");
                    Access::SetNonSandboxMuzzleFlashForTest(app, 0.25F);
                    Check(Access::NonSandboxMuzzleFlashRemainingSeconds(app) > 0.0F,
                        "Wave 60 Track C transient muzzle flash is active prior to West load");
                    Check(tap_pad(SDL_GAMEPAD_BUTTON_RIGHT_STICK) &&
                              Access::NonSandboxCheckpointPromptOpen(app) &&
                              tap_pad(SDL_GAMEPAD_BUTTON_WEST) &&
                              !Access::NonSandboxCheckpointPromptOpen(app) &&
                              Access::NonSandboxCheckpointRestores(app) == 1U &&
                              Access::NonSandboxMissionElapsedMs(app) == paused_elapsed &&
                              Access::NonSandboxMuzzleFlashRemainingSeconds(app) == 0.0F,
                        "Wave 60 Track C R3+West restores checkpoint via FinalizeNonSandboxCheckpointRestore and clears transient VFX");

                    // East cancels without saving or restoring.
                    Check(tap_pad(SDL_GAMEPAD_BUTTON_RIGHT_STICK) &&
                              Access::NonSandboxCheckpointPromptOpen(app) &&
                              tap_pad(SDL_GAMEPAD_BUTTON_EAST) &&
                              !Access::NonSandboxCheckpointPromptOpen(app) &&
                              Access::NonSandboxCheckpointCaptures(app) == 1U &&
                              Access::NonSandboxCheckpointRestores(app) == 1U,
                        "Wave 60 Track C East cancels prompt without mutating checkpoint counts");

                    // Focus loss cancels prompt cleanly.
                    Check(tap_pad(SDL_GAMEPAD_BUTTON_RIGHT_STICK) &&
                              Access::NonSandboxCheckpointPromptOpen(app),
                        "Wave 60 Track C re-opens R3 prompt for focus-loss cancellation test");
                    SDL_SetEventEnabled(SDL_EVENT_WINDOW_FOCUS_LOST, true);
                    SDL_Event focus_lost{};
                    focus_lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
                    const bool focus_pushed = SDL_PushEvent(&focus_lost);
                    const bool focus_stepped = step_ms(0);
                    SDL_SetEventEnabled(SDL_EVENT_WINDOW_FOCUS_LOST, false);
                    Check(focus_pushed && focus_stepped &&
                              !Access::NonSandboxCheckpointPromptOpen(app),
                        "Wave 60 Track C window focus loss cancels open non-sandbox R3 prompt");

                    const auto motion = [](float dx, float dy) {
                        SDL_Event ev{};
                        ev.type = SDL_EVENT_MOUSE_MOTION;
                        ev.motion.xrel = dx;
                        ev.motion.yrel = dy;
                        return SDL_PushEvent(&ev);
                    };
                    const auto axis = [&](SDL_GamepadAxis control, Sint16 value) {
                        SDL_Event ev{};
                        ev.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
                        ev.gaxis.which = pad.id;
                        ev.gaxis.axis = static_cast<Uint8>(control);
                        ev.gaxis.value = value;
                        return SDL_PushEvent(&ev);
                    };
                    const auto stick_y = [&](Sint16 value) {
                        return axis(SDL_GAMEPAD_AXIS_RIGHTY, value);
                    };
                    const auto aim = [&]() { return Access::NonSandboxAimForward(app); };
                    const auto pitch = [&]() {
                        const auto dir = aim();
                        return std::atan2(dir[2], std::hypot(dir[0], dir[1]));
                    };
                    const auto yaw = [&]() {
                        const auto dir = aim();
                        return std::atan2(dir[0], dir[1]);
                    };
                    const auto turn_delta = [&](float from) {
                        return std::remainder(yaw() - from, 6.28318530718F);
                    };
                    const auto neutral = aim();
                    const auto neutral_camera = Access::ActiveSceneCamera(app);
                    Check(motion(23, -42) && step_ms(17) && aim() == neutral,
                        "A free desktop cursor cannot steer mounted aim");
                    Check(PushKey(SDL_SCANCODE_I, true) && step_ms(50) &&
                              PushKey(SDL_SCANCODE_I, false) && step_ms(0) && pitch() > 0.08F,
                        "I raises mounted aim");
                    const auto up_camera = Access::ActiveSceneCamera(app);
                    Check(neutral_camera && up_camera &&
                              up_camera->world_to_view.row_major[10] >
                                  neutral_camera->world_to_view.row_major[10],
                        "The follow camera tilts upward with the shot direction");
                    Check(PushKey(SDL_SCANCODE_F, true) && step_ms(17) &&
                              PushKey(SDL_SCANCODE_F, false) && step_ms(0) &&
                              Access::MountedTracerRises(app),
                        "The mounted tracer follows upward aim");
                    const float raised = pitch();
                    Check(PushKey(SDL_SCANCODE_L, true) && step_ms(34) &&
                              PushKey(SDL_SCANCODE_L, false) && step_ms(0) &&
                              std::fabs(raised - pitch()) < 0.0001F,
                        "Turning preserves vertical aim");
                    Check(stick_y(32767) && step_ms(50) && step_ms(50) && stick_y(0) &&
                              step_ms(0) && pitch() < -0.05F,
                        "Right stick down tilts below level");
                    const float lowered = pitch();
                    Check(stick_y(-32767) && step_ms(34) && stick_y(0) && step_ms(0) &&
                              pitch() > lowered + 0.05F,
                        "Right stick up immediately reverses pitch");
                    const float prior_yaw = yaw();
                    const float prior_pitch = pitch();
                    Check(PushKey(SDL_SCANCODE_T, true) && motion(150, 150) && step_ms(17) &&
                              motion(12, -10) && step_ms(0) && motion(8, -20) && step_ms(50) &&
                              std::fabs(turn_delta(prior_yaw) - 0.07F) < 0.001F &&
                              std::fabs(pitch() - prior_pitch - 0.105F) < 0.001F,
                        "Target drag drops engagement motion and consumes buffered travel once");
                    const auto dragged = aim();
                    Check(PushKey(SDL_SCANCODE_T, false) && motion(25, 25) && step_ms(34) &&
                              aim() == dragged,
                        "Releasing target stops drag without lingering motion");

                    const auto toggle_mouse = [&]() {
                        return PushKey(SDL_SCANCODE_M, true) && step_ms(0) &&
                            PushKey(SDL_SCANCODE_M, false) && step_ms(0);
                    };
                    Check(toggle_mouse() && Access::MountedMouseCaptured(app) &&
                              motion(0, -250) && step_ms(34) && std::fabs(pitch() - 0.60F) < 0.001F,
                        "M enables relative look and large upward motion clamps safely");
                    Check(PushKey(SDL_SCANCODE_K, true) && step_ms(17) &&
                              PushKey(SDL_SCANCODE_K, false) && step_ms(0) && pitch() < 0.59F,
                        "K reverses immediately after reaching the pitch limit");
                    const auto limited = aim();
                    Check(std::fabs(std::hypot(limited[0], limited[1], limited[2]) - 1.0F) < 0.0001F,
                        "Pitched shot direction remains unit length");
                    Check(motion(75, 60) && step_ms(0) && tap_pad(SDL_GAMEPAD_BUTTON_RIGHT_STICK) &&
                              !Access::MountedMouseCaptured(app) &&
                              tap_pad(SDL_GAMEPAD_BUTTON_EAST) && step_ms(34) && aim() == limited,
                        "Checkpoint prompt cancels capture and drops pending mouse travel");
                    Check(toggle_mouse() && Access::MountedMouseCaptured(app),
                        "Relative look can be explicitly re-engaged");
                    SDL_SetEventEnabled(SDL_EVENT_WINDOW_FOCUS_LOST, true);
                    const bool lost = SDL_PushEvent(&focus_lost) && step_ms(17);
                    SDL_SetEventEnabled(SDL_EVENT_WINDOW_FOCUS_LOST, false);
                    Check(lost && !Access::MountedMouseCaptured(app) &&
                              motion(-100, 100) && step_ms(34) && aim() == limited,
                        "Focus loss releases mounted mouse look and ignores subsequent free motion");

                    Check(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0) &&
                              axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0) && step_ms(50),
                        "Release triggers after focus loss");
                    const auto fired_before = app.NonSandboxTracersSpawned();
                    Check(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767) && step_ms(50) &&
                              Access::NonSandboxAimCameraBlend(app) > 0.15F &&
                              !Access::MountedMouseCaptured(app),
                        "Left trigger aims without taking the cursor");
                    Check(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767) && step_ms(34) &&
                              app.NonSandboxTracersSpawned() > fired_before,
                        "Right trigger fires during mounted aim");
                    Check(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0) &&
                              axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0) && step_ms(17),
                        "Mounted trigger controls release");

                    Access::ReleaseDiagnosticScene(app);
                    Check(!Access::HasCaptionStripTexture(app) &&
                              Access::HostMeshSnapshot(app).resident_slots == 0U,
                        "Wave 60 Part 2 tears down with 0 GPU mesh or caption leaks");
                }
            }
        }
    }
}

void TestWave61NonSandboxLevelDetailsAndIndexedAudioPreviewParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path src_root = work_dir / "wave55_parity_root";
    const std::filesystem::path root = work_dir / "wave61_details_root";
    {
        std::error_code copy_ec;
        std::filesystem::remove_all(root, copy_ec);
        copy_ec.clear();
        std::filesystem::copy(src_root, root,
            std::filesystem::copy_options::recursive |
                std::filesystem::copy_options::overwrite_existing,
            copy_ec);
        Check(!copy_ec &&
                  WriteFileBytes(root / "GAMEDATA" / "MINSK" / "SOUND0.VAG",
                      MakeSyntheticShortVag(0x12U, 4U)) &&
                  WriteFileBytes(root / "GAMEDATA" / "MINSK" / "SOUND1.VAG",
                      MakeSyntheticShortVag(0x34U, 4U)),
            "Wave 61 isolated MINSK fixture with 2 short .VAG clips creates cleanly");
        if (copy_ec)
            return;
    }

    omega::runtime::RuntimeSettings w61_settings = settings;
    w61_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w61_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w61_settings.accessibility.audio_cue_captions = true;
    w61_settings.accessibility.high_contrast_hud = false;

    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    const ScopedWindowFocusLossDisabled focus_guard;

    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(),
        "Wave 61 resolves mounted MINSK startup cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w61_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, work_dir / "wave61_bindings.cfg");
    Check(created.has_value(), "Wave 61 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 61 enters DiagnosticPlay cleanly");
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    const auto step_ms = [&](const int ms) {
        Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{ms});
        return app.Run(1).has_value();
    };
    const auto tap_key = [&](const SDL_Scancode code, const int ms = 0) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        return step_ms(ms);
    };

    // Resolve active SDL window geometry for letterboxed LevelDetailsView mouse clicks.
    struct ActiveWindowMetrics final
    {
        SDL_WindowID id = 0U;
        int win_w = 0;
        int win_h = 0;
        int pix_w = 0;
        int pix_h = 0;
    };
    ActiveWindowMetrics win{};
    {
        int count = 0;
        SDL_Window** windows = SDL_GetWindows(&count);
        if (windows != nullptr)
        {
            for (int i = 0; i < count; ++i)
            {
                if (windows[i] == nullptr)
                    continue;
                const SDL_WindowID wid = SDL_GetWindowID(windows[i]);
                int lw = 0;
                int lh = 0;
                int pw = 0;
                int ph = 0;
                if (wid != 0U && SDL_GetWindowSize(windows[i], &lw, &lh) &&
                    SDL_GetWindowSizeInPixels(windows[i], &pw, &ph) &&
                    lw > 0 && lh > 0 && pw > 0 && ph > 0)
                {
                    win = ActiveWindowMetrics{wid, lw, lh, pw, ph};
                    break;
                }
            }
            SDL_free(windows);
        }
    }
    Check(win.id != 0U, "Wave 61 resolves active SDL window geometry for details mouse clicks");
    const auto click_panel_640x448 = [&](const float panel_x, const float panel_y) {
        if (win.id == 0U)
            return false;
        const auto plan = omega::runtime::PlanTextureBlit(
            {0U, 0U, 640U, 448U},
            {0U, 0U, omega::runtime::kNormalizedRenderExtent,
                omega::runtime::kNormalizedRenderExtent},
            omega::runtime::RenderTextureFitMode::Contain,
            static_cast<std::uint32_t>(win.pix_w),
            static_cast<std::uint32_t>(win.pix_h));
        if (!plan)
            return false;
        const double dest_x = plan->destination.left +
            (static_cast<double>(panel_x) / 640.0) *
                (plan->destination.right - plan->destination.left);
        const double dest_y = plan->destination.top +
            (static_cast<double>(panel_y) / 448.0) *
                (plan->destination.bottom - plan->destination.top);
        const float wx = static_cast<float>(
            dest_x * static_cast<double>(win.win_w) / static_cast<double>(win.pix_w));
        const float wy = static_cast<float>(
            dest_y * static_cast<double>(win.win_h) / static_cast<double>(win.pix_h));
        SDL_Event down{};
        down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        down.button.windowID = win.id;
        down.button.button = SDL_BUTTON_LEFT;
        down.button.down = true;
        down.button.x = wx;
        down.button.y = wy;
        SDL_Event up{};
        up.type = SDL_EVENT_MOUSE_BUTTON_UP;
        up.button.windowID = win.id;
        up.button.button = SDL_BUTTON_LEFT;
        up.button.down = false;
        up.button.x = wx;
        up.button.y = wy;
        if (!SDL_PushEvent(&down) || !SDL_PushEvent(&up))
            return false;
        return step_ms(0);
    };

    // 1. Physical F1 opens LevelDetailsView in DiagnosticPlay cleanly.
    Check(step_ms(50) && Access::NonSandboxMissionElapsedMs(app) > 0U &&
              app.enhanced_hud_active() && !app.non_sandbox_level_details_open(),
        "Wave 61 starts in live DiagnosticPlay with Enhanced HUD active");

    const std::size_t tex_before_details = Access::HostGpuSnapshot(app).textures.resident_slots;
    Check(tap_key(SDL_SCANCODE_F1, 50) && app.non_sandbox_level_details_open() &&
              Access::NonSandboxDetailsTextureValid(app) &&
              !app.enhanced_hud_active() &&
              Access::ActiveMeshDrawList(app).empty() &&
              Access::CurrentFrontEndMode(app) == omega::app::FrontEndMode::DiagnosticPlay &&
              Access::HostGpuSnapshot(app).textures.resident_slots == tex_before_details,
        "Wave 61 F1 opens LevelDetailsView, uploads details texture, hides Enhanced HUD, and suppresses 3D mesh draws");

    const std::uint32_t paused_elapsed = Access::NonSandboxMissionElapsedMs(app);
    Check(step_ms(50) && step_ms(50) && app.non_sandbox_level_details_open() &&
              Access::NonSandboxMissionElapsedMs(app) == paused_elapsed,
        "Wave 61 LevelDetailsView pauses non-sandbox simulation while open");

    const auto* preview = Access::NonSandboxAudioPreview(app);
    Check(preview != nullptr && preview->count >= 2U && preview->selected == 0U &&
              preview->scratch_ordinal == omega::app::LevelAudioPreview::kNone &&
              preview->status == omega::app::LevelAudioStatus::Ready,
        "Wave 61 LevelDetailsView lists >= 2 indexed .VAG clips with 0 eager decode");

    // 2. F3 toggles LOCAL <-> SHARED models without toggling global telemetry HUD or leaking textures.
    Check(!Access::NonSandboxCommonModelsSelected(app) && !app.telemetry_hud_enabled(),
        "Wave 61 LevelDetailsView starts on LOCAL model inventory with telemetry HUD off");
    Check(tap_key(SDL_SCANCODE_F3) && Access::NonSandboxCommonModelsSelected(app) &&
              !app.telemetry_hud_enabled() &&
              Access::HostGpuSnapshot(app).textures.resident_slots == tex_before_details,
        "Wave 61 F3 toggles LevelDetailsView to SHARED models without toggling telemetry HUD or leaking textures");
    Check(tap_key(SDL_SCANCODE_F3) && !Access::NonSandboxCommonModelsSelected(app) &&
              !app.telemetry_hud_enabled(),
        "Wave 61 second F3 returns LevelDetailsView to LOCAL models cleanly");

    // 3. Mouse click on NEXT & PLAY (F5) + keyboard F5 decodes/plays 1 scratch clip without clobbering combat audio.
    const std::uint64_t audio_before = Access::NonSandboxAudioEnqueued(app);
    Check(Access::NonSandboxFireClipResident(app) && Access::NonSandboxAudioAttached(app),
        "Wave 61 combat fire clip is resident and AudioMixStream is attached prior to preview");
    Check(click_panel_640x448(269.0F, 324.0F) && preview != nullptr && preview->selected == 1U &&
              preview->scratch_ordinal == omega::app::LevelAudioPreview::kNone,
        "Wave 61 clicking NEXT selects clip ordinal 1 without eager decode");
    Check(click_panel_640x448(167.0F, 324.0F) && preview != nullptr &&
              preview->status == omega::app::LevelAudioStatus::Queued &&
              preview->scratch_ordinal == 1U &&
              Access::NonSandboxAudioEnqueued(app) == audio_before + 1U &&
              Access::NonSandboxAudioAttached(app) &&
              Access::NonSandboxFireClipResident(app) &&
              Access::HostGpuSnapshot(app).textures.resident_slots == tex_before_details,
        "Wave 61 clicking PLAY (F5) decodes and plays clip 1 via single scratch slot without clobbering combat audio or leaking textures");
    Check(tap_key(SDL_SCANCODE_F5) && app.non_sandbox_level_details_open() &&
              Access::NonSandboxAudioAttached(app) && Access::NonSandboxFireClipResident(app),
        "Wave 61 F5 inside LevelDetailsView stays in details preview (never triggers cooked reload) and keeps combat audio intact");

    // 4. Escape closes LevelDetailsView cleanly back to DiagnosticPlay (NOT BriefingRoom) with 0 leaks.
    Check(tap_key(SDL_SCANCODE_ESCAPE) && !app.non_sandbox_level_details_open() &&
              !Access::NonSandboxDetailsTextureValid(app) &&
              Access::CurrentFrontEndMode(app) == omega::app::FrontEndMode::DiagnosticPlay &&
              app.enhanced_hud_active() && !Access::ActiveMeshDrawList(app).empty() &&
              Access::HostGpuSnapshot(app).textures.resident_slots == tex_before_details,
        "Wave 61 Escape closes LevelDetailsView back to DiagnosticPlay, restores Enhanced HUD, and releases details texture with 0 leaks");

    // 5. F1 re-open + F1 close also restores cleanly with 0 leaks.
    Check(tap_key(SDL_SCANCODE_F1) && app.non_sandbox_level_details_open() &&
              Access::NonSandboxDetailsTextureValid(app) &&
              !app.enhanced_hud_active() &&
              tap_key(SDL_SCANCODE_F1) && !app.non_sandbox_level_details_open() &&
              !Access::NonSandboxDetailsTextureValid(app) &&
              app.enhanced_hud_active() &&
              Access::HostGpuSnapshot(app).textures.resident_slots == tex_before_details,
        "Wave 61 F1 toggles LevelDetailsView open and closed cleanly with 0 texture leaks");

    // 6. MountedCameraGeometry::FarPlane widens projection far plane for distant cameras cleanly.
    Check(Access::InstallWave60VisualCameraWallAndCutoutForTest(app),
        "Wave 61 installs MountedCameraGeometry for FarPlane widening verification");
    const auto p = Access::NonSandboxPlayerPosition(app);
    const omega::asset::Float3IR distant_eye{.x = p.x + 4000.0F, .y = p.y, .z = p.z + 50.0F};
    const auto far_view = omega::runtime::LookAtViewMatrix(
        distant_eye, p, omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F});
    const auto far_proj = omega::runtime::PerspectiveProjection(0.92F, 4.0F / 3.0F, 0.5F, 1500.0F);
    Check(far_view.has_value() && far_proj.has_value(),
        "Wave 61 constructs distant camera matrices cleanly");
    if (far_view && far_proj)
    {
        const omega::asset::SceneCameraIR distant_cam{
            .world_to_view = *far_view,
            .view_to_clip = *far_proj,
        };
        Check(Access::ApplyTexturedLevelSceneCameraForTest(app, distant_cam),
            "Wave 61 ApplyTexturedLevelSceneCamera succeeds for distant camera");
        const double widened_far = Access::ActiveCameraProjectionFarPlane(app);
        Check(widened_far >= 6300.0 && widened_far <= 6500.0,
            "Wave 61 MountedCameraGeometry::FarPlane widens distant camera far plane from 1500 to ~6400");
    }

    // 7. Enter in gameplay exits DiagnosticPlay normally without opening LevelDetailsView.
    Check(tap_key(SDL_SCANCODE_RETURN) && !app.non_sandbox_level_details_open() &&
              Access::CurrentFrontEndMode(app) != omega::app::FrontEndMode::DiagnosticPlay,
        "Wave 61 Enter in gameplay leaves DiagnosticPlay normally without opening LevelDetailsView");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 61 tears down with 0 GPU mesh or caption leaks");
}

void TestWave62SupplyCaseSmoothAimFovHudAndLevelDetailsVanillaParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave61_details_root";
    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    const ScopedWindowFocusLossDisabled focus_guard;

    // 1. Enhanced PC: smooth Aim FOV zoom (standard 0.92->0.72 + Marksman 0.58),
    //    HUD crouch/reload/spread FNV-1a refresh, and LevelDetailsView VanillaDisc + non_sandbox_mode.
    {
        omega::runtime::RuntimeSettings w62_settings = settings;
        w62_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        w62_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
        w62_settings.accessibility.audio_cue_captions = true;
        w62_settings.accessibility.high_contrast_hud = false;

        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(),
            "Wave 62 Part 1 resolves mounted MINSK startup cleanly");
        if (!started || !cfg)
            return;

        auto created = Access::CreateNonSandbox(
            std::move(*cfg), w62_settings, std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, work_dir / "wave62_bindings.cfg");
        Check(created.has_value(), "Wave 62 Part 1 non-sandbox app creates cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 62 Part 1 enters DiagnosticPlay cleanly");
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        const auto step_ms = [&](const int ms) {
            Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{ms});
            return app.Run(1).has_value();
        };
        const auto tap_key = [&](const SDL_Scancode code, const int ms = 0) {
            if (!PushKey(code, true) || !PushKey(code, false))
                return false;
            return step_ms(ms);
        };

        // 1A. Smooth aim_camera_blend FOV zoom (0.92 -> 0.72 standard, 0.58 Marksman)
        //     without mutating TacticalWorldSnapshot, reset to 0.0F on checkpoint restore.
        Check(step_ms(0), "Wave 62 baseline camera frame runs");
        const double base_fov = Access::ActiveCameraVerticalFovRadians(app);
        Check(Access::NonSandboxAimCameraBlend(app) == 0.0F &&
                  base_fov > 0.90 && base_fov < 0.94,
            "Wave 62 starts with aim_camera_blend=0 and 0.92 rad follow-camera FOV");

        const auto snap_before = Access::CaptureNonSandboxWorldSnapshotForTest(app);
        Check(snap_before.has_value() && tap_key(SDL_SCANCODE_F6),
            "Wave 62 captures baseline snapshot and checkpoint prior to Aim zoom");

        Check(PushKey(SDL_SCANCODE_T, true) && step_ms(50),
            "Wave 62 steps 50ms with Aim/Target held");
        const float mid_blend = Access::NonSandboxAimCameraBlend(app);
        const double mid_fov = Access::ActiveCameraVerticalFovRadians(app);
        Check(mid_blend > 0.10F && mid_blend < 0.90F &&
                  mid_fov < base_fov - 0.02 && mid_fov > 0.73,
            "Wave 62 Aim zoom blends aim_camera_blend smoothly between 0.92 and 0.72 rad");

        for (int i = 0; i < 16; ++i)
            Check(step_ms(50), "Wave 62 continues Aim zoom ramp");
        const float full_blend = Access::NonSandboxAimCameraBlend(app);
        const double std_aim_fov = Access::ActiveCameraVerticalFovRadians(app);
        Check(full_blend > 0.95F && std_aim_fov > 0.70 && std_aim_fov < 0.74,
            "Wave 62 standard Aim converges cleanly to ~0.72 rad FOV");

        Access::SetNonSandboxSlotWeaponArchetypeForTest(
            app, 0U, omega::content::WeaponMeshArchetype::Marksman);
        Check(step_ms(20), "Wave 62 steps Marksman Aim frame");
        const double marksman_fov = Access::ActiveCameraVerticalFovRadians(app);
        Check(marksman_fov > 0.56 && marksman_fov < 0.60,
            "Wave 62 Marksman Aim tightens follow-camera FOV to ~0.58 rad");

        Check(PushKey(SDL_SCANCODE_T, false) && step_ms(0),
            "Wave 62 releases Aim key cleanly");
        const auto snap_after_aim = Access::CaptureNonSandboxWorldSnapshotForTest(app);
        Check(snap_before.has_value() && snap_after_aim.has_value() &&
                  snap_after_aim->loadout == snap_before->loadout &&
                  snap_after_aim->character.position.x == snap_before->character.position.x &&
                  snap_after_aim->character.position.y == snap_before->character.position.y,
            "Wave 62 smooth aim_camera_blend never mutates TacticalWorldSnapshot state");
        Check(tap_key(SDL_SCANCODE_F7) &&
                  Access::NonSandboxAimCameraBlend(app) == 0.0F &&
                  Access::ActiveCameraVerticalFovRadians(app) > 0.90,
            "Wave 62 checkpoint restore resets aim_camera_blend=0 and restores 0.92 rad FOV");

        // 1B. Enhanced Tactical HUD crouching/reloading/reload_progress/reticle_spread_px FNV-1a refresh.
        const auto capture_hud = [&]() {
            Access::RefreshEnhancedHudDirect(app);
            const auto sp = Access::EnhancedHudPixels(app);
            return std::vector<std::uint8_t>(sp.begin(), sp.end());
        };
        Access::SetNonSandboxCrouchReloadAndRecoilForTest(app, false, 0.0F, false, 0.0F);
        const auto hud_base = capture_hud();
        Access::SetNonSandboxCrouchReloadAndRecoilForTest(app, true, 0.0F, false, 0.0F);
        const auto hud_crouch = capture_hud();
        Access::SetNonSandboxCrouchReloadAndRecoilForTest(app, true, 1.2F, false, 0.0F);
        const auto hud_reload_early = capture_hud();
        Access::SetNonSandboxCrouchReloadAndRecoilForTest(app, true, 0.35F, false, 0.0F);
        const auto hud_reload_late = capture_hud();
        Access::SetNonSandboxCrouchReloadAndRecoilForTest(app, false, 0.0F, true, 0.0F);
        const auto hud_aim_calm = capture_hud();
        Access::SetNonSandboxCrouchReloadAndRecoilForTest(app, false, 0.0F, true, 0.09F);
        const auto hud_aim_spread = capture_hud();
        Check(!hud_base.empty() &&
                  hud_crouch != hud_base &&
                  hud_reload_early != hud_crouch &&
                  hud_reload_late != hud_reload_early &&
                  hud_aim_spread != hud_aim_calm,
            "Wave 62 Enhanced HUD FNV-1a dirty hash invalidates on crouch, reload, reload progress, and reticle spread");
        Access::SetNonSandboxCrouchReloadAndRecoilForTest(app, false, 0.0F, false, 0.0F);
        Access::RefreshEnhancedHudDirect(app);

        // 1C. LevelDetailsView VanillaDisc theme + non_sandbox_mode + LevelAudioHit alignment.
        Access::SetIpcaPreviewModeForTest(
            app, omega::app::OmegaApp::IpcaPreviewViewMode::LevelDetails);
        Check(Access::RefreshIpcaPreviewDirectForTest(app),
            "Wave 62 LevelDetails preview refreshes in CustomIpca");
        const auto prev_custom_span = Access::IpcaPreviewPixels(app);
        const std::vector<std::byte> prev_custom(prev_custom_span.begin(), prev_custom_span.end());
        app.ToggleUiThemeLive(); // CustomIpca -> VanillaDisc
        Check(Access::RefreshIpcaPreviewDirectForTest(app),
            "Wave 62 LevelDetails preview refreshes in VanillaDisc");
        const auto prev_vanilla_span = Access::IpcaPreviewPixels(app);
        const std::vector<std::byte> prev_vanilla(prev_vanilla_span.begin(), prev_vanilla_span.end());
        Check(!prev_custom.empty() && prev_vanilla.size() == prev_custom.size() &&
                  prev_vanilla != prev_custom,
            "Wave 62 LevelDetails renders distinct VanillaDisc vs CustomIpca theme pixels");
        Access::SetIpcaPreviewModeForTest(app, omega::app::OmegaApp::IpcaPreviewViewMode::None);
        static_cast<void>(Access::RefreshIpcaPreviewDirectForTest(app));

        // Open live non-sandbox LevelDetailsView in VanillaDisc, click NEXT, and close cleanly.
        struct ActiveWindowMetrics final
        {
            SDL_WindowID id = 0U;
            int win_w = 0;
            int win_h = 0;
            int pix_w = 0;
            int pix_h = 0;
        };
        ActiveWindowMetrics win{};
        {
            int count = 0;
            SDL_Window** windows = SDL_GetWindows(&count);
            if (windows != nullptr)
            {
                for (int i = 0; i < count; ++i)
                {
                    if (windows[i] == nullptr)
                        continue;
                    const SDL_WindowID wid = SDL_GetWindowID(windows[i]);
                    int lw = 0;
                    int lh = 0;
                    int pw = 0;
                    int ph = 0;
                    if (wid != 0U && SDL_GetWindowSize(windows[i], &lw, &lh) &&
                        SDL_GetWindowSizeInPixels(windows[i], &pw, &ph) &&
                        lw > 0 && lh > 0 && pw > 0 && ph > 0)
                    {
                        win = ActiveWindowMetrics{wid, lw, lh, pw, ph};
                        break;
                    }
                }
                SDL_free(windows);
            }
        }
        Check(win.id != 0U, "Wave 62 resolves SDL window geometry for VanillaDisc LevelDetails click");
        const auto click_panel_640x448 = [&](const float panel_x, const float panel_y) {
            if (win.id == 0U)
                return false;
            const auto plan = omega::runtime::PlanTextureBlit(
                {0U, 0U, 640U, 448U},
                {0U, 0U, omega::runtime::kNormalizedRenderExtent,
                    omega::runtime::kNormalizedRenderExtent},
                omega::runtime::RenderTextureFitMode::Contain,
                static_cast<std::uint32_t>(win.pix_w),
                static_cast<std::uint32_t>(win.pix_h));
            if (!plan)
                return false;
            const double dest_x = plan->destination.left +
                (static_cast<double>(panel_x) / 640.0) *
                    (plan->destination.right - plan->destination.left);
            const double dest_y = plan->destination.top +
                (static_cast<double>(panel_y) / 448.0) *
                    (plan->destination.bottom - plan->destination.top);
            const float wx = static_cast<float>(
                dest_x * static_cast<double>(win.win_w) / static_cast<double>(win.pix_w));
            const float wy = static_cast<float>(
                dest_y * static_cast<double>(win.win_h) / static_cast<double>(win.pix_h));
            SDL_Event down{};
            down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
            down.button.windowID = win.id;
            down.button.button = SDL_BUTTON_LEFT;
            down.button.down = true;
            down.button.x = wx;
            down.button.y = wy;
            SDL_Event up{};
            up.type = SDL_EVENT_MOUSE_BUTTON_UP;
            up.button.windowID = win.id;
            up.button.button = SDL_BUTTON_LEFT;
            up.button.down = false;
            up.button.x = wx;
            up.button.y = wy;
            if (!SDL_PushEvent(&down) || !SDL_PushEvent(&up))
                return false;
            return step_ms(0);
        };

        const std::size_t tex_before_det = Access::HostGpuSnapshot(app).textures.resident_slots;
        const bool cap_before_det = Access::HasCaptionStripTexture(app);
        Check(tap_key(SDL_SCANCODE_F1) && app.non_sandbox_level_details_open() &&
                  Access::NonSandboxDetailsTextureValid(app),
            "Wave 62 opens live non-sandbox LevelDetailsView in VanillaDisc cleanly");
        const auto* preview = Access::NonSandboxAudioPreview(app);
        Check(preview != nullptr && preview->count >= 2U && preview->selected == 0U &&
                  click_panel_640x448(269.0F, 324.0F) && preview->selected == 1U,
            "Wave 62 VanillaDisc LevelDetailsView preserves 1:1 LevelAudioHit NEXT button click");
        app.ToggleUiThemeLive(); // VanillaDisc -> CustomIpca live while open
        const bool close_ok = app.non_sandbox_level_details_open() &&
            tap_key(SDL_SCANCODE_ESCAPE) && !app.non_sandbox_level_details_open() &&
            !Access::NonSandboxDetailsTextureValid(app);
        const std::size_t expected_tex_after_det =
            tex_before_det + (Access::HasCaptionStripTexture(app) ? 1U : 0U) -
            (cap_before_det ? 1U : 0U);
        Check(close_ok &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == expected_tex_after_det,
            "Wave 62 live theme toggle + Escape close on LevelDetailsView leaks 0 GPU textures");

        Access::ReleaseDiagnosticScene(app);
        Check(!Access::HasCaptionStripTexture(app) &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "Wave 62 Part 1 tears down with 0 GPU mesh or caption leaks");
    }

    // 2. Minimal PS2 Classic (enhanced_lighting=false): beveled supply case mesh uploads
    //    with 0 extra GPU textures and tears down with 0 leaks.
    {
        omega::runtime::RuntimeSettings ps2_settings = settings;
        ps2_settings.graphics = omega::runtime::GraphicsSettings::MakeRetailPs2();
        ps2_settings.accessibility.audio_cue_captions = false;

        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(),
            "Wave 62 Part 2 resolves minimal PS2 Classic MINSK cleanly");
        if (!started || !cfg)
            return;

        auto created = Access::CreateNonSandbox(
            std::move(*cfg), ps2_settings, std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            {}, std::nullopt, work_dir / "wave62_ps2_bindings.cfg");
        Check(created.has_value(), "Wave 62 Part 2 PS2 Classic app creates cleanly");
        if (!created)
            return;

        auto app_ps2 = std::move(*created);
        Check(app_ps2.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 62 Part 2 enters DiagnosticPlay cleanly");
        const std::size_t tex_before = Access::HostGpuSnapshot(app_ps2).textures.resident_slots;
        const std::size_t meshes_before = Access::HostMeshSnapshot(app_ps2).resident_slots;
        Check(Access::EnsureNonSandboxPickupMeshForTest(app_ps2) &&
                  Access::HostGpuSnapshot(app_ps2).textures.resident_slots == tex_before &&
                  Access::HostMeshSnapshot(app_ps2).resident_slots <= meshes_before + 1U,
            "Wave 62 beveled IPCA supply case mesh uploads with 0 extra GPU texture slots in minimal PS2 Classic mode");

        Access::ReleaseDiagnosticScene(app_ps2);
        Check(!Access::HasCaptionStripTexture(app_ps2) &&
                  Access::HostMeshSnapshot(app_ps2).resident_slots == 0U,
            "Wave 62 Part 2 tears down with 0 GPU mesh or caption leaks");
    }
}

void TestWave63SkyOrderHoverPreviewTokensAndGameplayParity(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    using Mode = omega::app::OmegaApp::IpcaPreviewViewMode;
    using CcTab = omega::gameplay::CommandCenterSubViewTab;

    // 1. OPENOMEGA_PREVIEW_IPCA_VIEW tokens for Controls pages 1-4 + CommandCenterTabHitAt.
    Check(omega::app::OmegaApp::ParseIpcaPreviewViewSpec("controls") == Mode::Controls &&
              omega::app::OmegaApp::ParseIpcaPreviewViewSpec("controls_page2") == Mode::ControlsPage2 &&
              omega::app::OmegaApp::ParseIpcaPreviewViewSpec("controls-p2") == Mode::ControlsPage2 &&
              omega::app::OmegaApp::ParseIpcaPreviewViewSpec("controls_page3") == Mode::ControlsPage3 &&
              omega::app::OmegaApp::ParseIpcaPreviewViewSpec("controls-p3") == Mode::ControlsPage3 &&
              omega::app::OmegaApp::ParseIpcaPreviewViewSpec("controls_page4") == Mode::ControlsPage4 &&
              omega::app::OmegaApp::ParseIpcaPreviewViewSpec("controls-p4") == Mode::ControlsPage4 &&
              omega::app::OmegaApp::IsControlsPreviewMode(Mode::ControlsPage2) &&
              omega::app::OmegaApp::ControlsPreviewPageIndex(Mode::Controls) == 0U &&
              omega::app::OmegaApp::ControlsPreviewPageIndex(Mode::ControlsPage2) == 1U &&
              omega::app::OmegaApp::ControlsPreviewPageIndex(Mode::ControlsPage3) == 2U &&
              omega::app::OmegaApp::ControlsPreviewPageIndex(Mode::ControlsPage4) == 3U,
        "Wave 63 ParseIpcaPreviewViewSpec resolves controls_page2..4 and ControlsPreviewPageIndex");

    Check(omega::app::OmegaApp::CommandCenterTabHitAt(560.0, 160.0, false) == CcTab::Hub &&
              omega::app::OmegaApp::CommandCenterTabHitAt(650.0, 160.0, false) == CcTab::Briefing &&
              omega::app::OmegaApp::CommandCenterTabHitAt(740.0, 160.0, false) == CcTab::Medals &&
              omega::app::OmegaApp::CommandCenterTabHitAt(830.0, 160.0, false) == CcTab::Dossier &&
              !omega::app::OmegaApp::CommandCenterTabHitAt(400.0, 160.0, false).has_value() &&
              omega::app::OmegaApp::CommandCenterTabHitAt(40.0, 96.0, true) == CcTab::Hub &&
              omega::app::OmegaApp::CommandCenterTabHitAt(110.0, 96.0, true) == CcTab::Briefing &&
              omega::app::OmegaApp::CommandCenterTabHitAt(180.0, 96.0, true) == CcTab::Medals &&
              omega::app::OmegaApp::CommandCenterTabHitAt(250.0, 96.0, true) == CcTab::Dossier &&
              !omega::app::OmegaApp::CommandCenterTabHitAt(320.0, 96.0, true).has_value(),
        "Wave 63 CommandCenterTabHitAt resolves all 4 tabs in CustomIpca and VanillaDisc layouts");

    // 2. Enhanced PC non-sandbox: frame-0 HUD creation, unlit_sky dome draw ordering,
    //    modal hover dirty-hash + keyboard clear, and Track C weapon-switch / stance parity.
    const std::filesystem::path root = work_dir / "wave61_details_root";
    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "MINSK";
    const ScopedWindowFocusLossDisabled focus_guard;

    omega::runtime::RuntimeSettings w63_settings = settings;
    w63_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w63_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    w63_settings.accessibility.audio_cue_captions = true;
    w63_settings.accessibility.high_contrast_hud = false;

    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(),
        "Wave 63 resolves mounted MINSK startup cleanly");
    if (!started || !cfg)
        return;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w63_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        {}, std::nullopt, work_dir / "wave63_bindings.cfg");
    Check(created.has_value(), "Wave 63 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 63 enters DiagnosticPlay cleanly");
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    // 2A. Frame-0 Enhanced Tactical HUD is initialized immediately on entering DiagnosticPlay
    //     (before any simulation step fires).
    Check(Access::EnhancedHudTextureHandle(app).valid() &&
              !Access::EnhancedHudPixels(app).empty(),
        "Wave 63 initializes Enhanced Tactical HUD immediately on DiagnosticPlay entry");

    // 2B. Enhanced PC sky dome sets unlit_sky=true and sits before AlphaBlend draws.
    {
        const auto cmds = Access::ActiveMeshDrawList(app).commands();
        std::optional<std::size_t> sky_idx;
        std::optional<std::size_t> first_blend_idx;
        for (std::size_t i = 0U; i < cmds.size(); ++i)
        {
            if (cmds[i].unlit_sky)
                sky_idx = i;
            if (!first_blend_idx.has_value() &&
                cmds[i].blend_mode != omega::runtime::RenderMeshBlendMode::OpaqueCutout)
            {
                first_blend_idx = i;
            }
        }
        Check(sky_idx.has_value() &&
                  (!first_blend_idx.has_value() || *sky_idx < *first_blend_idx),
            "Wave 63 Enhanced PC emits unlit_sky dome before AlphaBlend/Additive draws");
        const auto cam_eye = Access::CurrentRenderAtmosphere(app).camera_world_position;
        Check(std::isfinite(cam_eye.x) && std::isfinite(cam_eye.y) && std::isfinite(cam_eye.z) &&
                  cam_eye.z >= 3.4F,
            "Wave 63 open-air follow camera stays at or above chest/shoulder height (>=3.4m) with visual-pocket guard");
    }

    // 2C. Modal hover highlight FNV-1a dirty hashes + zero-leak teardown (Pause, SaveSlots, Debrief).
    const std::size_t tex_before_modals = Access::HostGpuSnapshot(app).textures.resident_slots;
    {
        Check(Access::OpenPauseMenuForTest(app), "Wave 63 opens Pause menu for hover check");
        const auto pause_base_sp = Access::PcPauseMenuPixels(app);
        const std::vector<std::uint8_t> pause_base(pause_base_sp.begin(), pause_base_sp.end());
        Access::SetPauseMenuHoverForTest(
            app, omega::app::PcPauseMenuHitResult{omega::app::PcPauseMenuHitKind::MainOption, 1U});
        Check(Access::RefreshPauseMenuDirectForTest(app),
            "Wave 63 Pause menu refreshes cleanly on hover change");
        const auto pause_hov_sp = Access::PcPauseMenuPixels(app);
        const std::vector<std::uint8_t> pause_hov(pause_hov_sp.begin(), pause_hov_sp.end());
        Check(!pause_base.empty() && pause_hov != pause_base,
            "Wave 63 Pause menu FNV-1a hash updates pixels on MainOption hover");
        Access::SetPauseMenuHoverForTest(app, omega::app::PcPauseMenuHitResult{});
        Check(Access::RefreshPauseMenuDirectForTest(app),
            "Wave 63 Pause menu clears hover cleanly");
        const auto pause_cleared_sp = Access::PcPauseMenuPixels(app);
        Check(std::equal(pause_cleared_sp.begin(), pause_cleared_sp.end(),
                  pause_base.begin(), pause_base.end()),
            "Wave 63 Pause menu hover clear restores bit-exact baseline pixels");
        Access::ClosePauseMenuForTest(app);
        Check(Access::HostGpuSnapshot(app).textures.resident_slots == tex_before_modals,
            "Wave 63 Pause modal hover round-trip leaks 0 GPU textures");
    }
    {
        Check(Access::OpenSaveSlotsForTest(app), "Wave 63 opens SaveSlots for hover check");
        const auto slots_base_sp = Access::PcSaveSlotsPixelsForTest(app);
        const std::vector<std::byte> slots_base(slots_base_sp.begin(), slots_base_sp.end());
        Access::SetSaveSlotsHoverForTest(
            app, omega::app::PcSaveSlotsHitResult{omega::app::PcSaveSlotsHitKind::SlotRow, 2U});
        const auto slots_hov_sp = Access::PcSaveSlotsPixelsForTest(app);
        const std::vector<std::byte> slots_hov(slots_hov_sp.begin(), slots_hov_sp.end());
        Check(!slots_base.empty() && slots_hov != slots_base,
            "Wave 63 SaveSlots updates pixels on SlotRow hover");
        Access::SetSaveSlotsHoverForTest(app, omega::app::PcSaveSlotsHitResult{});
        const auto slots_cleared_sp = Access::PcSaveSlotsPixelsForTest(app);
        Check(std::equal(slots_cleared_sp.begin(), slots_cleared_sp.end(),
                  slots_base.begin(), slots_base.end()),
            "Wave 63 SaveSlots hover clear restores bit-exact baseline pixels");
        Access::CloseSaveSlotsForTest(app);
        Check(Access::HostGpuSnapshot(app).textures.resident_slots == tex_before_modals,
            "Wave 63 SaveSlots modal hover round-trip leaks 0 GPU textures");
    }
    {
        Access::TriggerNonSandboxDebrief(app);
        Check(Access::RefreshDebriefDirect(app), "Wave 63 opens Debrief for hover check");
        const auto deb_base_sp = Access::PcDebriefPixels(app);
        const std::vector<std::uint8_t> deb_base(deb_base_sp.begin(), deb_base_sp.end());
        const omega::app::PreviewPointerSample tab_ptr{
            .position = omega::runtime::PointerPositionQ16{
                .x = static_cast<std::uint32_t>(
                    (550.0 / static_cast<double>(omega::app::kPcDebriefWidth)) *
                    static_cast<double>(omega::runtime::kNormalizedInputExtent)),
                .y = static_cast<std::uint32_t>(
                    (56.0 / static_cast<double>(omega::app::kPcDebriefHeight)) *
                    static_cast<double>(omega::runtime::kNormalizedInputExtent)),
            },
            .width_pixels = omega::app::kPcDebriefWidth,
            .height_pixels = omega::app::kPcDebriefHeight,
            .pressed = false,
        };
        Access::HandleDebriefHoverForTest(app, tab_ptr, /*clear_hover=*/false);
        const auto deb_hov_sp = Access::PcDebriefPixels(app);
        const std::vector<std::uint8_t> deb_hov(deb_hov_sp.begin(), deb_hov_sp.end());
        Check(Access::DebriefHoverForTest(app).kind == omega::app::PcDebriefHitKind::TabObjectives &&
                  !deb_base.empty() && deb_hov != deb_base,
            "Wave 63 Debrief hover hit-tests TabObjectives and updates FNV-1a rendered pixels");
        Access::HandleDebriefHoverForTest(app, std::nullopt, /*clear_hover=*/false);
        Check(Access::DebriefHoverForTest(app).kind == omega::app::PcDebriefHitKind::TabObjectives,
            "Wave 63 Debrief hover persists across stationary-mouse idle frames");
        Access::HandleDebriefHoverForTest(app, std::nullopt, /*clear_hover=*/true);
        const auto deb_cleared_sp = Access::PcDebriefPixels(app);
        Check(Access::DebriefHoverForTest(app).kind == omega::app::PcDebriefHitKind::None &&
                  std::equal(deb_cleared_sp.begin(), deb_cleared_sp.end(),
                      deb_base.begin(), deb_base.end()),
            "Wave 63 Debrief hover clear restores bit-exact baseline pixels");
        Access::ClearNonSandboxDebriefForTest(app);
    }
    Check(Access::HostGpuSnapshot(app).textures.resident_slots == tex_before_modals &&
              Access::EnhancedHudTextureHandle(app).valid(),
        "Wave 63 modal hover round-trip leaks 0 GPU textures");

    // 2D. Track C non-sandbox: WeaponSwitch audio fires ONLY on actual slot change,
    //     and Crouch smoothly lowers camera_stance_height_offset without altering snapshot.
    const auto step_ms = [&](const int ms) {
        Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{ms});
        return app.Run(1).has_value();
    };
    const std::uint64_t audio_before_same = Access::NonSandboxAudioEnqueued(app);
    Check(PushKey(SDL_SCANCODE_1, true) && PushKey(SDL_SCANCODE_1, false) && step_ms(20),
        "Wave 63 taps Primary (1) while Primary is already active");
    const std::uint64_t audio_after_same = Access::NonSandboxAudioEnqueued(app);
    Check(PushKey(SDL_SCANCODE_2, true) && PushKey(SDL_SCANCODE_2, false) && step_ms(20),
        "Wave 63 taps Sidearm (2) to trigger WeaponSwitch cue");
    const std::uint64_t audio_after_switch = Access::NonSandboxAudioEnqueued(app);
    Check(audio_after_same == audio_before_same && audio_after_switch > audio_after_same,
        "Wave 63 non-sandbox emits WeaponSwitch audio ONLY on actual active_slot change");

    Check(PushKey(SDL_SCANCODE_LCTRL, true) && step_ms(50) && step_ms(50) && step_ms(50),
        "Wave 63 steps with Crouch held");
    const float crouched_stance = Access::NonSandboxCameraStanceHeightOffset(app);
    Check(PushKey(SDL_SCANCODE_LCTRL, false) && step_ms(20),
        "Wave 63 releases Crouch cleanly");
    Check(crouched_stance < -0.15F && crouched_stance >= -0.56F,
        "Wave 63 non-sandbox follow camera lowers camera_stance_height_offset smoothly on crouch");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 63 tears down with 0 GPU mesh or caption leaks");
}

void TestWave64FrontEndErgonomicsAudioParityAndDirtyHashes(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    using omega::app::OmegaApp;
    using HitKind = OmegaApp::CommandCenterHitKind;
    using Tab = omega::gameplay::CommandCenterSubViewTab;

    // 1. Pure hit-test contracts: CreateAgent BODY/HEAD pill + turntable rect, and
    //    CommandCenterHitAt across CustomIpca (960x540) and VanillaDisc (640x448).
    Check(OmegaApp::CreateAgentPillHitAt(400.0, 64.0) == 0 &&
              OmegaApp::CreateAgentPillHitAt(540.0, 64.0) == 1 &&
              OmegaApp::CreateAgentPillHitAt(347.9, 64.0) == -1 &&
              OmegaApp::CreateAgentPillHitAt(612.0, 64.0) == -1 &&
              OmegaApp::CreateAgentPillHitAt(480.0, 55.9) == -1 &&
              OmegaApp::CreateAgentPillHitAt(480.0, 76.0) == -1 &&
              OmegaApp::CreateAgentPillHitAt(
                  std::numeric_limits<double>::quiet_NaN(), 64.0) == -1,
        "Wave 64 CreateAgentPillHitAt matches half-open BODY/HEAD pill bounds and rejects NaN");

    Check(OmegaApp::CreateAgentTurntableRectContains(480.0, 200.0) &&
              !OmegaApp::CreateAgentTurntableRectContains(347.9, 200.0) &&
              !OmegaApp::CreateAgentTurntableRectContains(612.0, 200.0) &&
              !OmegaApp::CreateAgentTurntableRectContains(480.0, 75.9) &&
              OmegaApp::CreateAgentTurntableRectContains(480.0, 390.0) &&
              OmegaApp::CreateAgentTurntableRectContains(480.0, 407.9) &&
              !OmegaApp::CreateAgentTurntableRectContains(480.0, 408.0) &&
              !OmegaApp::CreateAgentTurntableRectContains(
                  std::numeric_limits<double>::infinity(), 200.0),
        "Wave 64 CreateAgentTurntableRectContains matches half-open preview rect and rejects Inf");

    // CustomIpca (960x540)
    Check(OmegaApp::CommandCenterHitAt(320.0, 400.0, false, Tab::Hub).kind == HitKind::Deploy &&
              OmegaApp::CommandCenterHitAt(600.0, 400.0, false, Tab::Hub).kind == HitKind::Return &&
              OmegaApp::CommandCenterHitAt(100.0, 270.0, false, Tab::Hub).kind ==
                  HitKind::PrevSector &&
              OmegaApp::CommandCenterHitAt(680.0, 270.0, false, Tab::Hub).kind ==
                  HitKind::NextSector &&
              OmegaApp::CommandCenterHitAt(320.0, 400.0, false, Tab::Briefing).kind ==
                  HitKind::None &&
              OmegaApp::CommandCenterHitAt(600.0, 128.0, false, Tab::Medals).kind ==
                  HitKind::ToggleRanks &&
              OmegaApp::CommandCenterHitAt(600.0, 128.0, false, Tab::Hub).kind == HitKind::None &&
              OmegaApp::CommandCenterHitAt(560.0, 160.0, false, Tab::Briefing).kind ==
                  HitKind::Tab &&
              OmegaApp::CommandCenterHitAt(560.0, 160.0, false, Tab::Briefing).tab == Tab::Hub &&
              OmegaApp::CommandCenterHitAt(
                  std::numeric_limits<double>::quiet_NaN(), 200.0, false, Tab::Hub).kind ==
                  HitKind::None,
        "Wave 64 CommandCenterHitAt covers CustomIpca Hub/Medals/Tab zones and rejects NaN");

    // VanillaDisc (640x448)
    Check(OmegaApp::CommandCenterHitAt(300.0, 145.0, true, Tab::Hub).kind == HitKind::Deploy &&
              OmegaApp::CommandCenterHitAt(300.0, 185.0, true, Tab::Hub).kind ==
                  HitKind::NextSector &&
              OmegaApp::CommandCenterHitAt(300.0, 225.0, true, Tab::Hub).kind ==
                  HitKind::OpenSaves &&
              OmegaApp::CommandCenterHitAt(300.0, 260.0, true, Tab::Hub).kind ==
                  HitKind::OpenOptions &&
              OmegaApp::CommandCenterHitAt(300.0, 335.0, true, Tab::Hub).kind == HitKind::Return &&
              OmegaApp::CommandCenterHitAt(500.0, 68.0, true, Tab::Medals).kind ==
                  HitKind::ToggleRanks &&
              OmegaApp::CommandCenterHitAt(200.0, 416.0, true, Tab::Hub).kind ==
                  HitKind::ToggleTheme &&
              OmegaApp::CommandCenterHitAt(40.0, 98.0, true, Tab::Medals).kind == HitKind::Tab &&
              OmegaApp::CommandCenterHitAt(40.0, 98.0, true, Tab::Medals).tab == Tab::Hub,
        "Wave 64 CommandCenterHitAt covers VanillaDisc 6-row Hub, Medals Ranks, Theme, and Tabs");

    // 2. Non-sandbox Jump & Land audio parity + FNV-1a dirty hashes + zero-leak modal teardown.
    const std::filesystem::path root = work_dir / "wave64_non_sandbox";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "TORONTO1", 2U, true, false),
        "Wave 64 mounted level fixture writes cleanly");
    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "TORONTO1";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(),
        "Wave 64 mounted level startup and config parse succeed");
    if (!started || !cfg)
        return;

    omega::runtime::RuntimeSettings ns_settings = settings;
    ns_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    ns_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    auto created = Access::CreateNonSandbox(std::move(*cfg), ns_settings, std::move(*started));
    Check(created.has_value(), "Wave 64 non-sandbox app creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value() &&
              app.textured_level_scene_active() && Access::HasNonSandboxTacticalRuntime(app),
        "Wave 64 non-sandbox enters DiagnosticPlay cleanly");

    const auto step_ms = [&](const int ms) {
        Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{ms});
        return app.Run(1).has_value();
    };

    // Settle on ground, then trigger Jump (SDL_SCANCODE_SPACE) and step until Land.
    for (int i = 0; i < 6; ++i)
        Check(step_ms(25), "Wave 64 settles player on ground");
    const std::uint64_t audio_before_jump = Access::NonSandboxAudioEnqueued(app);
    const std::uint32_t jumps_before = Access::NonSandboxJumpsPlayed(app);
    const std::uint32_t lands_before = Access::NonSandboxLandsPlayed(app);
    Check(PushKey(SDL_SCANCODE_SPACE, true) && step_ms(25) &&
              PushKey(SDL_SCANCODE_SPACE, false),
        "Wave 64 triggers non-sandbox Space jump");
    const std::uint32_t jumps_after = Access::NonSandboxJumpsPlayed(app);
    for (int i = 0; i < 50 && Access::NonSandboxLandsPlayed(app) == lands_before; ++i)
        Check(step_ms(25), "Wave 64 steps airborne jump arc toward landing");
    const std::uint32_t lands_after = Access::NonSandboxLandsPlayed(app);
    const std::uint64_t audio_after_land = Access::NonSandboxAudioEnqueued(app);
    Check(jumps_after == jumps_before + 1U &&
              lands_after == lands_before + 1U &&
              audio_after_land >= audio_before_jump + 2U,
        "Wave 64 non-sandbox emits Jump and Land combat audio cues across full jump arc");

    // Verify Enhanced HUD FNV-1a dirty hash updates pixels on weapon switch.
    Access::RefreshEnhancedHudDirect(app);
    const auto hud_p_sp = Access::EnhancedHudPixels(app);
    const std::vector<std::uint8_t> hud_primary(hud_p_sp.begin(), hud_p_sp.end());
    Check(PushKey(SDL_SCANCODE_2, true) && PushKey(SDL_SCANCODE_2, false) && step_ms(25),
        "Wave 64 switches weapon slot to Sidearm");
    Access::RefreshEnhancedHudDirect(app);
    const auto hud_s_sp = Access::EnhancedHudPixels(app);
    const std::vector<std::uint8_t> hud_sidearm(hud_s_sp.begin(), hud_s_sp.end());
    Check(!hud_primary.empty() && hud_sidearm != hud_primary,
        "Wave 64 Enhanced HUD FNV-1a dirty hash updates rendered pixels when weapon label changes");

    // Verify ReleaseDiagnosticScene with SaveSlots + Pause open releases cleanly with 0 leaks.
    const std::size_t tex_before_modals = Access::HostGpuSnapshot(app).textures.resident_slots;
    Check(Access::OpenPauseMenuForTest(app), "Wave 64 opens Pause menu before teardown");
    Check(Access::OpenSaveSlotsForTest(app), "Wave 64 opens SaveSlots overlay before teardown");
    Access::ReleaseDiagnosticScene(app);
    Check(!Access::HasCaptionStripTexture(app) &&
              !Access::EnhancedHudTextureHandle(app).valid() &&
              Access::HostMeshSnapshot(app).resident_slots == 0U &&
              Access::HostGpuSnapshot(app).textures.resident_slots < tex_before_modals,
        "Wave 64 ReleaseDiagnosticScene closes SaveSlots/Pause without HUD churn and leaks 0 GPU resources");
}

[[nodiscard]] std::vector<std::byte> MakeVerticalVumQuadUsn1(
    const std::string_view matched_tex_name,
    const float min_x, const float max_x,
    const float min_y, const float max_y,
    const float min_z, const float max_z)
{
    constexpr std::string_view kUnusedName = "UNUSED.TGA";
    const std::size_t raw_names_bytes =
        (kUnusedName.size() + 1U) + (matched_tex_name.size() + 1U);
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

    auto append_vif_code = [](std::vector<std::byte>& out,
                              const std::uint8_t cmd,
                              const std::uint8_t num,
                              const std::uint16_t immediate) {
        out.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(immediate & 0xFFU)));
        out.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((immediate >> 8U) & 0xFFU)));
        out.push_back(static_cast<std::byte>(num));
        out.push_back(static_cast<std::byte>(cmd));
    };
    auto append_u16 = [](std::vector<std::byte>& out, const std::uint16_t value) {
        out.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(value & 0xFFU)));
        out.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((value >> 8U) & 0xFFU)));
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
    AppendF32(final_payload, min_z);
    AppendF32(final_payload, 1.0F);
    AppendF32(final_payload, max_x);
    AppendF32(final_payload, max_y);
    AppendF32(final_payload, max_z);
    AppendF32(final_payload, 1.0F);

    constexpr std::uint8_t kVertexCount = 4U;
    const auto dx_u16 = static_cast<std::uint16_t>((max_x - min_x) * 256.0F);
    const auto dy_u16 = static_cast<std::uint16_t>((max_y - min_y) * 256.0F);
    const auto dz_u16 = static_cast<std::uint16_t>((max_z - min_z) * 256.0F);
    append_vif_code(final_payload, 0x69U, kVertexCount, 0x4000U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, dx_u16);
    append_u16(final_payload, dy_u16);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, dz_u16);
    append_u16(final_payload, dx_u16);
    append_u16(final_payload, dy_u16);
    append_u16(final_payload, dz_u16);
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
    WriteText(bytes, 112U + kUnusedName.size() + 1U, matched_tex_name);

    auto write_single_mtrl = [&](const std::size_t off, const std::uint32_t name_idx) {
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
    write_single_mtrl(first_material, 0U);
    write_single_mtrl(second_material, 1U);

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

void TestWave65SpawnFrustumBriefingHoverAndAiSuppression(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    auto build_pop = [](const std::vector<std::string>& vum_names,
                        const std::vector<std::array<float, 3>>& nod_positions,
                        const bool include_inl_cover_and_npc) {
        std::vector<std::byte> pop;
        AppendU32(pop, 70U);
        AppendText(pop, "TER:");
        AppendU32(pop, static_cast<std::uint32_t>(vum_names.size()));
        std::uint32_t obs = 10U;
        for (const std::string& vn : vum_names)
        {
            AppendU32(pop, 4U);
            AppendU32(pop, obs);
            obs += 10U;
            AppendText(pop, vn);
            pop.push_back(std::byte{0U});
            while ((pop.size() % 4U) != 0U)
                pop.push_back(std::byte{0U});
        }
        AppendText(pop, "GOB:");
        AppendText(pop, "SND:");
        AppendU32(pop, 0U);
        AppendText(pop, "INL:");
        if (include_inl_cover_and_npc)
        {
            AppendU32(pop, 1U);
            AppendU32(pop, 7U);
            AppendU32(pop, 1U);
            AppendU32(pop, 2U);
            AppendF32(pop, -1.5F);
            AppendF32(pop, 14.5F);
            AppendF32(pop, 0.0F);
            AppendF32(pop, 1.5F);
            AppendF32(pop, 15.8F);
            AppendF32(pop, 1.5F);
        }
        else
        {
            AppendU32(pop, 0U);
        }
        AppendText(pop, "NPC:");
        if (include_inl_cover_and_npc)
        {
            AppendU32(pop, 1U);
            const std::size_t npc_start = pop.size();
            AppendU32(pop, 12U);
            AppendU32(pop, 200U);
            AppendText(pop, "HERO");
            pop.push_back(std::byte{0U});
            while (((pop.size() - npc_start) % 4U) != 0U)
                pop.push_back(std::byte{0U});
            AppendU32(pop, 0U);
            AppendU32(pop, 0U);
            AppendU32(pop, 0U);
            AppendF32(pop, 0.0F);
            AppendF32(pop, 16.5F);
            AppendF32(pop, 0.0F);
        }
        else
        {
            AppendU32(pop, 0U);
        }
        AppendText(pop, "WPN:");
        AppendU32(pop, 0U);
        AppendText(pop, "PLR:");
        AppendU32(pop, 1U);
        {
            const std::size_t plr_start = pop.size();
            AppendU32(pop, 12U);
            AppendU32(pop, 8501U);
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
        for (const std::string_view tag : {"SKY:", "PNT:", "DIR:", "ENV:"})
        {
            AppendText(pop, tag);
            AppendU32(pop, 0U);
        }
        AppendText(pop, "NOD:");
        AppendU32(pop, static_cast<std::uint32_t>(nod_positions.size()));
        for (std::size_t ni = 0U; ni < nod_positions.size(); ++ni)
        {
            AppendU32(pop, 12U);
            AppendU32(pop, static_cast<std::uint32_t>(400U + ni));
            AppendU32(pop, 0U);
            AppendU32(pop, 0U);
            AppendF32(pop, nod_positions[ni][0U]);
            AppendF32(pop, nod_positions[ni][1U]);
            AppendF32(pop, nod_positions[ni][2U]);
            for (int f = 0; f < 6; ++f)
                AppendF32(pop, 0.0F);
            AppendU32(pop, 0U);
        }
        AppendText(pop, "GEN:");
        AppendU32(pop, 0U);
        AppendText(pop, "BOX:");
        AppendU32(pop, 1U);
        return pop;
    };

    const std::vector<std::byte> floor40 = MakeWalkableFloorCol(40.0F, 0.0F);
    auto write_scene = [&](const std::filesystem::path& root,
                           const std::string_view level_code,
                           const std::vector<std::pair<std::string, std::vector<std::byte>>>& vums,
                           const std::vector<std::pair<std::string, std::vector<std::byte>>>& cols,
                           const std::vector<std::array<float, 3>>& nods,
                           const bool include_inl_cover_and_npc) {
        Check(WriteMountedRootHeader(root), "Wave 65 synthetic root header writes cleanly");
        const std::filesystem::path level_dir = root / "GAMEDATA" / level_code;
        std::vector<std::string> vum_names;
        std::vector<HogMember> data_members;
        std::vector<HogMember> tex_members;
        for (std::size_t i = 0U; i < vums.size(); ++i)
        {
            const std::string idx = std::to_string(1000U + i).substr(1U);
            vum_names.push_back(vums[i].first);
            std::vector<HogMember> cell_members;
            cell_members.push_back(HogMember{.name = vums[i].first, .payload = vums[i].second});
            if (i < cols.size())
                cell_members.push_back(HogMember{.name = cols[i].first, .payload = cols[i].second});
            else
                cell_members.push_back(HogMember{.name = "F" + idx + ".COL", .payload = floor40});
            data_members.push_back(HogMember{
                .name = "C" + idx + ".HOG", .payload = MakeHog(cell_members, 11U)});
            tex_members.push_back(HogMember{
                .name = "M" + idx + ".TDX",
                .payload = MakeDirect24Tdx8x8(static_cast<std::uint8_t>(48U + i * 16U))});
        }
        const std::vector<std::byte> pop = build_pop(vum_names, nods, include_inl_cover_and_npc);
        return WriteFileBytes(level_dir / "DATA.POP", pop) &&
               WriteFileBytes(level_dir / "DATA.HOG", MakeHog(data_members)) &&
               WriteFileBytes(level_dir / "TEX.HOG", MakeHog(tex_members)) &&
               WriteFileBytes(level_dir / "MAPTEX.HOG", MakeHog({}));
    };

    omega::runtime::RuntimeSettings w65_settings = settings;
    w65_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w65_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;

    // 1. BELARUS2-class visual-only .VUM pocket relocates to nearest open .COL-grounded NOD:.
    {
        const std::filesystem::path root = work_dir / "wave65_belarus_pocket";
        const std::vector<std::pair<std::string, std::vector<std::byte>>> vums{
            {"C000.VUM", MakeVerticalVumQuadUsn1("M000.TGA", -1.6F, 1.6F, 1.6F, 1.6F, 0.1F, 5.1F)},
            {"C001.VUM", MakeVerticalVumQuadUsn1("M001.TGA", -1.6F, 1.6F, -1.6F, -1.6F, 0.1F, 5.1F)},
            {"C002.VUM", MakeVerticalVumQuadUsn1("M002.TGA", 1.6F, 1.6F, -1.6F, 1.6F, 0.1F, 5.1F)},
            {"C003.VUM", MakeVerticalVumQuadUsn1("M003.TGA", -1.6F, -1.6F, -1.6F, 1.6F, 0.1F, 5.1F)},
        };
        const std::vector<std::pair<std::string, std::vector<std::byte>>> cols{
            {"F000.COL", floor40},
        };
        Check(write_scene(root, "TORONTO1", vums, cols, {{14.0F, 0.0F, 0.0F}}, false),
            "Wave 65 BELARUS2 visual-only pocket fixture writes cleanly");
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "TORONTO1";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(), "Wave 65 pocket scene starts cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateNonSandbox(std::move(*cfg), w65_settings, std::move(*started));
            Check(created.has_value(), "Wave 65 pocket app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Check(app.textured_level_scene_active() && Access::HasNonSandboxTacticalRuntime(app),
                    "Wave 65 pocket scene mounts textured level runtime cleanly");
                const auto p = Access::NonSandboxPlayerPosition(app);
                Check(std::hypot(p.x - 14.0F, p.y) < 0.30F &&
                          std::fabs(p.z - omega::app::kMissionPlayerColliderRadius) < 0.10F,
                    "Wave 65 visual-only .VUM pocket relocates player cleanly to open .COL-grounded NOD:");
                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 65 pocket scene tears down with 0 GPU mesh leaks");
            }
        }
    }

    // 2. KYRGSTAN/TRAINING close forward visual wall (< 5m, absent from .COL so .COL-only
    //    ResolveSafeSpawnYaw cannot mask it) rotates yaw toward open doorway without relocating.
    {
        const std::filesystem::path root = work_dir / "wave65_close_wall";
        const std::vector<std::pair<std::string, std::vector<std::byte>>> vums{
            {"C000.VUM", MakeVumMaterialMatchedUsn1("M000.TGA", -22.0F, -18.5F, -22.0F, -18.5F)},
            {"C001.VUM", MakeVerticalVumQuadUsn1("M001.TGA", -8.0F, 8.0F, 2.5F, 2.5F, 0.1F, 6.1F)},
        };
        const std::vector<std::pair<std::string, std::vector<std::byte>>> cols{
            {"F000.COL", floor40},
        };
        Check(write_scene(root, "TORONTO1", vums, cols, {{12.0F, 0.0F, 0.0F}}, false),
            "Wave 65 close-forward-wall fixture writes cleanly");
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "TORONTO1";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(), "Wave 65 close-wall scene starts cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateNonSandbox(std::move(*cfg), w65_settings, std::move(*started));
            Check(created.has_value(), "Wave 65 close-wall app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Check(app.textured_level_scene_active() && Access::HasNonSandboxTacticalRuntime(app),
                    "Wave 65 close-wall scene mounts textured level runtime cleanly");
                const auto p = Access::NonSandboxPlayerPosition(app);
                const auto aim = Access::NonSandboxAimForward(app);
                Check(std::hypot(p.x, p.y) < 0.10F && aim[1U] < 0.50F,
                    "Wave 65 close forward wall (< 5m) rotates aim yaw into open sightline without relocating");
                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 65 close-wall scene tears down with 0 GPU mesh leaks");
            }
        }
    }

    // A closed end leaves space for a compact shoulder view down the hall.
    // A closer end would put the camera inside the player suppression range.
    for (const bool compact : {true, false})
    {
        const auto root = work_dir / (compact ? "compact_hall" : "short_hall");
        const float end_y = compact ? 3.95F : 3.15F;
        const std::vector<std::pair<std::string, std::vector<std::byte>>> vums{
            {"C000.VUM", MakeVerticalVumQuadUsn1("M000.TGA", -3.0F, 3.0F, end_y, end_y, 0.1F, 8.0F)},
            {"C001.VUM", MakeVerticalVumQuadUsn1("M001.TGA", -2.6F, -2.6F, -24.0F, end_y, 0.1F, 8.0F)},
            {"C002.VUM", MakeVerticalVumQuadUsn1("M002.TGA", 2.6F, 2.6F, -24.0F, end_y, 0.1F, 8.0F)},
        };
        // Visual geometry alone never shortens an arm below four units.
        // Constrain the camera above the collision-only spawn yaw probes.
        const std::vector<std::pair<std::string, std::vector<std::byte>>> cols{
            {"F000.COL", MakeVerticalWallCol(end_y, 3.0F, 8.0F, 3.6F)},
            {"F001.COL", floor40},
        };
        Check(write_scene(root, "TRAINING", vums, cols, {}, false), "Training hallway written");
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "TRAINING";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started && cfg, "Training hallway mounted");
        if (!started || !cfg)
            continue;
        auto created = Access::CreateNonSandbox(std::move(*cfg), w65_settings, std::move(*started));
        Check(created.has_value(), "Training hallway runtime created");
        if (!created)
            continue;
        auto& app = *created;
        const auto pos = Access::NonSandboxPlayerPosition(app);
        const auto aim = Access::NonSandboxAimForward(app);
        Check(std::hypot(pos.x, pos.y) < 0.01F &&
                  std::fabs(pos.z - omega::app::kMissionPlayerColliderRadius) < 0.05F,
            "Hallway view adjustment preserves the player spawn");
        Check(compact ? aim[1] < -0.99F : aim[1] > 0.99F,
            compact ? "Compact follow view faces down the hall" :
                      "An arm too short to show the player keeps the original yaw");
        if (compact)
        {
            const ScopedWindowFocusLossDisabled focus_guard;
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
            Access::SetNextRunElapsedOverride(app, w65_settings.frame.simulation_step);
            Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
                "Hallway enters gameplay");
            const auto step_key = [&](const SDL_Scancode key, const bool held) {
                Access::SetNextRunElapsedOverride(app, w65_settings.frame.simulation_step);
                return PushKey(key, held) && app.Run(1).has_value();
            };
            const auto before = Access::NonSandboxPlayerPosition(app);
            Check(step_key(SDL_SCANCODE_W, true), "Forward movement runs");
            const auto walked = Access::NonSandboxPlayerPosition(app);
            Check(walked.y < before.y - 0.1F && std::fabs(walked.x - before.x) < 0.01F,
                "Forward follows the reversed view");
            Check(step_key(SDL_SCANCODE_W, false) && step_key(SDL_SCANCODE_D, true),
                "Forward releases and right strafe runs");
            const auto strafed = Access::NonSandboxPlayerPosition(app);
            Check(strafed.x < walked.x - 0.1F, "Screen right follows the reversed view");
            Check(step_key(SDL_SCANCODE_D, false) && step_key(SDL_SCANCODE_L, true) &&
                      step_key(SDL_SCANCODE_L, false), "Right turn runs and releases");
            const auto turned = Access::NonSandboxAimForward(app);
            Check(turned[0] < aim[0] - 0.02F && turned[1] < -0.99F,
                "Right turn changes heading from a reversed view");
        }
        Access::ReleaseDiagnosticScene(app);
    }

    // 3. MNTNEGR1 straddled thin visual-only knee-height .VUM prop nudges <= 1.35m on same .COL floor.
    {
        const std::filesystem::path root = work_dir / "wave65_chair_nudge";
        const std::vector<std::pair<std::string, std::vector<std::byte>>> vums{
            {"C000.VUM", MakeVumMaterialMatchedUsn1("M000.TGA", -22.0F, -18.5F, -22.0F, -18.5F)},
            {"C001.VUM", MakeVerticalVumQuadUsn1("M001.TGA", 0.02F, 0.02F, -0.45F, 0.45F, 0.35F, 1.50F)},
        };
        const std::vector<std::pair<std::string, std::vector<std::byte>>> cols{
            {"F000.COL", floor40},
        };
        Check(write_scene(root, "TORONTO1", vums, cols, {}, false),
            "Wave 65 straddled-chair fixture writes cleanly");
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "TORONTO1";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(started.has_value() && cfg.has_value(), "Wave 65 chair scene starts cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateNonSandbox(std::move(*cfg), w65_settings, std::move(*started));
            Check(created.has_value(), "Wave 65 chair app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Check(app.textured_level_scene_active() && Access::HasNonSandboxTacticalRuntime(app),
                    "Wave 65 chair scene mounts textured level runtime cleanly");
                const auto p = Access::NonSandboxPlayerPosition(app);
                const float nudge_dist = std::hypot(p.x, p.y);
                Check(nudge_dist >= 0.70F && nudge_dist <= 1.50F &&
                          std::fabs(p.z - omega::app::kMissionPlayerColliderRadius) < 0.05F,
                    "Wave 65 straddled visual-only knee prop nudges player <= 1.35m onto same .COL floor");
                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 65 chair scene tears down with 0 GPU mesh leaks");
            }
        }
    }

    // 4. Open-sightline spawn stays bit-exact + BriefingRoom hover + CreateAgent pill hover +
    //    AI peek-suppression audio/caption wiring.
    {
        const std::filesystem::path root = work_dir / "wave65_open_hover_suppress";
        const std::vector<std::pair<std::string, std::vector<std::byte>>> vums{
            {"C000.VUM", MakeVumMaterialMatchedUsn1("M000.TGA", -22.0F, -18.5F, -22.0F, -18.5F)},
            {"C001.VUM", MakeVumMaterialMatchedUsn1("M001.TGA", -18.0F, -14.5F, -22.0F, -18.5F)},
        };
        const std::vector<std::pair<std::string, std::vector<std::byte>>> cols{
            {"F000.COL", floor40},
        };
        Check(write_scene(root, "TORONTO1", vums, cols, {}, true),
            "Wave 65 open-sightline + INL cover fixture writes cleanly");
        omega::persistence::SaveDatabaseLimits wide_limits{};
        wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        auto bootstrapped = omega::app::NativePersistence::Bootstrap(
            work_dir / "wave65_open_saves", wide_limits);
        omega::runtime::LaunchOptions opts{};
        opts.data_root = root;
        opts.level_code = "TORONTO1";
        auto started = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
        Check(bootstrapped.has_value() && started.has_value() && cfg.has_value(),
            "Wave 65 open scene and native persistence start cleanly");
        if (bootstrapped && started && cfg)
        {
            omega::runtime::RuntimeSettings cap_settings = w65_settings;
            cap_settings.graphics.ui_style = omega::runtime::UiThemeStyle::VanillaDisc;
            cap_settings.accessibility.audio_cue_captions = true;
            auto created = Access::CreateNonSandbox(std::move(*cfg), cap_settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {},
                std::nullopt, std::nullopt,
                std::make_unique<omega::app::NativePersistence>(std::move(*bootstrapped)));
            Check(created.has_value(), "Wave 65 open app creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Check(app.textured_level_scene_active() && Access::HasNonSandboxTacticalRuntime(app),
                    "Wave 65 open scene mounts textured level runtime cleanly");
                const auto p0 = Access::NonSandboxPlayerPosition(app);
                const auto aim0 = Access::NonSandboxAimForward(app);
                Check(std::hypot(p0.x, p0.y) < 0.01F &&
                          std::fabs(p0.z - omega::app::kMissionPlayerColliderRadius) < 0.05F &&
                          std::fabs(aim0[0U]) < 1.0e-3F && std::fabs(aim0[1U] - 1.0F) < 1.0e-3F,
                    "Wave 65 open-sightline spawn stays bit-exact at PLR:[0] facing +Y");

                // 4a. BriefingRoom Command Center hover round-trip (FNV-1a dirty hash + 2e321b5).
                const auto p1 = Access::ApplyCommand(app, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstProfile});
                const auto p2 = Access::ApplyCommand(app, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveProfile,
                    .profile_slot = omega::app::FrontEndProfileSlot::First});
                const auto c1 = Access::ApplyCommand(app, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
                const auto c2 = Access::ApplyCommand(app, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveCharacter,
                    .character_slot = omega::app::FrontEndCharacterSlot::First});
                Check(p1.has_value() && p2.has_value() && c1.has_value() && c2.has_value(),
                    "Wave 65 BriefingRoom confirms profile and character cleanly");
                Access::SetFrontEndModeForTest(app, omega::app::FrontEndMode::BriefingRoom);
                Check(app.Run(1).has_value() && app.vanilla_command_center_active(),
                    "Wave 65 BriefingRoom activates Command Center panel cleanly");
                const auto cc_base_sp = Access::VanillaCommandCenterPixels(app);
                const std::vector<std::uint8_t> cc_base(cc_base_sp.begin(), cc_base_sp.end());
                const omega::app::PreviewPointerSample return_ptr{
                    .position = omega::runtime::PointerPositionQ16{
                        .x = static_cast<std::uint32_t>((300.0 / 640.0) *
                            static_cast<double>(omega::runtime::kNormalizedInputExtent)),
                        .y = static_cast<std::uint32_t>((335.0 / 448.0) *
                            static_cast<double>(omega::runtime::kNormalizedInputExtent)),
                    },
                    .width_pixels = 640U,
                    .height_pixels = 448U,
                    .pressed = false,
                };
                Access::HandleBriefingRoomMouseHoverForTest(app, return_ptr, /*clear_hover=*/false);
                const auto cc_hov_sp = Access::VanillaCommandCenterPixels(app);
                const std::vector<std::uint8_t> cc_hov(cc_hov_sp.begin(), cc_hov_sp.end());
                Check(Access::CommandCenterHoverForTest(app).kind ==
                              omega::app::OmegaApp::CommandCenterHitKind::Return &&
                          !cc_base.empty() && cc_hov != cc_base,
                    "Wave 65 BriefingRoom hover maps Return and updates Command Center FNV-1a pixels");
                Access::HandleBriefingRoomMouseHoverForTest(app, std::nullopt, /*clear_hover=*/false);
                Check(Access::CommandCenterHoverForTest(app).kind ==
                          omega::app::OmegaApp::CommandCenterHitKind::Return,
                    "Wave 65 BriefingRoom hover persists across stationary-mouse idle frames");
                Access::HandleBriefingRoomMouseHoverForTest(app, std::nullopt, /*clear_hover=*/true);
                const auto cc_clr_sp = Access::VanillaCommandCenterPixels(app);
                Check(Access::CommandCenterHoverForTest(app).kind ==
                              omega::app::OmegaApp::CommandCenterHitKind::None &&
                          std::equal(cc_clr_sp.begin(), cc_clr_sp.end(),
                              cc_base.begin(), cc_base.end()),
                    "Wave 65 BriefingRoom hover clear restores bit-exact baseline pixels");

                // 4b. CreateAgent variant pill hover rasterization parity.
                std::vector<std::uint8_t> pill_none(264U * 20U * 4U, 0U);
                std::vector<std::uint8_t> pill_body(264U * 20U * 4U, 0U);
                std::vector<std::uint8_t> pill_head(264U * 20U * 4U, 0U);
                omega::app::RasterizeCreateAgentVariantPillRgba8(
                    pill_none, 264U, 20U, "BODY 1/12  //  HEAD 1/12", false, -1);
                omega::app::RasterizeCreateAgentVariantPillRgba8(
                    pill_body, 264U, 20U, "BODY 1/12  //  HEAD 1/12", false, 0);
                omega::app::RasterizeCreateAgentVariantPillRgba8(
                    pill_head, 264U, 20U, "BODY 1/12  //  HEAD 1/12", false, 1);
                Check(pill_body != pill_none && pill_head != pill_none && pill_body != pill_head,
                    "Wave 65 CreateAgent variant pill hover highlights BODY/HEAD halves distinctly");

                // 4c. Non-sandbox AI peek suppression audio + caption feedback.
                // Advance 1 tick first so Stage 1 spawn-infiltrate Objective caption does not
                // preempt the Action-priority "HOSTILE SUPPRESSED" caption on the firing tick.
                Access::SetFrontEndModeForTest(app, omega::app::FrontEndMode::DiagnosticPlay);
                Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{25});
                Check(app.Run(1).has_value() && Access::HasNonSandboxTacticalRuntime(app),
                    "Wave 65 enters DiagnosticPlay for AI suppression test");
                Access::ClearSubtitlesForTest(app);
                Check(Access::SeedPeekingCoverNpcForTest(app) &&
                          Access::FirstNonSandboxNpcPeekingForTest(app),
                    "Wave 65 seeds live peeking cover NPC along +Y aim line");
                const std::uint64_t audio_pre = Access::NonSandboxAudioEnqueued(app);
                Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds{25});
                Check(PushKey(SDL_SCANCODE_F, true) && app.Run(1).has_value() &&
                          PushKey(SDL_SCANCODE_F, false),
                    "Wave 65 fires non-lethal shot at peeking cover NPC");
                const std::string caption = Access::CaptionStripLastLine(app);
                Check(!Access::FirstNonSandboxNpcPeekingForTest(app) &&
                          Access::NonSandboxAudioEnqueued(app) > audio_pre &&
                          caption.find("SUPPRESSED") != std::string::npos,
                    "Wave 65 non-sandbox hit on peeking cover NPC ducks NPC to Hide and emits suppression audio/caption");

                Access::ReleaseDiagnosticScene(app);
                Check(!Access::HasCaptionStripTexture(app) &&
                          !Access::EnhancedHudTextureHandle(app).valid() &&
                          Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 65 open/hover/suppression scene tears down with 0 GPU leaks");
            }
        }
    }
}

void TestWave65bHeadlessOffscreenAndDiagnosticSummaryJson(
    const omega::runtime::RuntimeSettings& settings,
    const std::filesystem::path& work_dir)
{
    const std::filesystem::path root = work_dir / "wave65b_headless_diag";
    Check(WriteMountedRootHeader(root) &&
              WriteMountedLevel(root, "TORONTO1", 2U, true, false),
        "Wave 65b mounted TORONTO1 fixture writes cleanly");
    omega::runtime::LaunchOptions opts{};
    opts.data_root = root;
    opts.level_code = "TORONTO1";
    auto started = omega::runtime::StartContent(opts);
    auto cfg = omega::runtime::ParseConfigText("log.minimum_severity=warning\n");
    Check(started.has_value() && cfg.has_value(),
        "Wave 65b mounted level startup and config parse succeed");
    if (!started || !cfg)
        return;

    omega::runtime::RuntimeSettings w65b_settings = settings;
    w65b_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    w65b_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;

    auto created = Access::CreateNonSandbox(
        std::move(*cfg), w65b_settings, std::move(*started), false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics, {}, std::nullopt,
        std::nullopt, nullptr, omega::app::SdlGpuPresentationMode::HeadlessOffscreen);
    Check(created.has_value(), "Wave 65b headless offscreen OmegaApp creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.headless(), "Wave 65b OmegaApp::headless() reports true under HeadlessOffscreen");

    auto run = app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
    Check(run.has_value() && run->rendered_frames == 1 &&
              app.textured_level_scene_active() && Access::HasNonSandboxTacticalRuntime(app),
        "Wave 65b headless OmegaApp runs DiagnosticPlay for 1 frame cleanly");
    if (!run)
        return;

    // Verify 640x448 offscreen capture succeeds with non-black rendered output.
    auto frame_640 = Access::CaptureCurrentFrame(app);
    Check(frame_640.has_value() && frame_640->size() == 640U * 448U,
        "Wave 65b headless offscreen 640x448 readback succeeds");
    if (frame_640)
    {
        std::size_t non_black_640 = 0U;
        for (const auto& px : *frame_640)
        {
            if (px.red > 0U || px.green > 0U || px.blue > 0U)
                ++non_black_640;
        }
        Check(non_black_640 > 0U,
            "Wave 65b headless 640x448 offscreen frame contains non-black pixels");
    }

    // Verify 1280x896 scaled offscreen capture succeeds with non-black rendered output.
    auto frame_1280 = Access::CaptureCurrentScaledFrame(app, 1280U, 896U);
    Check(frame_1280.has_value() && frame_1280->size() == 1280U * 896U * 4U,
        "Wave 65b headless offscreen 1280x896 readback succeeds");
    if (frame_1280)
    {
        std::size_t non_black_1280 = 0U;
        for (std::size_t i = 0U; i + 3U < frame_1280->size(); i += 4U)
        {
            if ((*frame_1280)[i] > 0U || (*frame_1280)[i + 1U] > 0U ||
                (*frame_1280)[i + 2U] > 0U)
            {
                ++non_black_1280;
            }
        }
        Check(non_black_1280 > 0U,
            "Wave 65b headless 1280x896 offscreen frame contains non-black pixels");
    }

    // Validate structured single-line diagnostic summary JSON.
    const std::string json = app.BuildDiagnosticSummaryJson(*run);
    Check(!json.empty() && json.front() == '{' && json.back() == '}' &&
              json.find('\n') == std::string::npos &&
              json.find('\r') == std::string::npos,
        "Wave 65b BuildDiagnosticSummaryJson emits one single-line JSON object");
    Check(json.find("\"headless\":true") != std::string::npos &&
              json.find("\"gpu_driver\":\"") != std::string::npos &&
              json.find("\"rendered_frames\":1") != std::string::npos &&
              json.find("\"executed_simulation_steps\":") != std::string::npos &&
              json.find("\"screenshots_written\":0") != std::string::npos &&
              json.find("\"screenshot_width\":0") != std::string::npos &&
              json.find("\"screenshot_height\":0") != std::string::npos &&
              json.find("\"front_end_mode\":\"DiagnosticPlay\"") != std::string::npos &&
              json.find("\"sandbox_3d\":false") != std::string::npos &&
              json.find("\"level\":\"TORONTO1\"") != std::string::npos &&
              json.find("\"gpu_mesh_draws\":") != std::string::npos &&
              json.find("\"gpu_blit_draws\":") != std::string::npos &&
              json.find("\"resident_textures\":") != std::string::npos &&
              json.find("\"resident_meshes\":") != std::string::npos,
        "Wave 65b diagnostic JSON contains all required run, mode, level, and GPU fields");

    const auto parse_uint_field = [&json](const std::string_view key,
                                          std::uint64_t& out) -> bool {
        const std::size_t pos = json.find(key);
        if (pos == std::string::npos)
            return false;
        std::size_t cur = pos + key.size();
        if (cur >= json.size() || json[cur] < '0' || json[cur] > '9')
            return false;
        std::uint64_t val = 0U;
        while (cur < json.size() && json[cur] >= '0' && json[cur] <= '9')
        {
            val = val * 10U + static_cast<std::uint64_t>(json[cur] - '0');
            ++cur;
        }
        out = val;
        return true;
    };
    const auto parse_vec3_field = [&json](const std::string_view key,
                                          std::array<double, 3U>& out) -> bool {
        const std::size_t pos = json.find(key);
        if (pos == std::string::npos)
            return false;
        std::size_t cur = pos + key.size();
        if (cur >= json.size() || json[cur] != '[')
            return false;
        ++cur;
        for (std::size_t idx = 0U; idx < 3U; ++idx)
        {
            char* end_ptr = nullptr;
            const double v = std::strtod(json.c_str() + cur, &end_ptr);
            if (end_ptr == json.c_str() + cur || !std::isfinite(v))
                return false;
            out[idx] = v;
            cur = static_cast<std::size_t>(end_ptr - json.c_str());
            if (idx < 2U)
            {
                if (cur >= json.size() || json[cur] != ',')
                    return false;
                ++cur;
            }
        }
        return cur < json.size() && json[cur] == ']';
    };

    std::uint64_t gpu_submissions = 0U;
    Check(parse_uint_field("\"gpu_frame_submissions\":", gpu_submissions) &&
              gpu_submissions >= 1U,
        "Wave 65b diagnostic JSON reports gpu_frame_submissions >= 1");

    std::array<double, 3U> player_pos{};
    std::array<double, 3U> camera_eye{};
    std::array<double, 3U> camera_target{};
    Check(parse_vec3_field("\"player_pos\":", player_pos) &&
              parse_vec3_field("\"camera_eye\":", camera_eye) &&
              parse_vec3_field("\"camera_target\":", camera_target),
        "Wave 65b diagnostic JSON emits finite player_pos, camera_eye, and camera_target arrays");
    const double cam_dist = std::hypot(
        camera_target[0U] - camera_eye[0U],
        std::hypot(camera_target[1U] - camera_eye[1U],
                   camera_target[2U] - camera_eye[2U]));
    Check(cam_dist > 1.0,
        "Wave 65b diagnostic JSON camera_target lies ahead of camera_eye");
    Check(json.find("\"player_yaw\":") != std::string::npos &&
              json.find("\"player_yaw\":null") == std::string::npos &&
              json.find("nan") == std::string::npos &&
              json.find("NaN") == std::string::npos &&
              json.find("inf") == std::string::npos &&
              json.find("Inf") == std::string::npos,
        "Wave 65b diagnostic JSON emits finite player_yaw and zero NaN/Inf tokens");
    Check(json.find("C:\\") == std::string::npos &&
              json.find("D:\\") == std::string::npos &&
              json.find("C:/") == std::string::npos &&
              json.find("D:/") == std::string::npos &&
              json.find("Users") == std::string::npos &&
              json.find("wave65b_headless_diag") == std::string::npos,
        "Wave 65b diagnostic JSON contains zero host paths or user directories");

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 65b headless scene tears down with 0 GPU mesh leaks");
    const std::string unmounted_json = app.BuildDiagnosticSummaryJson(*run);
    Check(unmounted_json.find("\"loaded_agent_variant\":null") != std::string::npos,
        "an unmounted scene never reports a loaded player variant");
    Check(unmounted_json.find("\"level\":\"\"") != std::string::npos &&
              unmounted_json.find("\"player_pos\":null") != std::string::npos &&
              unmounted_json.find("\"player_yaw\":null") != std::string::npos &&
              unmounted_json.find("\"camera_eye\":null") != std::string::npos &&
              unmounted_json.find("\"camera_target\":null") != std::string::npos,
        "Wave 65b diagnostic JSON emits null spatial fields and empty level when unmounted");
}
} // namespace

int main()
{
    TestLevelSceneFramingMath();
    TestPcControlsPage2View();
    TestPcControlsPage3ViewAndSettings();
    TestAccessibilityHelpersAndHighContrastViews();
    TestSandboxAccessibilityHudScaleToggleAndCaptions();
    TestSubtitleQueueAndLazyCaptionStrip();

    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-textured-level-scene-tests-" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::create_directories(work_dir, ec);
    Check(!ec, "textured level scene test temp directory creates cleanly");
    if (!ec)
    {
        const omega::runtime::RuntimeSettings settings{};
        TestNonSandboxMultiTextureAndLocomotion(settings, work_dir);
        TestNonSandboxLargeMaterialBatching(settings, work_dir);
        TestUntexturedFallbackAndTightPoolRollback(settings, work_dir);
        TestEmptyManifestLegacyContract(settings, work_dir);
        TestNonSandboxTexturedLevelPcControlsPage2AndTuning(settings, work_dir);
        TestNonSandboxTacticalSessionAudioAndCampaignFlow(settings, work_dir);
        TestSandboxPcControlsPage3LiveApplyAndPersistence(settings, work_dir);
        TestNonSandboxMissionWorldCombatCheckpointAndIndexedAudio(settings, work_dir);
        TestNonSandboxCaptionStripClearedOnLevelSwitch(work_dir);
        TestNonSandboxPopAtmosphereAndWorldWiring(work_dir);
        TestNonSandboxPopPointLightsNearestFourAndCamPresetCycling(settings, work_dir);
        TestNonSandboxVumBlendSplitIsoSkmActorAndSpatialSndEmitters(settings, work_dir);
        TestNonSandboxSubtractiveFogVariantsAndClipSwitching(settings, work_dir);
        TestNonSandboxCookedPackageBootAndHotReload(settings, work_dir);
        TestWave23PcSaveSlotsMultiPartIsoActorAndBlendPromotion(settings, work_dir);
        TestWave25GraphicsPresetSwitchLivePage4AndActorShadows(settings, work_dir);
        TestWave26CrossLevelPcSaveResumeAndAgentVariant(settings, work_dir);
        TestWave27WeaponsFlashlightPickupsHudDebriefAndFrontEndTurntable(settings, work_dir);
        TestWave28PauseMenuMissionSelectEnhancedHudTracersFootstepsAndCreateDeploy(settings, work_dir);
        TestWave29AuthenticHudAlphaOverlayArmorDangerAndSeamlessCreateAgent(settings, work_dir);
        TestWave30ModularCreateAgentGunBnkAndIpcaDebrief(settings, work_dir);
        TestWave30LowAlphaConePreservationAndIpcaPreviewSeam(settings, work_dir);
        TestCreateAgentFraming();
        TestMountedWristAttachment();
        TestSupportHand();
        TestMountedDrawBudget();
        TestWave31SmoothActorNormalsVumGlassReflectionsCoverHudAndPill(settings, work_dir);
        TestWave32SpringArmMicroDetailWeaponSwapNpcStaggerPauseDossierAndCoopPeer(settings, work_dir);
        TestWave33VanillaDiscVsCustomIpcaUiSwitch(settings, work_dir);
        TestWave36CommandCenterModalsDebriefAndCombatWiring(settings, work_dir);
        TestWave37HudTargetLockGadgetClearedRingAndNpcWeapons(settings, work_dir);
        TestWave38StageSubtitlesAndAudioCueCaptions(settings, work_dir);
        TestWave39ThreeWayThemeAndAccessibilityParity(settings, work_dir);
        TestWave40CoopPeerWeaponSlotSync(settings, work_dir);
        TestWave41CreateAgentVariantPersistenceAndPickupCaptionParity(settings, work_dir);
        TestWave42CoopCombatEventAudioAndCooldownParity(settings, work_dir);
        TestWave43CheckpointArmorDangerAndGadgetLoadoutRestoreParity(settings, work_dir);
        TestWave44CheckpointRestoreClearsTransientRecoilTracersAndRefreshesHud(settings, work_dir);
        TestWave45LoadFromPcSlotClearsTransientCombatVfxAndRefreshesHud(settings, work_dir);
        TestWave46InteractiveSaveSlotsModalLoadAndPauseVfxFreezeParity(settings, work_dir);
        TestWave47DebriefTabCycleAndReplayTransientStateResetParity(settings, work_dir);
        TestWave48InteractivePauseMenuFreezeAndRestartResetParity(settings, work_dir);
        TestWave49PauseReturnToTitleClearsHudAndCaptionsParity(settings, work_dir);
        TestWave50DebriefExitAndPauseSubmenuCleanupParity(settings, work_dir);
        TestWave51CoopNpcDamageObjectiveSyncAndSquadHudParity(settings, work_dir);
        TestWave52NonSandboxThrowablesCoopTossAndMovieSubtitlesParity(settings, work_dir);
        TestWave53SpatialSndOcclusionSubBracketsAndDiscUiParity(settings, work_dir);
        TestWave54PauseDossierTabsMedalsAndDiscSubViewsParity(settings, work_dir);
        TestWave55DebriefMedalsThrowableBounceAndDiscModalBackdropsParity(settings, work_dir);
        TestWave56CommandCenterMedalsSubViewsNpcReloadAndDebriefParity(settings, work_dir);
        TestWave57PauseLoadoutModifyAndCommandCenterRanksParity(settings, work_dir);
        TestWave58PauseSlotPreviewAndCommandCenterTelemetryParity(settings, work_dir);
        TestWave59CustomIpcaLoadoutEqModifyAndCommandCenterSubViewsParity(settings, work_dir);
        TestWave60CodexNonSandboxCameraGroundR3AndMouseUiParity(settings, work_dir);
        TestWave61NonSandboxLevelDetailsAndIndexedAudioPreviewParity(settings, work_dir);
        TestWave62SupplyCaseSmoothAimFovHudAndLevelDetailsVanillaParity(settings, work_dir);
        TestWave63SkyOrderHoverPreviewTokensAndGameplayParity(settings, work_dir);
        TestWave64FrontEndErgonomicsAudioParityAndDirtyHashes(settings, work_dir);
        TestWave65SpawnFrustumBriefingHoverAndAiSuppression(settings, work_dir);
        TestWave65bHeadlessOffscreenAndDiagnosticSummaryJson(settings, work_dir);
        std::filesystem::remove_all(work_dir, ec);
        Check(!ec, "textured level scene test temp directory cleans up");
    }

    if (g_failures != 0)
    {
        std::cerr << g_failures << " omega_textured_level_scene_tests check(s) failed\n";
        return 1;
    }
    return 0;
}
