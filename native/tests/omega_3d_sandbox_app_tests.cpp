#include "front_end.h"
#include "native_persistence.h"
#include "omega_app.h"
#include "opening_movie_player.h"
#include "run_replay_session.h"
#include "sandbox_start_view.h"
#include "screenshot_capture.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/level_ir.h"
#include "omega/asset/project_scene_source.h"
#include "omega/content/game_data_service.h"
#include "omega/content/level_texture_store.h"
#include "omega/persistence/save_database.h"
#include "omega/profiles/campaign_progress.h"
#include "omega/retail/frontend_tdx_decoder.h"
#include "omega/runtime/animated_actor_mesh.h"
#include "omega/runtime/animation_clip.h"
#include "omega/runtime/config_service.h"
#include "omega/runtime/content_startup.h"
#include "omega/runtime/cooked_sandbox_loader.h"
#include "omega/runtime/launch_options.h"
#include "omega/runtime/render_frame_packet.h"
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
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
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
    [[nodiscard]] static std::expected<OmegaApp, std::string> CreateNonSandbox(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content, const bool debug_device = false,
        const runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics)
    {
        return OmegaApp::CreateWithTextureConfig(std::move(config), settings,
            std::move(content), nullptr, debug_device, {}, std::nullopt,
            presentation_mode, false, std::nullopt, false);
    }

    [[nodiscard]] static std::expected<OmegaApp, std::string> CreateSandbox(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content, const bool debug_device,
        const runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        const bool canonical_level_view = false,
        const std::optional<runtime::RenderMeshPoolConfig> mesh_config = std::nullopt,
        std::optional<runtime::CookedSandboxScene> cooked_scene = std::nullopt,
        std::optional<std::filesystem::path> cooked_path = std::nullopt,
        std::unique_ptr<NativePersistence> native_persistence = nullptr,
        const std::optional<std::uint16_t> mp_host_port = std::nullopt,
        const std::optional<runtime::LaunchMpJoinTarget> mp_join_target = std::nullopt,
        std::optional<std::filesystem::path> input_profile_path = std::nullopt,
        std::optional<std::string> mp_player_name = std::nullopt)
    {
        return OmegaApp::CreateWithTextureConfig(std::move(config), settings,
            std::move(content), std::move(native_persistence), debug_device, {},
            std::nullopt, presentation_mode, canonical_level_view, mesh_config, true,
            std::move(cooked_scene), std::move(cooked_path),
            mp_host_port, mp_join_target, std::move(input_profile_path),
            std::move(mp_player_name));
    }

    [[nodiscard]] static std::expected<OmegaApp, std::string>
    CreateSandboxWithTextureConfig(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content, const bool debug_device,
        const runtime::RenderTexturePoolConfig texture_config,
        const runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        std::optional<runtime::CookedSandboxScene> cooked_scene = std::nullopt,
        std::optional<std::filesystem::path> cooked_path = std::nullopt)
    {
        return OmegaApp::CreateWithTextureConfig(std::move(config), settings,
            std::move(content), nullptr, debug_device, texture_config,
            std::nullopt, presentation_mode, false, std::nullopt, true,
            std::move(cooked_scene), std::move(cooked_path));
    }

    [[nodiscard]] static std::expected<OmegaApp, std::string>
    CreateSandboxWithOpeningMoviePlayback(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content, const bool debug_device,
        std::unique_ptr<OpeningMoviePlayback> playback,
        const runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics)
    {
        return OmegaApp::CreateWithTextureConfigAndOpeningMoviePlayback(
            std::move(config), settings, std::move(content), nullptr, debug_device, {},
            std::nullopt, std::nullopt, std::move(playback), presentation_mode, false,
            std::nullopt, true);
    }

    struct SandboxSpatialEmitterTelemetry final
    {
        float gain = 0.0F;
        float pan = 0.0F;
        bool occluded = false;
    };

    [[nodiscard]] static std::size_t SandboxAmbientEmitterCount(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->sandbox->ambient_emitters.size();
    }

    [[nodiscard]] static std::uint32_t SandboxSpatialEmitterTriggers(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->sandbox->spatial_emitter_triggers;
    }

    [[nodiscard]] static std::uint32_t SandboxSpatialEmitterOccludedTriggers(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->sandbox->spatial_emitter_occluded_triggers;
    }

    [[nodiscard]] static std::uint32_t SandboxThrowableBounceCues(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->sandbox->throwable_bounce_cues;
    }

    [[nodiscard]] static std::uint8_t SandboxPauseDossierTab(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_pause_menu == nullptr)
        {
            return 0U;
        }
        return app.telemetry_and_panel_state_->pc_pause_menu->dossier_tab;
    }

    [[nodiscard]] static bool SandboxPauseLoadoutModifySubview(const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_pause_menu == nullptr)
        {
            return false;
        }
        return app.telemetry_and_panel_state_->pc_pause_menu->loadout_modify_subview;
    }

    [[nodiscard]] static std::optional<std::uint8_t> SandboxPauseLoadoutPreviewSlot(
        const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_pause_menu == nullptr)
        {
            return std::nullopt;
        }
        return app.telemetry_and_panel_state_->pc_pause_menu->loadout_preview_slot;
    }

    [[nodiscard]] static std::span<const std::uint8_t> SandboxPcPauseMenuPixels(
        const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->pc_pause_menu == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->pc_pause_menu->pixels;
    }

    [[nodiscard]] static gameplay::LoadoutSlot SandboxActiveLoadoutSlot(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return gameplay::LoadoutSlot::Primary;
        }
        return app.diagnostic_scene_presentation_->sandbox->loadout.active_slot;
    }

    [[nodiscard]] static std::uint32_t SandboxNpcReloadPoseTransitions(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->sandbox->npc_reload_pose_transitions;
    }

    [[nodiscard]] static float SandboxNpcVisualReloadRemaining(
        const OmegaApp& app, const std::size_t npc_index) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return 0.0F;
        }
        const auto& states =
            app.diagnostic_scene_presentation_->sandbox->npc_visual_reload_states;
        return (npc_index < states.size()) ? states[npc_index].reload_remaining_seconds : 0.0F;
    }

    static bool PrepareSandboxNpcForReloadTest(OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return false;
        }
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (sb.npc_count == 0U)
            return false;
        auto& npc = sb.npcs[0U];
        npc.health.hitpoints = 100.0F;
        npc.health.alive = true;
        npc.character.position = asset::Float3IR{
            .x = sb.player_state.position.x,
            .y = sb.player_state.position.y + 6.0F,
            .z = sb.player_state.position.z,
        };
        npc.facing = asset::Float3IR{.x = 0.0F, .y = -1.0F, .z = 0.0F};
        npc.awareness.state = gameplay::NpcState::Alerted;
        npc.awareness.last_seen_player_pos = sb.player_state.position;
        npc.awareness.has_last_seen = true;
        npc.awareness.timer = 0.0F;
        npc.sees_player = true;
        npc.weapon.aim_seconds = 0.01F;
        npc.weapon.cooldown_seconds = 0.0F;
        npc.weapon_params.aim_up_seconds = 0.01F;
        npc.weapon_params.cooldown_seconds = 0.02F;
        npc.weapon_params.damage = 1.0F;
        sb.player_health.hitpoints = 10000.0F;
        sb.player_health.alive = true;
        return true;
    }

    [[nodiscard]] static std::optional<SandboxSpatialEmitterTelemetry>
    SandboxAmbientEmitterTelemetry(const OmegaApp& app, const std::size_t idx) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return std::nullopt;
        }
        const auto& emitters =
            app.diagnostic_scene_presentation_->sandbox->ambient_emitters;
        if (idx >= emitters.size())
            return std::nullopt;
        return SandboxSpatialEmitterTelemetry{
            .gain = emitters[idx].last_gain,
            .pan = emitters[idx].last_pan,
            .occluded = emitters[idx].last_occluded,
        };
    }

    [[nodiscard]] static std::size_t SandboxMovieSubtitleCount(
        const OmegaApp& app) noexcept
    {
        return app.telemetry_and_panel_state_ != nullptr
            ? app.telemetry_and_panel_state_->movie_subtitles.size()
            : 0U;
    }

    [[nodiscard]] static bool SandboxHasCaptionStripTexture(
        const OmegaApp& app) noexcept
    {
        return app.telemetry_and_panel_state_ != nullptr &&
            app.telemetry_and_panel_state_->caption_strip != nullptr &&
            app.telemetry_and_panel_state_->caption_strip->texture.valid();
    }

    [[nodiscard]] static std::string_view SandboxCaptionStripLastLine(
        const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->caption_strip == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->caption_strip->last_line;
    }

    [[nodiscard]] static std::size_t SandboxCaptionOverlayDrawListSize(
        const OmegaApp& app) noexcept
    {
        return app.telemetry_and_panel_state_ != nullptr
            ? app.telemetry_and_panel_state_->caption_overlay_draw_list.size()
            : 0U;
    }

    [[nodiscard]] static std::string SandboxCombatPrimaryFireCueName(const OmegaApp& app)
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return {};
        }
        return app.diagnostic_scene_presentation_->sandbox->combat_primary_fire_cue_name;
    }

    static void LoadSandboxMovieSubtitlesForStem(
        OmegaApp& app, const std::string_view stem) noexcept
    {
        app.LoadMovieSubtitlesForStem(stem);
    }

    static void AdvanceSandboxMovieSubtitles(
        OmegaApp& app, const std::uint64_t delta_ms) noexcept
    {
        app.AdvanceMovieSubtitles(delta_ms);
    }

    static void ClearSandboxMovieSubtitles(OmegaApp& app) noexcept
    {
        app.ClearMovieSubtitles();
    }

    [[nodiscard]] static bool InstallSyntheticWave59ActorsAndPoseSlots(
        OmegaApp& app) noexcept
    {
        if (app.host_ == nullptr || !app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return false;
        }
        try
        {
            auto& sb = *app.diagnostic_scene_presentation_->sandbox;
            content::LoadedSkinnedActorBundle bundle{};
            bundle.model.mesh.positions = {
                asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                asset::Float3IR{.x = 0.5F, .y = 0.0F, .z = 0.0F},
                asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.8F},
            };
            bundle.model.mesh.triangle_indices = {0U, 1U, 2U};
            bundle.part_uvs = {{0.0F, 0.0F}, {1.0F, 0.0F}, {0.0F, 1.0F}};
            bundle.part_ranges = {
                content::LoadedActorPartRange{
                    .first_index = 0U,
                    .index_count = 3U,
                    .texture_index = static_cast<std::size_t>(-1),
                },
            };
            asset::SkeletonIR skel{};
            skel.joints.push_back(asset::JointIR{.name = "root"});
            bundle.model.skeleton = std::move(skel);
            asset::SkinInfluenceIR inf{};
            inf.joint_indices[0U] = 0U;
            inf.weights[0U] = 1.0F;
            inf.used_influences = 1U;
            bundle.model.skin_influences = std::vector<asset::SkinInfluenceIR>(3U, inf);
            bundle.has_skeleton = true;
            bundle.decoded_part_count = 1U;
            bundle.total_triangles = 1U;

            static constexpr std::array<std::string_view, 8U> kClipNames{
                "stand", "walk", "crouch", "aim",
                "run_aim", "reload", "crouch_reload", "dead",
            };
            for (const std::string_view cname : kClipNames)
            {
                asset::CookedAnimationClipIR clip{};
                clip.clip_name.assign(cname);
                clip.duration_seconds = 1.0F;
                clip.looping = true;
                clip.joint_count = 1U;
                bundle.clips.push_back(std::move(clip));
            }

            const auto upload_single_mesh = [&]() -> std::optional<OmegaApp::UploadedIsoActorGpu> {
                auto uploaded = app.host_->UploadRenderMesh(runtime::RenderMeshUploadView{
                    .positions = bundle.model.mesh.positions,
                    .triangle_indices = bundle.model.mesh.triangle_indices,
                });
                if (!uploaded)
                    return std::nullopt;
                OmegaApp::UploadedIsoActorGpu gpu{};
                gpu.parts.push_back(OmegaApp::UploadedIsoActorPart{.mesh = *uploaded});
                gpu.total_triangles = 1U;
                return gpu;
            };

            auto player_gpu = upload_single_mesh();
            auto npc_base = upload_single_mesh();
            auto npc_ex0 = upload_single_mesh();
            auto npc_ex1 = upload_single_mesh();
            auto npc_ex2 = upload_single_mesh();
            if (!player_gpu || !npc_base || !npc_ex0 || !npc_ex1 || !npc_ex2)
            {
                auto release_opt = [&](std::optional<OmegaApp::UploadedIsoActorGpu>& g) {
                    if (!g)
                        return;
                    for (const auto& p : g->parts)
                    {
                        if (p.mesh.valid())
                            static_cast<void>(app.host_->ReleaseRenderMesh(p.mesh));
                    }
                    g.reset();
                };
                release_opt(npc_ex2);
                release_opt(npc_ex1);
                release_opt(npc_ex0);
                release_opt(npc_base);
                release_opt(player_gpu);
                return false;
            }

            sb.iso_actor_bundle = bundle;
            sb.iso_player_gpu = std::move(*player_gpu);
            sb.iso_player_pose_blend = {};
            sb.active_player_clip_index = 0U;

            auto& var = sb.npc_actor_variants[0U];
            var.model_stem = "SYNTH_GUARD";
            var.bundle = bundle;
            var.actor_gpu = std::move(*npc_base);
            var.extra_pose_gpus[0U] = std::move(*npc_ex0);
            var.extra_pose_gpus[1U] = std::move(*npc_ex1);
            var.extra_pose_gpus[2U] = std::move(*npc_ex2);
            var.pose_slot_count = 4U;
            var.bucket_to_slot = {0U, 1U, 0U, 0U, 0U, 0U};
            var.slot_clip_indices = {0U, 0U, 0U, 0U};
            var.slot_eval_times = {-1.0F, -1.0F, -1.0F, -1.0F};
            var.slot_pose_blends.fill({});
            sb.npc_actor_variant_count = 1U;

            if (sb.npc_count < 2U)
            {
                sb.npcs[1U] = sb.npcs[0U];
                sb.npcs[1U].character.position.x += 4.0F;
                sb.npc_count = 2U;
            }
            sb.npcs[0U].health.alive = true;
            sb.npcs[0U].health.hitpoints = 100.0F;
            sb.npcs[0U].awareness.state = gameplay::NpcState::Patrol;
            sb.npcs[1U].health.alive = false;
            sb.npcs[1U].health.hitpoints = 0.0F;
            sb.npc_variant_indices.fill(
                static_cast<std::uint8_t>(OmegaApp::Sandbox3DState::kMaxSandboxNpcActorVariants));
            sb.npc_variant_indices[0U] = 0U;
            sb.npc_variant_indices[1U] = 0U;
            sb.player_skin_dirty = true;
            sb.npc_skin_dirty = true;
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    // Exercise the single-texture representation with a real texture handle.
    // Leave the existing untextured NPC fixture and its shared pose slots alone.
    [[nodiscard]] static bool InstallSinglePlayerTexture(OmegaApp& app)
    {
        if (!app.host_ || !app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
            return false;
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (!sb.iso_actor_bundle || sb.iso_actor_bundle->part_ranges.size() != 1U ||
            !sb.iso_actor_bundle->part_textures.empty() || !sb.iso_player_gpu.textures.empty())
            return false;
        auto& bundle = *sb.iso_actor_bundle;
        bundle.texture = content::OwnedRgba8Texture{
            .width = 1U, .height = 1U, .rgba8_pixels = {16U, 160U, 240U, 255U}};
        sb.iso_player_gpu.textures.reserve(1U);
        auto handle = app.host_->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
            .width = 1U, .height = 1U,
            .pixels = std::as_bytes(std::span{bundle.texture->rgba8_pixels})});
        if (!handle)
            return false;
        sb.iso_player_gpu.textures.push_back(*handle);
        bundle.part_ranges.front().texture_index = 0U;
        sb.player_skin_dirty = true;
        return true;
    }

    [[nodiscard]] static bool PlayerDrawUsesExpectedTexture(
        const OmegaApp& app, const bool textured) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return false;
        const auto& gpu = app.diagnostic_scene_presentation_->sandbox->iso_player_gpu;
        if (gpu.parts.size() != 1U || !gpu.parts.front().mesh.valid())
            return false;
        for (const auto& draw : ActiveMeshDrawList(app).commands())
        {
            if (draw.mesh != gpu.parts.front().mesh)
                continue;
            return textured
                ? gpu.textures.size() == 1U && gpu.textures.front().valid() &&
                      draw.texture == gpu.textures.front()
                : !draw.texture.valid();
        }
        return false;
    }

    [[nodiscard]] static bool PlayerUsesSingleTexture(const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return false;
        const auto& gpu = app.diagnostic_scene_presentation_->sandbox->iso_player_gpu;
        return gpu.parts.size() == 1U && gpu.parts.front().texture_index == 0U &&
            gpu.textures.size() == 1U && gpu.textures.front().valid();
    }

    [[nodiscard]] static std::size_t SandboxActivePlayerClipIndex(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return 0U;
        return app.diagnostic_scene_presentation_->sandbox->active_player_clip_index;
    }

    [[nodiscard]] static std::uint8_t SandboxNpcVariantBucketSlot(
        const OmegaApp& app, const std::size_t variant_idx, const std::size_t bucket) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return 0U;
        const auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (variant_idx >= sb.npc_actor_variant_count || bucket >= 6U)
            return 0U;
        return sb.npc_actor_variants[variant_idx].bucket_to_slot[bucket];
    }

    [[nodiscard]] static std::size_t SandboxNpcVariantSlotClipIndex(
        const OmegaApp& app, const std::size_t variant_idx, const std::size_t slot_idx) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return 0U;
        const auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (variant_idx >= sb.npc_actor_variant_count || slot_idx >= 4U)
            return 0U;
        return sb.npc_actor_variants[variant_idx].slot_clip_indices[slot_idx];
    }

    static bool SetSandboxNpcVisualReloadRemainingForTest(
        OmegaApp& app, const std::size_t npc_idx, const float sec) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return false;
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (npc_idx >= sb.npc_visual_reload_states.size())
            return false;
        sb.npc_visual_reload_states[npc_idx].reload_remaining_seconds = sec;
        sb.npc_skin_dirty = true;
        return true;
    }

    [[nodiscard]] static bool SandboxNpcSkinDirty(const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return false;
        return app.diagnostic_scene_presentation_->sandbox->npc_skin_dirty;
    }

    static void SeedSandboxSidecarGunCurveForTest(OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return;
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        sb.weapon_curves_loaded = true;
        sb.sidecar_slot_weapon_archetypes[0U] = content::WeaponMeshArchetype::Marksman;
        sb.sidecar_slot_weapon_from_gun[0U] = true;
        sb.sidecar_slot_weapon_reload_durations[0U] = 1.65F;
        sb.sidecar_slot_weapon_spread_radians[0U] = 0.015F;
        sb.sidecar_slot_weapon_recoil_kick_radians[0U] = 0.045F;
        sb.sidecar_slot_weapon_effective_range[0U] = 450.0F;
        sb.sidecar_slot_weapon_base_damage[0U] = 55.0F;
        sb.sidecar_slot_weapon_fire_interval[0U] = 0.25F;
    }

    [[nodiscard]] static SandboxCheckpoint SnapshotSandboxCheckpointForTest(
        const OmegaApp& app)
    {
        return OmegaApp::SnapshotCheckpoint(*app.diagnostic_scene_presentation_->sandbox);
    }

    [[nodiscard]] static std::expected<void, std::string> ApplySandboxCheckpointForTest(
        OmegaApp& app, const SandboxCheckpoint& checkpoint)
    {
        return app.ApplySandboxCheckpoint(
            *app.diagnostic_scene_presentation_->sandbox, checkpoint);
    }

    [[nodiscard]] static gameplay::WeaponParams SandboxPlayerWeaponParams(
        const OmegaApp& app) noexcept
    {
        return app.diagnostic_scene_presentation_->sandbox->player_weapon_params;
    }

    [[nodiscard]] static gameplay::RecoilKickState SandboxRecoilKickState(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return {};
        return app.diagnostic_scene_presentation_->sandbox->recoil_kick_state;
    }

    [[nodiscard]] static float SandboxPlayerReloadAnimRemaining(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return 0.0F;
        return app.diagnostic_scene_presentation_->sandbox->player_reload_anim_remaining_seconds;
    }

    [[nodiscard]] static float SandboxMuzzleFlashRemaining(const OmegaApp& app) noexcept
    {
        return app.muzzle_flash_remaining_seconds_;
    }

    static void ClearSandboxMuzzleFlashForTest(OmegaApp& app) noexcept
    {
        app.muzzle_flash_remaining_seconds_ = 0.0F;
    }

    [[nodiscard]] static std::expected<void, std::string> StepSandboxSimOnlyForTest(
        OmegaApp& app, const Sandbox3DInput& input, const float dt)
    {
        return app.StepSandbox3DSimulationOnly(input, dt);
    }

    [[nodiscard]] static bool SeedSandboxCameraForwardSpatialEmitterForTest(
        OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return false;
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (!sb.realtime_audio_attached || !sb.realtime_audio_stream || sb.rt_fire_cue_clip.IsNull())
            return false;
        sb.player_yaw = 0.0F; // Player faces North (+Y)
        sb.camera_mode = Sandbox3DCameraMode::FreeFly;
        sb.free_fly_pose.position = sb.player_state.position;
        sb.free_fly_pose.yaw = -1.5707963F; // FreeFly forward = (-sin(-pi/2), cos(-pi/2)) = (+1, 0) East
        sb.free_fly_pose.pitch = 0.0F;
        sb.ambient_emitters.clear();
        sb.ambient_emitters.push_back(OmegaApp::Sandbox3DState::SpatialAmbientEmitter{
            .position = asset::Float3IR{
                .x = sb.player_state.position.x,
                .y = sb.player_state.position.y - 6.0F, // South (-Y): RIGHT of East-facing camera!
                .z = sb.player_state.position.z + 0.9F,
            },
            .mixer_clip = sb.fire_cue_clip,
            .rt_clip = sb.rt_fire_cue_clip,
            .cooldown_remaining_seconds = 0.0F,
        });
        return true;
    }

    static void ReleaseSandboxOpeningMovie(OmegaApp& app) noexcept
    {
        app.ReleaseOpeningMovieForFrontEnd();
    }

    [[nodiscard]] static std::pair<std::uint32_t, std::uint32_t>
    SandboxAudioClipCounts(const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return {0U, 0U};
        }
        const auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        const std::uint32_t mixer_clips =
            sb.audio_mixer ? sb.audio_mixer->LoadedClipCount() : 0U;
        const std::uint32_t rt_clips =
            sb.realtime_audio_stream ? sb.realtime_audio_stream->LoadedClipCount() : 0U;
        return {mixer_clips, rt_clips};
    }

    static void SetSandboxPlayerPosition(
        OmegaApp& app, const asset::Float3IR& pos) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
            return;
        app.diagnostic_scene_presentation_->sandbox->player_state.position = pos;
    }

    static const LevelAudioPreview& AudioPreview(const OmegaApp& app)
    {
        return app.diagnostic_scene_presentation_->sandbox->audio_preview;
    }

    // The same call the inspector input path makes, without the key plumbing.
    static bool PreviewAction(OmegaApp& app, const omega::app::LevelAudioAction action)
    {
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        return sb.audio_preview.Handle(action,
            sb.realtime_audio_attached ? sb.realtime_audio_stream.get() : nullptr,
            [&](const std::size_t ordinal, const omega::runtime::AudioClipHandle prior) {
                return app.LoadLevelAudioPreviewClip(sb, ordinal, prior);
            });
    }

    // Moves the selection with the public Previous/Next actions only.
    static void SelectPreview(OmegaApp& app, const std::size_t ordinal)
    {
        const auto count = AudioPreview(app).count;
        while (ordinal < count && AudioPreview(app).selected != ordinal)
            (void)PreviewAction(app, omega::app::LevelAudioAction::Next);
    }

    static std::size_t AudioIndexSize(const OmegaApp& app)
    {
        const auto& index = app.diagnostic_scene_presentation_->sandbox->audio_index;
        return index ? index->size() : 0U;
    }

    static std::size_t RememberedLevelCount(const OmegaApp& app)
    {
        const auto& slots = app.diagnostic_scene_presentation_->sandbox->level_model_counts;
        return static_cast<std::size_t>(std::count_if(slots.begin(), slots.end(),
            [](const auto& slot) { return slot.has_value(); }));
    }

    static bool TestLocalModelCounts()
    {
        auto scene = std::make_unique<OmegaApp::Sandbox3DState>();
        scene->available_level_codes = {"ALPHA", "BETA"};
        scene->active_level_code = "ALPHA";
        using Counts = content::MountedModelInventory;
        std::optional<Counts> response;
        unsigned scans = 0U;
        const auto read = [&](std::string_view code) -> std::optional<Counts> {
            ++scans;
            return code == scene->active_level_code ? response : std::nullopt;
        };
        if (scene->InspectLocalModels(read))
            return false;
        for (const auto incomplete : {Counts{.failed = 1U}, Counts{.archive_failures = 1U},
                 Counts{.archive_skipped = 1U}, Counts{.truncated = true}})
        {
            response = incomplete;
            if (!scene->InspectLocalModels(read) || scene->level_model_counts[0])
                return false;
        }
        response = Counts{.skm = 3U, .candidates = 3U};
        const auto complete = scene->InspectLocalModels(read);
        response.reset();
        const auto cached = scene->InspectLocalModels(read);
        if (!complete || !cached || cached->skm != 3U || scans != 6U)
            return false;
        // Zero is also the fallback ordinal for a missing code.
        scene->active_level_code = "BETA";
        if (scene->InspectLocalModels(read) || scans != 7U)
            return false;
        scene->active_level_index = 1U;
        response = Counts{};
        if (!scene->InspectLocalModels(read) || !scene->InspectLocalModels(read) || scans != 8U)
            return false;
        scene->active_level_index = static_cast<std::uint32_t>(scene->level_model_counts.size());
        scene->available_level_codes.resize(scene->active_level_index + 1U, "BETA");
        if (!scene->InspectLocalModels(read) || !scene->InspectLocalModels(read) || scans != 10U)
            return false;
        scene = std::make_unique<OmegaApp::Sandbox3DState>();
        scene->available_level_codes = {"ALPHA"};
        scene->active_level_code = "ALPHA";
        response.reset();
        return !scene->InspectLocalModels(read) && scans == 11U;
    }

    static void SetSandboxPlayerDeadAirborne(
        OmegaApp& app, const asset::Float3IR& pos,
        const asset::Float3IR& vel) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
            return;
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        sb.player_health.hitpoints = 0.0F;
        sb.player_health.alive = false;
        sb.player_state.position = pos;
        sb.player_state.velocity = vel;
        sb.player_state.grounded = false;
    }

    // Exercise the input-mode gate after startup without constructing a
    // network session or binding a socket.
    static void SetCheckpointHostMode(OmegaApp& app, const bool enabled)
    {
        if (enabled)
            app.mp_host_port_ = std::uint16_t{12001};
        else
            app.mp_host_port_.reset();
    }

    static bool ResetAgentScene(OmegaApp& app, const std::string_view code)
    {
        return app.ResetPcAgentScene(code);
    }

    // Query the mounted fixture's first character without needing a disc
    // menu. The normal activation and storage paths build its catalog.
    static std::optional<SandboxCheckpoint> PreviewAgentSave(
        OmegaApp& app, const std::string_view level, const bool opt_in = true)
    {
        if (level.size() > kFrontEndLabelCells)
            return std::nullopt;
        PcAgentMenu menu{};
        menu.page = PcAgentPage::Confirm;
        menu.owner = app.active_profile_id_;
        menu.characters = app.front_end_character_startup_model_;
        auto& label = menu.resume_level.emplace();
        label.length = static_cast<std::uint8_t>(level.size());
        std::copy(level.begin(), level.end(), label.cells.begin());
        const auto previous = app.pc_agents_enabled_;
        app.pc_agents_enabled_ = opt_in;
        auto result = app.ReadPcAgentCheckpoint(menu);
        app.pc_agents_enabled_ = previous;
        return result;
    }

    static void SetMountedCheckpointDynamicValues(OmegaApp& app, const bool changed)
    {
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        sb.player_state.position = {.x = changed ? 5.0F : 2.0F, .y = 3.0F, .z = 1.0F};
        sb.player_state.velocity = {};
        sb.player_state.grounded = true;
        sb.player_health.hitpoints = changed ? 50.0F : 75.0F;
        sb.player_health.alive = true;
        sb.player_yaw = changed ? 0.75F : 0.25F;
        sb.player_anim_time = changed ? 0.5F : 0.125F;
        sb.player_walk_blend = changed ? 0.8F : 0.2F;
    }

    static void SetSandboxNpcEngagingAt(
        OmegaApp& app, const std::size_t index, const asset::Float3IR& pos,
        const asset::Float3IR& facing) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
            return;
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (index >= sb.npc_count)
            return;
        sb.npcs[index].character.position = pos;
        sb.npcs[index].facing = facing;
        sb.npcs[index].awareness.state = gameplay::NpcState::Chasing;
        sb.npcs[index].awareness.has_last_seen = true;
        sb.npcs[index].awareness.last_seen_player_pos = sb.player_state.position;
        sb.npcs[index].awareness.timer = 0.0F;
    }

    static void NeutralizeAllSandboxNpcs(OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
            return;
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        for (std::uint32_t i = 0U; i < sb.npc_count; ++i)
        {
            sb.npcs[i].health.hitpoints = 0.0F;
            sb.npcs[i].health.alive = false;
        }
    }

    [[nodiscard]] static std::expected<OmegaApp::SandboxBoxProjectedMesh, std::string>
    BuildBoxProjectedMesh(
        const std::span<const asset::Float3IR> positions,
        const std::span<const std::uint32_t> triangle_indices,
        const float uv_scale = 0.125F)
    {
        return OmegaApp::BuildSandboxBoxProjectedMesh(
            positions, triangle_indices, uv_scale);
    }

    [[nodiscard]] static const runtime::RenderDrawList& ActiveOverlayDrawList(
        const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndDrawList();
    }

    [[nodiscard]] static runtime::RenderTextureHandle DiagnosticActorMarkerTexture(
        const OmegaApp& app) noexcept
    {
        return app.diagnostic_actor_marker_texture_;
    }

    [[nodiscard]] static runtime::RenderTextureHandle SandboxHudTexture(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
            return {};
        return app.diagnostic_scene_presentation_->sandbox->hud_texture_handle;
    }

    [[nodiscard]] static runtime::RenderMeshHandle SandboxNpcMeshHandle(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
            return {};
        return app.diagnostic_scene_presentation_->sandbox->npc_mesh_handle;
    }

    [[nodiscard]] static runtime::RenderMeshHandle SandboxNpcAlertMeshHandle(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
            return {};
        return app.diagnostic_scene_presentation_->sandbox->npc_alert_mesh_handle;
    }

    [[nodiscard]] static runtime::RenderMeshHandle SandboxNpcNeutralizedMeshHandle(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
            return {};
        return app.diagnostic_scene_presentation_->sandbox->npc_neutralized_mesh_handle;
    }

    [[nodiscard]] static runtime::RenderMeshHandle SandboxRemotePeerMeshHandle(
        const OmegaApp& app, const std::size_t index) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox ||
            index >= OmegaApp::Sandbox3DState::kMaximumSandboxRemotePeers)
        {
            return {};
        }
        return app.diagnostic_scene_presentation_->sandbox
            ->mp_remote_peer_mesh_handles[index];
    }

    [[nodiscard]] static bool InstallSyntheticSandboxPeerWeaponsForTest(
        OmegaApp& app,
        runtime::RenderMeshHandle& out_wpn0,
        runtime::RenderMeshHandle& out_wpn1) noexcept
    {
        if (app.host_ == nullptr || !app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return false;
        }
        static constexpr std::array<asset::Float3IR, 3U> kTriA{{
            {.x = 0.0F, .y = 0.0F, .z = 0.0F},
            {.x = 0.35F, .y = 0.0F, .z = 0.0F},
            {.x = 0.0F, .y = 0.85F, .z = 0.15F},
        }};
        static constexpr std::array<asset::Float3IR, 3U> kTriB{{
            {.x = 0.0F, .y = 0.0F, .z = 0.0F},
            {.x = 0.22F, .y = 0.0F, .z = 0.0F},
            {.x = 0.0F, .y = 0.42F, .z = 0.12F},
        }};
        static constexpr std::array<std::uint32_t, 3U> kIdx{0U, 1U, 2U};
        try
        {
            auto actor_m = app.host_->UploadRenderMesh(runtime::RenderMeshUploadView{
                .positions = kTriA, .triangle_indices = kIdx});
            auto w0 = app.host_->UploadRenderMesh(runtime::RenderMeshUploadView{
                .positions = kTriA, .triangle_indices = kIdx});
            auto w1 = app.host_->UploadRenderMesh(runtime::RenderMeshUploadView{
                .positions = kTriB, .triangle_indices = kIdx});
            if (!actor_m || !w0 || !w1)
                return false;
            auto& pres = *app.diagnostic_scene_presentation_;
            auto& sb = *pres.sandbox;
            sb.iso_player_gpu.parts.push_back(OmegaApp::UploadedIsoActorPart{
                .mesh = *actor_m,
            });
            sb.iso_player_gpu.total_triangles = 1U;
            sb.iso_player_gpu.hand_grip_transform = asset::kIdentityMatrix4x4IR;
            pres.player_weapons[0U] = OmegaApp::UploadedIsoWeaponGpu{
                .mesh = *w0,
                .archetype = content::WeaponMeshArchetype::Carbine,
            };
            pres.player_weapons[1U] = OmegaApp::UploadedIsoWeaponGpu{
                .mesh = *w1,
                .archetype = content::WeaponMeshArchetype::Sidearm,
            };
            pres.player_weapon_count = 2U;
            out_wpn0 = *w0;
            out_wpn1 = *w1;
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    [[nodiscard]] static bool SetSandboxActiveLoadoutSlotForTest(
        OmegaApp& app, const gameplay::LoadoutSlot slot) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return false;
        }
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        const auto selected = gameplay::SelectActiveSlot(sb.loadout, slot);
        if (!selected)
            return false;
        sb.loadout = *selected;
        return true;
    }

    [[nodiscard]] static std::optional<std::uint8_t> SandboxRemotePeerFlags(
        const OmegaApp& app, const std::size_t index) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox ||
            index >= OmegaApp::Sandbox3DState::kMaximumSandboxRemotePeers)
        {
            return std::nullopt;
        }
        const auto& peer =
            app.diagnostic_scene_presentation_->sandbox->mp_remote_peers[index];
        if (!peer.has_pose)
            return std::nullopt;
        return peer.interpolated_pose.flags;
    }

    static bool AddSecondLivingNpcAndNeutralizeFirst(OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return false;
        }
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (sb.npc_count != 1U)
            return false;
        sb.npcs[1U] = sb.npcs[0U];
        sb.npcs[1U].character.position.x += 6.0F;
        sb.npcs[1U].health = gameplay::HealthState{.hitpoints = 24.0F, .alive = true};
        sb.npcs[0U].health = gameplay::HealthState{.hitpoints = 0.0F, .alive = false};
        sb.npc_count = 2U;
        return true;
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

    static void SetDiagnosticProgressLevel(OmegaApp& app,
        const std::string_view active_code,
        const std::span<const std::string> mounted_codes,
        const std::uint32_t hits, const bool cooked = false, const bool fallback = false)
    {
        auto& sandbox = *app.diagnostic_scene_presentation_->sandbox;
        sandbox.active_level_code = active_code;
        sandbox.uses_cooked_package_geometry = cooked;
        sandbox.uses_loaded_level_geometry = cooked || (!fallback && !active_code.empty());
        sandbox.player_hits_landed = hits;
        if (!mounted_codes.empty())
            app.SyncBriefingRoomToMountedLevels(mounted_codes, active_code);
    }

    static void PersistDiagnosticProgress(OmegaApp& app) noexcept
    {
        app.TryPersistSandboxCampaignProgress();
    }

    [[nodiscard]] static runtime::CookedGenerationId CookedCacheActiveGeneration(
        const OmegaApp& app) noexcept
    {
        return app.cooked_asset_cache_ ? app.cooked_asset_cache_->ActiveGeneration() : 0U;
    }

    [[nodiscard]] static bool ReplaceCookedCacheWithTightBudget(
        OmegaApp& app, const std::uint32_t max_total_chunks)
    {
        auto tight = runtime::CookedAssetCache::Create(runtime::CookedAssetCacheConfig{
            .maximum_generations = 8U,
            .maximum_total_chunks = max_total_chunks,
            .maximum_total_bytes = 64ULL * 1024ULL * 1024ULL,
        });
        if (!tight)
            return false;
        app.cooked_asset_cache_.emplace(std::move(*tight));
        return true;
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

    [[nodiscard]] static const runtime::RenderMeshDrawList& ActiveMeshDrawList(
        const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndMeshDrawList();
    }

    [[nodiscard]] static std::uint32_t SandboxJumpAction() noexcept
    {
        return OmegaApp::kSandboxJumpAction;
    }

    [[nodiscard]] static std::optional<std::pair<asset::Matrix4x4IR, asset::Matrix4x4IR>>
    SandboxActorFacingMatrices(const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
            return std::nullopt;
        const auto& presentation = *app.diagnostic_scene_presentation_;
        const auto world_to_clip = runtime::ComposeObjectToClip(
            presentation.camera, asset::kIdentityMatrix4x4IR);
        if (!world_to_clip)
            return std::nullopt;
        const auto player_mesh = presentation.sandbox->player_mesh_handle;
        for (const auto& command : app.CurrentFrontEndMeshDrawList().commands())
        {
            if (command.mesh == player_mesh)
                return std::pair{command.object_to_clip, *world_to_clip};
        }
        return std::nullopt;
    }

    [[nodiscard]] static std::uint32_t SandboxMouseLookToggleAction() noexcept
    {
        return OmegaApp::kSandboxMouseLookToggleAction;
    }

    [[nodiscard]] static std::uint32_t SandboxNextLevelAction() noexcept
    {
        return OmegaApp::kSandboxNextLevelAction;
    }

    [[nodiscard]] static std::uint32_t SandboxPrevLevelAction() noexcept
    {
        return OmegaApp::kSandboxPrevLevelAction;
    }

    [[nodiscard]] static std::uint32_t SandboxSprintAction() noexcept
    {
        return OmegaApp::kSandboxSprintAction;
    }

    [[nodiscard]] static std::uint32_t SandboxCrouchAction() noexcept
    {
        return OmegaApp::kSandboxCrouchAction;
    }

    [[nodiscard]] static std::uint32_t SandboxAimAction() noexcept
    {
        return OmegaApp::kSandboxAimAction;
    }

    [[nodiscard]] static std::uint32_t SandboxBriefingPrevAction() noexcept
    {
        return OmegaApp::kSandboxBriefingPrevAction;
    }

    [[nodiscard]] static std::uint32_t SandboxBriefingNextAction() noexcept
    {
        return OmegaApp::kSandboxBriefingNextAction;
    }

    [[nodiscard]] static std::uint32_t SandboxBriefingDeployAction() noexcept
    {
        return OmegaApp::kSandboxBriefingDeployAction;
    }

    [[nodiscard]] static std::optional<float> SandboxTriggerVisualFloorZ(
        const OmegaApp& app, const std::size_t index) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return std::nullopt;
        }
        const auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (index >= sb.trigger_count)
            return std::nullopt;
        return sb.triggers[index].visual_floor_z;
    }

    [[nodiscard]] static bool SetBriefingScenesForTesting(
        OmegaApp& app, std::vector<BriefingSceneEntry> scenes)
    {
        if (app.telemetry_and_panel_state_ == nullptr)
            return false;
        return app.telemetry_and_panel_state_->briefing_room_session
            .SetScenes(std::move(scenes))
            .has_value();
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

    [[nodiscard]] static std::uint32_t SandboxNpcCount(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return 0U;
        }
        return app.diagnostic_scene_presentation_->sandbox->npc_count;
    }

    [[nodiscard]] static std::optional<gameplay::CharacterState> SandboxNpcState(
        const OmegaApp& app, const std::size_t index) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return std::nullopt;
        }
        const auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (index >= sb.npc_count)
            return std::nullopt;
        return sb.npcs[index].character;
    }

    [[nodiscard]] static std::uint32_t SandboxNpcPatrolWaypointCount(
        const OmegaApp& app, const std::size_t index) noexcept
    {
        if (!app.diagnostic_scene_presentation_ ||
            !app.diagnostic_scene_presentation_->sandbox)
        {
            return 0U;
        }
        const auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        if (index >= sb.npc_count)
            return 0U;
        return sb.npcs[index].patrol_waypoint_count;
    }

    [[nodiscard]] static bool HostRelativeMouseMode(const OmegaApp& app) noexcept
    {
        return app.host_ != nullptr && app.host_->RelativeMouseMode();
    }

    [[nodiscard]] static bool HasInputBinding(
        const OmegaApp& app, const runtime::InputDevice device,
        const std::uint16_t code, const std::uint32_t action) noexcept
    {
        if (!app.input_)
            return false;
        for (const runtime::InputBinding& binding :
             app.input_->bindings().bindings())
        {
            if (binding.device == device && binding.code == code &&
                binding.action == action)
            {
                return true;
            }
        }
        return false;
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

    [[nodiscard]] static runtime::FrameSchedulerState SchedulerSnapshot(
        const OmegaApp& app) noexcept
    {
        return app.frame_scheduler_->Snapshot();
    }

    [[nodiscard]] static std::optional<std::chrono::nanoseconds> ElapsedOverride(
        const OmegaApp& app) noexcept
    {
        return app.next_run_elapsed_override_for_testing_;
    }

    [[nodiscard]] static std::expected<void, std::string> AdoptLevelContent(
        OmegaApp& app, std::unique_ptr<runtime::ContentStartupState> content)
    {
        return app.AdoptLevelContent(std::move(content));
    }

    [[nodiscard]] static AudioServiceSnapshot AudioSnapshot(
        const OmegaApp& app) noexcept
    {
        return app.audio_ ? app.audio_->Snapshot() : AudioServiceSnapshot{};
    }

    [[nodiscard]] static runtime::RenderClearColorRgba8 ActiveClearColor(
        const OmegaApp& app) noexcept
    {
        return app.CurrentRenderClearColor();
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

    static void ReleaseDiagnosticScene(OmegaApp& app) noexcept
    {
        app.ReleaseDiagnosticScenePresentation();
    }

    static void ReleaseSdlServicesBeforePeerQuit(OmegaApp& app) noexcept
    {
        app.ReleaseDiagnosticScenePresentation();
        app.ReleaseCharacterPresentation(app.first_character_presentation_);
        app.ReleaseCharacterPresentation(app.character_presentation_);
        app.ReleaseOpeningMovieForFrontEnd();
        app.retail_front_end_draw_list_ = {};
        app.retail_front_end_ready_ = false;
        app.diagnostic_asset_topology_draw_list_ = {};
        app.diagnostic_controls_draw_list_ = {};
        app.diagnostic_actor_draw_list_ = {};
        app.diagnostic_hidden_draw_list_ = {};
        if (app.host_ != nullptr)
        {
            auto rel = [&](runtime::RenderTextureHandle& h) noexcept {
                if (h.valid())
                {
                    try
                    {
                        static_cast<void>(app.host_->ReleaseTexture(h));
                    }
                    catch (...)
                    {
                    }
                    h = {};
                }
            };
            rel(app.opening_movie_texture_);
            rel(app.retail_front_end_texture_);
            app.retail_front_end_texture_valid_ = false;
            rel(app.diagnostic_asset_transfer_texture_);
            rel(app.diagnostic_asset_topology_texture_);
            rel(app.diagnostic_controls_texture_);
            if (app.first_profile_presentation_)
            {
                rel(app.first_profile_presentation_->profiles_texture);
                rel(app.first_profile_presentation_->main_texture);
            }
            rel(app.front_end_presentation_.profiles_texture);
            rel(app.front_end_presentation_.main_texture);
            rel(app.diagnostic_actor_marker_texture_);
            rel(app.diagnostic_texture_);
        }
        app.host_.reset();
        app.audio_.reset();
        app.sdl_input_.reset();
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

    [[nodiscard]] static bool SandboxPlayerActiveClipIsCrouch(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return false;
        return app.diagnostic_scene_presentation_->sandbox->iso_player_gpu.active_clip_is_crouch;
    }

    static void SetSandboxMountedHudFlagForTest(
        OmegaApp& app, const bool enabled) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return;
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        sb.uses_loaded_level_geometry = enabled;
        sb.uses_cooked_package_geometry = false;
        sb.active_level_code = enabled ? "MINSK" : std::string{};
    }

    static void RefreshSandboxEnhancedHudForTest(OmegaApp& app) noexcept
    {
        app.RefreshEnhancedTacticalHud();
    }

    [[nodiscard]] static std::span<const std::uint8_t> SandboxEnhancedHudPixels(
        const OmegaApp& app) noexcept
    {
        if (app.telemetry_and_panel_state_ == nullptr ||
            app.telemetry_and_panel_state_->enhanced_hud == nullptr)
        {
            return {};
        }
        return app.telemetry_and_panel_state_->enhanced_hud->pixels;
    }

    static void SetSandboxHudTestStatesForTest(
        OmegaApp& app, const bool crouching, const float reload_remaining,
        const bool aiming, const float recoil_pitch) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return;
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        sb.player_crouching = crouching;
        sb.player_reload_anim_remaining_seconds = reload_remaining;
        sb.player_aiming = aiming;
        sb.recoil_kick_state.pitch_radians = recoil_pitch;
        sb.recoil_kick_state.yaw_jitter_radians = 0.0F;
    }

    [[nodiscard]] static std::string SandboxAudioCaptionBadgeForTest(
        const OmegaApp& app)
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return {};
        return std::string{app.diagnostic_scene_presentation_->sandbox->audio_caption_badge};
    }

    static void SandboxDrainActiveMagazineForTest(OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return;
        auto& loadout = app.diagnostic_scene_presentation_->sandbox->loadout;
        while (auto fired = gameplay::FireActiveWeapon(loadout))
            loadout = fired->loadout;
    }

    static bool InjectSyntheticRemotePeerPoseForTest(
        OmegaApp& app, const std::uint8_t flags) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return false;
        auto& sb = *app.diagnostic_scene_presentation_->sandbox;
        sb.mp_remote_peer_count = 1U;
        sb.mp_remote_peers[0U].has_pose = true;
        sb.mp_remote_peers[0U].interpolated_pose = multiplayer::SandboxActorPoseFrame{
            .peer_slot = 1U,
            .tick = 10U,
            .pos = {sb.player_state.position.x + 2.5F, sb.player_state.position.y, sb.player_state.position.z},
            .yaw_radians = 0.0F,
            .anim_phase = 0.25F,
            .hp = 100.0F,
            .flags = flags,
            .objective_mask = 0U,
        };
        return app.RefreshSandbox3DDrawList().has_value();
    }

    [[nodiscard]] static std::size_t SandboxRemotePeerActiveClipIndexForTest(
        const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return 999U;
        return app.diagnostic_scene_presentation_->sandbox->mp_remote_peer_pose_slots[0U]
            .active_clip_index;
    }

    [[nodiscard]] static std::optional<content::AgentAppearanceSpec>
    SandboxIsoPlayerCustomAppearanceForTest(const OmegaApp& app) noexcept
    {
        if (!app.diagnostic_scene_presentation_ || !app.diagnostic_scene_presentation_->sandbox)
            return std::nullopt;
        const auto& gpu = app.diagnostic_scene_presentation_->sandbox->iso_player_gpu;
        if (!gpu.player_custom_appearance)
            return std::nullopt;
        return gpu.player_appearance;
    }

    static void CommitCustomAgentAppearanceForTest(
        OmegaApp& app, const content::AgentAppearanceSpec& spec) noexcept
    {
        app.CommitCustomAgentAppearance(spec);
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

constexpr omega::runtime::RenderClearColorRgba8 kExpectedTactical3DClearColor{
    .red = 10U,
    .green = 15U,
    .blue = 26U,
    .alpha = 255U,
};

[[nodiscard]] std::size_t CountNonClearPixels(
    const std::span<const omega::runtime::RenderClearColorRgba8> pixels,
    const omega::runtime::RenderClearColorRgba8 clear_color =
        kExpectedTactical3DClearColor) noexcept
{
    std::size_t count = 0U;
    for (const auto& pixel : pixels)
    {
        if (pixel != clear_color)
            ++count;
    }
    return count;
}

[[nodiscard]] std::size_t CountExactPixels(
    const std::span<const omega::runtime::RenderClearColorRgba8> pixels,
    const omega::runtime::RenderClearColorRgba8 target_color) noexcept
{
    std::size_t count = 0U;
    for (const auto& pixel : pixels)
    {
        if (pixel == target_color)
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

void TestFixedCaptureStep(const omega::runtime::RuntimeSettings& settings)
{
    // Keep the real screenshot writer inside this test's owned temporary tree.
    GeneratedSandboxContentTree tree;
    class ScopedScreenshotRoot final
    {
    public:
        explicit ScopedScreenshotRoot(const std::filesystem::path& root)
        {
#if defined(_WIN32)
            wchar_t* previous = nullptr;
            std::size_t size = 0;
            if (_wdupenv_s(&previous, &size, L"LOCALAPPDATA") != 0)
                return;
            if (previous != nullptr)
                previous_ = previous;
            std::free(previous);
            ready = _wputenv_s(L"LOCALAPPDATA", root.c_str()) == 0;
#else
            if (const char* previous = std::getenv(name))
                previous_ = previous;
            ready = setenv(name, root.c_str(), 1) == 0;
#endif
        }
        ~ScopedScreenshotRoot()
        {
            if (!ready)
                return;
#if defined(_WIN32)
            Check(_wputenv_s(L"LOCALAPPDATA", previous_ ? previous_->c_str() : L"") == 0,
                "fixed capture restores the original screenshot environment");
#else
            Check((previous_ ? setenv(name, previous_->c_str(), 1) : unsetenv(name)) == 0,
                "fixed capture restores the original screenshot environment");
#endif
        }
        bool ready = false;
    private:
#if defined(_WIN32)
        std::optional<std::wstring> previous_;
#else
#if defined(__APPLE__)
        const char* name = "HOME";
#else
        const char* name = "XDG_DATA_HOME";
#endif
        std::optional<std::string> previous_;
#endif
    } screenshot_root(tree.root());
    Check(tree.ready() && screenshot_root.ready,
        "fixed capture screenshot root is isolated before any Run call");
    if (!tree.ready() || !screenshot_root.ready)
        return;

    using Start = omega::app::OmegaAppStartMode;
    {
        auto plain_config = omega::runtime::ParseConfigText("");
        Check(plain_config.has_value(), "non-sandbox fixed capture config parses");
        if (plain_config)
        {
            auto plain = Access::CreateNonSandbox(std::move(*plain_config), settings, {});
            Check(plain.has_value(), "non-sandbox fixed capture fixture creates");
            if (plain)
            {
                const auto scheduler = Access::SchedulerSnapshot(*plain);
                const auto mode = plain->front_end_state().mode;
                Check(!plain->Run(1, 1, Start::ProjectDiagnosticPlay, true) &&
                          Access::SchedulerSnapshot(*plain) == scheduler &&
                          plain->front_end_state().mode == mode,
                    "fixed capture rejects apps without explicit sandbox before startup mutation");
            }
        }
    }
    {
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "fixed capture config parses");
        if (!config)
            return;
        auto created = Access::CreateSandbox(std::move(*config), settings, {}, false);
        Check(created.has_value(), "fixed capture synthetic sandbox creates");
        if (!created)
            return;
        auto& app = *created;
        const auto rejected = [&](const int frames, const int screenshot, const Start start) {
            Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
            const auto scheduler = Access::SchedulerSnapshot(app);
            const auto mode = app.front_end_state().mode;
            const auto sandbox = app.sandbox_3d_snapshot();
            const auto run = app.Run(frames, screenshot, start, true);
            Check(!run, "fixed capture rejects settings outside its finite explicit sandbox contract");
            Check(Access::SchedulerSnapshot(app) == scheduler &&
                      app.front_end_state().mode == mode && sandbox &&
                      app.sandbox_3d_snapshot() &&
                      sandbox->player_state == app.sandbox_3d_snapshot()->player_state &&
                      Access::ElapsedOverride(app) == std::chrono::nanoseconds::zero(),
                "fixed capture rejection preserves scheduler, front end, player and elapsed override");
        };
        rejected(0, 1, Start::ProjectDiagnosticPlay);
        rejected(-1, 1, Start::ProjectDiagnosticPlay);
        rejected(1, -1, Start::ProjectDiagnosticPlay);
        rejected(1, 0, Start::ProjectDiagnosticPlay);
        rejected(1, 2, Start::ProjectDiagnosticPlay);
        rejected(1, 1, Start::CurrentFrontEnd);
        const auto normal_after_rejection = app.Run(1);
        Check(normal_after_rejection && normal_after_rejection->rendered_frames == 1 &&
                  normal_after_rejection->input_frames == 1U &&
                  normal_after_rejection->planned_simulation_steps == 0U &&
                  normal_after_rejection->executed_simulation_steps == 0U,
            "normal Run still consumes the elapsed override retained by rejected fixed capture");
    }

    // An explicit diagnostic launch can only be consumed once per app.
    std::optional<omega::gameplay::CharacterState> fixed_reference;
    for (const auto& [frames, live_input] :
        {std::pair{1, false}, std::pair{4, false}, std::pair{4, true}})
    {
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "fixed capture config parses");
        if (!config)
            return;
        auto created = Access::CreateSandbox(std::move(*config), settings, {}, false);
        Check(created.has_value(), "fixed capture synthetic sandbox creates");
        if (!created)
            return;
        auto& app = *created;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
        if (live_input)
        {
            for (const auto key : {SDL_SCANCODE_RETURN, SDL_SCANCODE_F6, SDL_SCANCODE_F12})
                Check(PushKey(key, true) && PushKey(key, false),
                    "fixed capture receives a live key tap");
            Check(PushKey(SDL_SCANCODE_W, true), "fixed capture receives held movement");
        }
        const auto run = app.Run(frames, frames, Start::ProjectDiagnosticPlay, true);
        Check(run && run->rendered_frames == frames &&
                  run->input_frames == static_cast<std::uint64_t>(frames) &&
                  run->planned_simulation_steps == static_cast<std::uint64_t>(frames) &&
                  run->executed_simulation_steps == static_cast<std::uint64_t>(frames) &&
                  run->clamped_frame_count == 0U && run->dropped_time_frame_count == 0U &&
                  !run->quit_requested,
            "fixed capture advances exactly one simulation and input step per rendered frame");
        if (frames == 4 && !live_input && app.sandbox_3d_snapshot())
            fixed_reference = app.sandbox_3d_snapshot()->player_state;
        if (live_input)
        {
            const auto scene = app.sandbox_3d_snapshot();
            Check(scene && fixed_reference && scene->player_state == *fixed_reference &&
                      scene->checkpoint_capture_count == 0U &&
                      app.front_end_state().mode == omega::app::FrontEndMode::DiagnosticPlay,
                "fixed capture ignores live movement, menu and checkpoint commands");
        }
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
        const auto normal = app.Run(1);
        Check(normal && normal->rendered_frames == 1 && normal->input_frames == 1U &&
                  normal->planned_simulation_steps == 0U && normal->executed_simulation_steps == 0U,
            "fixed capture clock does not leak into subsequent normal Run");
        if (live_input)
        {
            Check(PushKey(SDL_SCANCODE_W, false) && PushKey(SDL_SCANCODE_F6, true) &&
                      PushKey(SDL_SCANCODE_F6, false), "normal input follows fixed capture");
            Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
            const auto interactive = app.Run(1);
            const auto scene = app.sandbox_3d_snapshot();
            Check(interactive && scene && scene->checkpoint_capture_count == 1U,
                "ordinary play receives fresh actions after the fixed capture");
        }
        Access::ReleaseDiagnosticScene(app);
    }
    // Termination must remain available even when live controls are ignored.
    {
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "fixed capture quit config parses");
        if (!config)
            return;
        auto created = Access::CreateSandbox(std::move(*config), settings, {}, false);
        Check(created.has_value(), "fixed capture quit fixture creates");
        if (!created)
            return;
        Check(PushKey(SDL_SCANCODE_F10, true) && PushKey(SDL_SCANCODE_F10, false),
            "fixed capture quit event queues");
        const auto quit = created->Run(4, 4, Start::ProjectDiagnosticPlay, true);
        Check(quit && quit->quit_requested && quit->rendered_frames == 0,
            "fixed capture respects explicit quit before rendering");
        Access::ReleaseDiagnosticScene(*created);
    }
    omega::app::ScreenshotSearchRoots roots;
    roots.local_app_data = tree.root();
    roots.xdg_data_home = tree.root();
    roots.home = tree.root();
    const auto directory = omega::app::ResolveDefaultScreenshotDirectory(
        omega::app::HostScreenshotPlatform(), roots);
    std::error_code error;
    Check(directory &&
              std::filesystem::file_size(*directory / "screenshot-000001.bmp", error) ==
                  omega::app::kScreenshotBmpByteCount && !error &&
              std::filesystem::file_size(*directory / "screenshot-000002.bmp", error) ==
                  omega::app::kScreenshotBmpByteCount && !error &&
              std::filesystem::file_size(*directory / "screenshot-000003.bmp", error) ==
                  omega::app::kScreenshotBmpByteCount && !error &&
              !std::filesystem::exists(*directory / "screenshot-000004.bmp"),
        "three fixed captures write exactly three bounded screenshots despite live F12 and quit");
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
                          snap0->bvh_active &&
                          snap0->bvh_node_count >= 1U &&
                          !snap0->follow_camera_clipped &&
                          snap0->hud_active &&
                          snap0->hud_text.find("AMMO 6/18") != std::string::npos &&
                          snap0->hud_text.find("SLOT 1") != std::string::npos &&
                          snap0->hud_text.find("CAM FOLLOW") != std::string::npos &&
                          snap0->hud_text.find("OBJ 0/2") != std::string::npos &&
                          snap0->hud_text.find("PH 1/2") != std::string::npos &&
                          snap0->hud_text.find("HP 100") != std::string::npos &&
                          snap0->hud_text.find("NPC PATROL") != std::string::npos &&
                          snap0->mission_graph_active &&
                          snap0->objective_states[0U] ==
                              omega::gameplay::MissionObjectiveState::Active &&
                          snap0->objective_states[1U] ==
                              omega::gameplay::MissionObjectiveState::Locked &&
                          snap0->objective_states[2U] ==
                              omega::gameplay::MissionObjectiveState::Active &&
                          snap0->mission_graph_phase == 1U &&
                          snap0->realtime_audio_attached &&
                          snap0->player_state.grounded &&
                          snap0->npc_count == 1U &&
                          snap0->alive_npc_count == 1U &&
                          snap0->alerted_or_chasing_npc_count == 0U &&
                          snap0->total_triggers == 1U &&
                          snap0->fired_triggers == 0U &&
                          snap0->mission_outcome == omega::gameplay::MissionOutcome::InProgress &&
                          snap0->skinned_actors_active &&
                          gpu0.resident_slots == 6U &&
                          gpu0.reserved_slots == 0U &&
                          gpu0.resident_uvs == 864U &&
                          handle0.has_value() && handle0->valid(),
                    "initial synthetic 3D sandbox starts grounded in ThirdPersonFollow with SpatialBvh, Lambertian-shaded 11-joint skinned humanoids (864 UVs), live HUD strip, Primary loadout, and conflict-free input profile");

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
                Check(PushKey(SDL_SCANCODE_TAB, true), "Title camera toggle keydown enqueues");
                auto title_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_TAB, false), "Title camera toggle keyup enqueues");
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
                const auto& initial_draw_list = Access::ActiveMeshDrawList(app);
                const auto& initial_overlay = Access::ActiveOverlayDrawList(app);
                Check(initial_draw_list.size() == 5U &&
                          initial_draw_list.commands()[0U].texture.valid() &&
                          initial_draw_list.commands()[1U].texture.valid() &&
                          initial_draw_list.commands()[2U].texture ==
                              Access::SandboxHudTexture(app) &&
                          initial_draw_list.commands()[3U].texture ==
                              Access::SandboxHudTexture(app) &&
                          !initial_draw_list.commands()[4U].texture.valid(),
                    "initial 3D sandbox binds checker albedo on UV environment, Lambertian palette atlas on skinned player/NPC humanoids, and flat color on trigger beacon");
                Check(initial_overlay.size() == 1U &&
                          initial_overlay.commands()[0U].texture == Access::SandboxHudTexture(app) &&
                          initial_overlay.commands()[0U].texture !=
                              Access::DiagnosticActorMarkerTexture(app),
                    "3D sandbox suppresses legacy 2D magenta actor marker and overlays only the project-authored HUD strip");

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
                const auto gpu_host_after_move = Access::HostGpuSnapshot(app);
                Check(after_move &&
                          after_move->player_state.position.y > start_y + 8.0F &&
                          after_move->player_state.grounded &&
                          after_move->fired_triggers == 1U &&
                          after_move->objective_states[0U] ==
                              omega::gameplay::MissionObjectiveState::Completed &&
                          after_move->objective_states[1U] ==
                              omega::gameplay::MissionObjectiveState::Active &&
                          after_move->mission_graph_phase == 2U &&
                          after_move->mission_outcome ==
                              omega::gameplay::MissionOutcome::InProgress &&
                          after_move->hud_text.find("OBJ 1/2") != std::string::npos &&
                          after_move->hud_text.find("PH 2/2") != std::string::npos &&
                          after_move->hud_update_count >= 1U &&
                          after_move->actor_skin_uploads >= 1U &&
                          after_move->player_walk_blend > 0.5F &&
                          after_move->player_skinned_sample_vertex !=
                              snap0->player_skinned_sample_vertex &&
                          gpu_host_after_move.successful_updates > gpu_host0.successful_updates &&
                          Access::ActiveMeshDrawList(app).size() == 4U,
                    "walking into the world trigger keeps player grounded, animates 11-joint walk skinning, fires trigger, completes objective 1, updates HUD in-place, and removes trigger beacon");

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
                          after_combat->objective_states[1U] ==
                              omega::gameplay::MissionObjectiveState::Completed &&
                          after_combat->mission_outcome ==
                              omega::gameplay::MissionOutcome::Succeeded &&
                          after_combat->hud_text.find("OBJ 2/2") != std::string::npos &&
                          after_combat->hud_text.find("NPC CLEAR") != std::string::npos,
                    "player hitscan neutralizes NPC, consumes magazine ammo, mixes non-silent AudioMixer cues, completes objective 2, updates HUD to OBJ 2/2 + NPC CLEAR, and transitions mission to Succeeded");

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
                          after_sidearm->active_magazine_ammo == 4U &&
                          after_sidearm->hud_text.find("SLOT 2") != std::string::npos,
                    "pressing '2' swaps active loadout slot to Sidearm (item 102, 4 rounds) and updates HUD to SLOT 2");

                // Verify DefaultInputBindingProfile Tab binding also toggles camera mode.
                Check(PushKey(SDL_SCANCODE_TAB, true), "profile Tab camera toggle keydown enqueues");
                Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
                auto tab_to_freefly = app.Run(1);
                Check(PushKey(SDL_SCANCODE_TAB, false), "profile Tab camera toggle keyup enqueues");
                Check(tab_to_freefly.has_value() &&
                          app.sandbox_3d_snapshot()->camera_mode ==
                              omega::app::Sandbox3DCameraMode::FreeFly &&
                          app.sandbox_3d_snapshot()->hud_text.find("CAM FREE") !=
                              std::string::npos,
                    "DefaultInputBindingProfile Tab binding toggles ThirdPersonFollow -> FreeFly and updates HUD to CAM FREE");
                Check(PushKey(SDL_SCANCODE_TAB, true), "profile Tab camera restore keydown enqueues");
                Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
                auto tab_to_follow = app.Run(1);
                Check(PushKey(SDL_SCANCODE_TAB, false), "profile Tab camera restore keyup enqueues");
                Check(tab_to_follow.has_value() &&
                          app.sandbox_3d_snapshot()->camera_mode ==
                              omega::app::Sandbox3DCameraMode::ThirdPersonFollow,
                    "DefaultInputBindingProfile Tab binding restores ThirdPersonFollow");

                // Verify zero environment GPU mesh re-uploads and zero slot leaks
                // across the entire simulation and skinned-animation loop.
                const auto gpu_mid = Access::HostMeshSnapshot(app);
                Check(gpu_mid.resident_slots == 6U &&
                          gpu_mid.reserved_slots == 0U &&
                          Access::FirstResidentMeshHandle(app) == handle0,
                    "simulation stepping, skinned actor updates, and combat preserve resident mesh slot count and never re-upload environment meshes");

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

                // Camera switch Follow -> FreeFly via interactive hotkey 'Tab' + Run(1):
                // verify Z-up horizon/up-vector continuity across the toggle (zero 90-deg roll)
                // and verify Z-up FreeFly movement axes (camera_vertical moves +Z, strafe stays in XY).
                const auto view_before_toggle = Access::ActiveCameraWorldToView(app);
                auto frame_before_freefly = Access::CaptureCurrentFrame(app);
                Check(PushKey(SDL_SCANCODE_TAB, true), "DiagnosticPlay camera toggle keydown enqueues");
                Access::SetNextRunElapsedOverride(
                    app, std::chrono::milliseconds(17));
                auto toggle_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_TAB, false), "DiagnosticPlay camera toggle keyup enqueues");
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
                    "pressing 'Tab' in DiagnosticPlay switches Follow -> FreeFly with continuous Z-up horizon/up basis");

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

                // Teardown leaves zero resident GPU meshes and releases both checker + HUD textures.
                Access::ReleaseDiagnosticScene(app);
                const auto gpu_teardown = Access::HostMeshSnapshot(app);
                const auto gpu_host_teardown = Access::HostGpuSnapshot(app);
                Check(gpu_teardown.resident_slots == 0U &&
                          gpu_teardown.reserved_slots == 0U &&
                          gpu_host_teardown.textures.resident_slots + 2U ==
                              gpu_host0.textures.resident_slots &&
                          !app.sandbox_3d_active(),
                    "teardown releases every 3D sandbox mesh plus both checker and HUD textures with zero resident leaks");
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
                              std::fabs(snap->player_state.position.x) < 1e-4F &&
                              std::fabs(snap->player_state.position.y) < 1e-4F &&
                              gpu.resident_slots == 5U &&
                              gpu.reserved_slots == 0U,
                        "loaded-level 3D sandbox adopts canonical spatial geometry and grounds player (5 resident meshes)");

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
                                  gpu_after_fail.resident_slots == 5U &&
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
                                  gpu2.resident_slots == 5U &&
                                  gpu2.reserved_slots == 0U,
                            "re-entrant AdoptLevelContent swaps level geometry, re-grounds at new floor z=4, and leaks 0 GPU slots");
                    }

                    // This level has a walkable center and ample headroom, but
                    // the wall immediately behind it forces the camera into
                    // the diagnostic player. Other points on the floor are open.
                    for (const float wall_y : {-3.0F, -4.25F})
                    {
                        auto blocked = BuildWalkableSyntheticLevelContent(tree);
                        Check(blocked.has_value(), "obstructed loaded-level fixture prepares");
                        if (!blocked)
                            continue;
                        blocked->level_content->spatial.terrain_cells.push_back(
                            omega::asset::SpatialMeshIR{
                                .vertices = {{-40.0F, wall_y, 0.0F}, {40.0F, wall_y, 0.0F},
                                    {40.0F, wall_y, 20.0F}, {-40.0F, wall_y, 20.0F}},
                                .triangles = {{.vertex_indices = {0U, 1U, 2U}},
                                    {.vertex_indices = {0U, 2U, 3U}}},
                            });
                        const auto adopted = Access::AdoptLevelContent(app,
                            std::make_unique<omega::runtime::ContentStartupState>(
                                std::move(*blocked)));
                        const auto clear = app.sandbox_3d_snapshot();
                        if (wall_y < -4.0F)
                        {
                            Check(adopted && clear && clear->follow_camera_clipped &&
                                      std::fabs(clear->player_state.position.x) < 1e-4F &&
                                      std::fabs(clear->player_state.position.y) < 1e-4F &&
                                      clear->active_camera_eye.y > wall_y,
                                "wall clipping that fits the player preserves the original start");
                            continue;
                        }
                        Check(adopted && clear && clear->uses_loaded_level_geometry &&
                                  clear->player_state.grounded &&
                                  clear->player_state.position.y > 0.0F &&
                                  clear->active_camera_eye.y > -3.0F &&
                                  clear->player_state.position.y - clear->active_camera_eye.y >= 8.0F,
                            "a blocked automatic spawn prefers a walkable view with camera clearance");
                    }
                    // A small platform has no supported alternate start. Adding
                    // narrow strips supplies downward ray hits at the inner three
                    // forward/backward rings, but no room for the player radius.
                    // Both cases must retain the original settled player pose.
                    for (const bool narrow_ledge : {false, true})
                    {
                        auto isolated = BuildWalkableSyntheticLevelContent(tree, 6.0F);
                        Check(isolated.has_value(), "isolated automatic-start fixture prepares");
                        if (!isolated)
                            continue;
                        auto& cells = isolated->level_content->spatial.terrain_cells;
                        cells.push_back(omega::asset::SpatialMeshIR{
                            .vertices = {{-6.0F, -3.0F, 0.0F}, {6.0F, -3.0F, 0.0F},
                                {6.0F, -3.0F, 20.0F}, {-6.0F, -3.0F, 20.0F}},
                            .triangles = {{.vertex_indices = {0U, 1U, 2U}},
                                {.vertex_indices = {0U, 2U, 3U}}},
                        });
                        if (narrow_ledge)
                        {
                            for (const auto& [near_y, far_y] :
                                 std::array<std::pair<float, float>, 2U>{{
                                     {-70.0F, -6.0F}, {6.0F, 70.0F}}})
                            {
                                cells.push_back(omega::asset::SpatialMeshIR{
                                    .vertices = {{-0.5F, near_y, 0.0F}, {0.5F, near_y, 0.0F},
                                        {0.5F, far_y, 0.0F}, {-0.5F, far_y, 0.0F}},
                                    .triangles = {{.vertex_indices = {0U, 1U, 2U}},
                                        {.vertex_indices = {0U, 2U, 3U}}},
                                });
                            }
                        }
                        const auto adopted = Access::AdoptLevelContent(app,
                            std::make_unique<omega::runtime::ContentStartupState>(
                                std::move(*isolated)));
                        const auto retained = app.sandbox_3d_snapshot();
                        Check(adopted && retained && retained->uses_loaded_level_geometry &&
                                  retained->player_state.grounded &&
                                  std::fabs(retained->player_state.position.x) < 1e-4F &&
                                  std::fabs(retained->player_state.position.y) < 1e-4F &&
                                  std::fabs(retained->player_state.position.z - 2.0F) < 0.25F &&
                                  std::fabs(retained->player_state.velocity.x) < 1e-4F &&
                                  std::fabs(retained->player_state.velocity.y) < 1e-4F &&
                                  retained->follow_camera_clipped &&
                                  retained->active_camera_eye.y > -3.0F &&
                                  retained->active_camera_eye.y < retained->player_state.position.y,
                            narrow_ledge
                                ? "narrow ring ledges cannot replace the settled start or bypass camera clipping"
                                : "unsupported ring probes retain the settled start and clipped camera");
                    }

                    // The central upper platform is selected by the initial
                    // downward ray. Every upper ring hit is only a 1m-square
                    // island, too narrow for the 2m player radius. A full lower
                    // deck 20m below is reachable only by probing below those
                    // islands. Retrying the upper layer alone must retain z=22.
                    auto roofed = BuildWalkableSyntheticLevelContent(tree, 150.0F, 0.0F);
                    Check(roofed.has_value(), "layered automatic-start fixture prepares");
                    if (roofed)
                    {
                        auto& cells = roofed->level_content->spatial.terrain_cells;
                        const auto add_upper_floor = [&](const float x, const float y,
                                                         const float half_extent) {
                            cells.push_back(omega::asset::SpatialMeshIR{
                                .vertices = {{x - half_extent, y - half_extent, 20.0F},
                                    {x + half_extent, y - half_extent, 20.0F},
                                    {x + half_extent, y + half_extent, 20.0F},
                                    {x - half_extent, y + half_extent, 20.0F}},
                                .triangles = {{.vertex_indices = {0U, 1U, 2U}},
                                    {.vertex_indices = {0U, 2U, 3U}}},
                            });
                        };
                        add_upper_floor(0.0F, 0.0F, 6.0F);
                        cells.push_back(omega::asset::SpatialMeshIR{
                            .vertices = {{-6.0F, -3.0F, 20.0F}, {6.0F, -3.0F, 20.0F},
                                {6.0F, -3.0F, 40.0F}, {-6.0F, -3.0F, 40.0F}},
                            .triangles = {{.vertex_indices = {0U, 1U, 2U}},
                                {.vertex_indices = {0U, 2U, 3U}}},
                        });
                        // Symmetry preserves the first ray at x=y=0. Each
                        // possible ring coordinate has an upper island, so a
                        // top-only search cannot reach the broad lower deck.
                        for (const float distance : {16.0F, 32.0F, 64.0F, 128.0F})
                        {
                            for (const auto& [x, y] :
                                 std::array<std::pair<float, float>, 8U>{{
                                     {0.0F, distance}, {distance, 0.0F}, {-distance, 0.0F},
                                     {0.0F, -distance}, {distance, distance}, {-distance, distance},
                                     {distance, -distance}, {-distance, -distance}}})
                                add_upper_floor(x, y, 0.5F);
                        }
                        const auto adopted = Access::AdoptLevelContent(app,
                            std::make_unique<omega::runtime::ContentStartupState>(
                                std::move(*roofed)));
                        const auto lower = app.sandbox_3d_snapshot();
                        Check(adopted && lower && lower->uses_loaded_level_geometry &&
                                  lower->player_state.grounded &&
                                  std::fabs(lower->player_state.position.z - 2.0F) < 1e-3F &&
                                  !lower->follow_camera_clipped &&
                                  lower->player_state.position.y - lower->active_camera_eye.y >= 8.0F,
                            "automatic start probes below narrow roofs to the supported lower deck");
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
            Check(loaded_scene.has_value() && config.has_value(),
                "cooked sandbox scene and config are available for boot test");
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
                              gpu.resident_slots == 5U &&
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
                              after_shot->audio_hit_cues_triggered ==
                                  after_shot->player_hits_landed &&
                              after_shot->audio_voices_triggered ==
                                  (1U + after_shot->audio_hit_cues_triggered) &&
                              after_shot->audio_active_voices >= 1U &&
                              after_shot->audio_mixed_frames > 0U &&
                              after_shot->audio_nonzero_samples > 0U,
                        "firing in cooked-package 3D sandbox plays active AudioMixer voice and mixes non-silent samples");

                    Access::ReleaseDiagnosticScene(app);
                    const auto gpu_clean = Access::HostMeshSnapshot(app);
                    const auto gpu_host_clean = Access::HostGpuSnapshot(app);
                    Check(gpu_clean.resident_slots == 0U &&
                              gpu_clean.reserved_slots == 0U &&
                              gpu_host_clean.textures.resident_slots + 2U ==
                                  gpu_host_before.textures.resident_slots,
                        "cooked-package 3D sandbox teardown leaves 0 resident meshes and releases both checker and HUD textures");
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
                              after_shot->audio_hit_cues_triggered ==
                                  after_shot->player_hits_landed &&
                              after_shot->audio_voices_triggered ==
                                  (1U + after_shot->audio_hit_cues_triggered) &&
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
void TestBoxProjectedVerticalWallUvs()
{
    // 8. Wave 5 box-projected UVs: verify each face projects along the two
    //    non-dominant axes of its face normal (|nx|->(y,z), |ny|->(x,z), |nz|->(x,y))
    //    so vertical walls never stretch flat planar (x,y) UVs.
    constexpr float kScale = 0.125F;
    const std::array<omega::asset::Float3IR, 4U> x_wall_pos{{
        {.x = 5.0F, .y = 0.0F, .z = 0.0F},
        {.x = 5.0F, .y = 8.0F, .z = 0.0F},
        {.x = 5.0F, .y = 8.0F, .z = 16.0F},
        {.x = 5.0F, .y = 0.0F, .z = 16.0F},
    }};
    const std::array<std::uint32_t, 6U> quad_idx{{0U, 1U, 2U, 0U, 2U, 3U}};
    auto x_proj = Access::BuildBoxProjectedMesh(x_wall_pos, quad_idx, kScale);
    Check(x_proj.has_value() && x_proj->positions.size() == 6U &&
              x_proj->uvs.size() == 6U && x_proj->triangle_indices.size() == 6U &&
              std::fabs(x_proj->uvs[0U][0U] - 0.0F) < 1e-5F &&
              std::fabs(x_proj->uvs[0U][1U] - 0.0F) < 1e-5F &&
              std::fabs(x_proj->uvs[1U][0U] - 1.0F) < 1e-5F &&
              std::fabs(x_proj->uvs[1U][1U] - 0.0F) < 1e-5F &&
              std::fabs(x_proj->uvs[2U][0U] - 1.0F) < 1e-5F &&
              std::fabs(x_proj->uvs[2U][1U] - 2.0F) < 1e-5F,
        "X-facing vertical wall projects UVs onto (y, z) without stretching");

    const std::array<omega::asset::Float3IR, 4U> y_wall_pos{{
        {.x = 0.0F, .y = 3.0F, .z = 0.0F},
        {.x = 8.0F, .y = 3.0F, .z = 0.0F},
        {.x = 8.0F, .y = 3.0F, .z = 16.0F},
        {.x = 0.0F, .y = 3.0F, .z = 16.0F},
    }};
    auto y_proj = Access::BuildBoxProjectedMesh(y_wall_pos, quad_idx, kScale);
    Check(y_proj.has_value() && y_proj->uvs.size() == 6U &&
              std::fabs(y_proj->uvs[1U][0U] - 1.0F) < 1e-5F &&
              std::fabs(y_proj->uvs[1U][1U] - 0.0F) < 1e-5F &&
              std::fabs(y_proj->uvs[2U][0U] - 1.0F) < 1e-5F &&
              std::fabs(y_proj->uvs[2U][1U] - 2.0F) < 1e-5F,
        "Y-facing vertical wall projects UVs onto (x, z) without stretching");

    const std::array<omega::asset::Float3IR, 4U> z_floor_pos{{
        {.x = 0.0F, .y = 0.0F, .z = 2.0F},
        {.x = 8.0F, .y = 0.0F, .z = 2.0F},
        {.x = 8.0F, .y = 16.0F, .z = 2.0F},
        {.x = 0.0F, .y = 16.0F, .z = 2.0F},
    }};
    auto z_proj = Access::BuildBoxProjectedMesh(z_floor_pos, quad_idx, kScale);
    Check(z_proj.has_value() && z_proj->uvs.size() == 6U &&
              std::fabs(z_proj->uvs[1U][0U] - 1.0F) < 1e-5F &&
              std::fabs(z_proj->uvs[1U][1U] - 0.0F) < 1e-5F &&
              std::fabs(z_proj->uvs[2U][0U] - 1.0F) < 1e-5F &&
              std::fabs(z_proj->uvs[2U][1U] - 2.0F) < 1e-5F,
        "Z-facing horizontal floor projects UVs onto (x, y)");

    // Non-positive scale fails closed.
    Check(!Access::BuildBoxProjectedMesh(x_wall_pos, quad_idx, 0.0F).has_value() &&
              !Access::BuildBoxProjectedMesh(
                  x_wall_pos, quad_idx, std::numeric_limits<float>::quiet_NaN())
                   .has_value(),
        "BuildSandboxBoxProjectedMesh rejects non-positive and non-finite scale fail-closed");
}

void TestSpatialBvhCameraWallClipAndSmartSpawn(
    const omega::runtime::RuntimeSettings& settings)
{
    // 9. Wave 5 SpatialBvh smart raycast spawn + Follow-camera wall-clip pullback:
    //    Floor at z = 0 plus a solid vertical wall right behind spawn at y = -6.
    //    Desired follow eye (y = -16) lies behind the wall; SpatialBvh::Raycast
    //    must pull active_camera_eye cleanly in front of y = -6!
    omega::runtime::CookedSandboxScene walled_scene{};
    walled_scene.spatial.terrain_cells.push_back(omega::asset::SpatialMeshIR{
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
    });
    walled_scene.spatial.terrain_cells.push_back(omega::asset::SpatialMeshIR{
        .vertices = {
            {.x = -20.0F, .y = -6.0F, .z = 0.0F},
            {.x = 20.0F, .y = -6.0F, .z = 0.0F},
            {.x = 20.0F, .y = -6.0F, .z = 20.0F},
            {.x = -20.0F, .y = -6.0F, .z = 20.0F},
        },
        .triangles = {
            {.vertex_indices = {0U, 1U, 2U}},
            {.vertex_indices = {0U, 2U, 3U}},
        },
    });
    walled_scene.spatial_chunk_count = 2U;
    walled_scene.total_package_chunks = 2U;

    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "wall-clip config parses");
    if (!config)
        return;
    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::move(walled_scene));
    Check(created.has_value(), "walled cooked 3D sandbox creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto gpu_host_before = Access::HostGpuSnapshot(app);
    const auto snap = app.sandbox_3d_snapshot();
    Check(snap && snap->bvh_active && snap->bvh_node_count >= 1U &&
              snap->player_state.grounded &&
              std::fabs(snap->player_state.position.z - 2.0F) < 0.25F &&
              snap->follow_camera_clipped &&
              snap->active_camera_eye.y > -6.0F &&
              snap->active_camera_eye.y < snap->player_state.position.y,
        "SpatialBvh::Raycast places spawn on floor with headroom and pulls ThirdPersonFollow camera in front of y=-6 wall");

    // Switching to FreeFly seeds from the clipped eye position (no jump behind the wall).
    auto toggled = app.ToggleSandbox3DCameraMode();
    const auto after_toggle = app.sandbox_3d_snapshot();
    Check(toggled.has_value() && after_toggle && snap &&
              std::fabs(after_toggle->free_fly_pose.position.y -
                        snap->active_camera_eye.y) < 1e-4F &&
              after_toggle->free_fly_pose.position.y > -6.0F,
        "Follow -> FreeFly toggle preserves clipped camera eye position in front of wall");

    Access::ReleaseDiagnosticScene(app);
    const auto gpu_clean = Access::HostMeshSnapshot(app);
    const auto gpu_host_clean = Access::HostGpuSnapshot(app);
    Check(gpu_clean.resident_slots == 0U &&
              gpu_host_clean.textures.resident_slots + 2U ==
                  gpu_host_before.textures.resident_slots,
        "walled 3D sandbox tears down with zero mesh or texture leaks");
}

void TestCookedPackageHotReloadAndCorruptPreservation(
    const omega::runtime::RuntimeSettings& settings)
{
    // 10. Wave 5 CookedAssetCache transactional hot-reload via
    //     ReloadCookedSandboxPackage() and interactive F5 hotkey, plus
    //     corrupt-file rejection preserving live scene untouched.
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path reload_dir =
        std::filesystem::temp_directory_path() /
        ("omega-cooked-sandbox-reload-" + std::to_string(stamp));
    std::error_code dir_error;
    std::filesystem::create_directories(reload_dir, dir_error);
    const std::filesystem::path pkg_path = reload_dir / "hot_reload.oocook";

    auto make_floor_mesh = [](const float z) -> omega::asset::SpatialMeshIR {
        return omega::asset::SpatialMeshIR{
            .vertices = {
                {.x = -40.0F, .y = -40.0F, .z = z},
                {.x = 40.0F, .y = -40.0F, .z = z},
                {.x = 40.0F, .y = 40.0F, .z = z},
                {.x = -40.0F, .y = 40.0F, .z = z},
            },
            .triangles = {
                {.vertex_indices = {0U, 1U, 2U}},
                {.vertex_indices = {0U, 2U, 3U}},
            },
        };
    };

    // v1 package: single floor at z = 2.0F.
    omega::asset::CookedAssetPackage pkg_v1{};
    pkg_v1.chunks.push_back(omega::asset::CookedAssetChunk{
        .key = "levels/floor_v1",
        .payload = make_floor_mesh(2.0F),
    });
    const auto wrote_v1 = omega::asset::WriteCookedPackageAtomic(pkg_path, pkg_v1);
    auto loaded_v1 = omega::runtime::LoadCookedSandboxSceneFromFile(pkg_path);
    auto config = omega::runtime::ParseConfigText("");
    Check(!dir_error && wrote_v1.has_value() && loaded_v1.has_value() && config.has_value(),
        "hot-reload v1 OOCOOK01 package writes and loads");
    if (wrote_v1 && loaded_v1 && config)
    {
        auto created = Access::CreateSandbox(std::move(*config), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            false, std::nullopt, std::move(*loaded_v1), pkg_path);
        Check(created.has_value(), "hot-reload 3D sandbox boots on v1 cooked package");
        if (created)
        {
            auto app = std::move(*created);
            const auto gpu_host_v1 = Access::HostGpuSnapshot(app);
            const auto snap_v1 = app.sandbox_3d_snapshot();
            Check(snap_v1 && snap_v1->uses_cooked_package_geometry &&
                      snap_v1->cooked_cache_generation == 1U &&
                      snap_v1->cooked_reload_count == 0U &&
                      snap_v1->level_mesh_count == 1U &&
                      std::fabs(snap_v1->player_state.position.z - 4.0F) < 0.25F &&
                      Access::HostMeshSnapshot(app).resident_slots == 5U,
                "v1 cooked sandbox boots at cache generation 1 on floor z=2 (5 resident meshes)");

            // v2 package: floor at z = 8.0F + side pillar cell -> 2 env meshes (5 total resident).
            omega::asset::CookedAssetPackage pkg_v2{};
            pkg_v2.chunks.push_back(omega::asset::CookedAssetChunk{
                .key = "levels/floor_v2",
                .payload = make_floor_mesh(8.0F),
            });
            pkg_v2.chunks.push_back(omega::asset::CookedAssetChunk{
                .key = "levels/pillar_v2",
                .payload = omega::asset::SpatialMeshIR{
                    .vertices = {
                        {.x = 18.0F, .y = 18.0F, .z = 8.0F},
                        {.x = 22.0F, .y = 18.0F, .z = 8.0F},
                        {.x = 22.0F, .y = 18.0F, .z = 16.0F},
                        {.x = 18.0F, .y = 18.0F, .z = 16.0F},
                    },
                    .triangles = {
                        {.vertex_indices = {0U, 1U, 2U}},
                        {.vertex_indices = {0U, 2U, 3U}},
                    },
                },
            });
            Check(omega::asset::WriteCookedPackageAtomic(pkg_path, pkg_v2).has_value(),
                "hot-reload v2 OOCOOK01 package writes atomically");

            auto reloaded_v2 = app.ReloadCookedSandboxPackage();
            const auto snap_v2 = app.sandbox_3d_snapshot();
            const auto gpu_v2 = Access::HostMeshSnapshot(app);
            const auto gpu_host_v2 = Access::HostGpuSnapshot(app);
            const auto handle_v2 = Access::FirstResidentMeshHandle(app);
            Check(reloaded_v2.has_value() && *reloaded_v2 == 2U && snap_v2 &&
                      snap_v2->cooked_cache_generation == 2U &&
                      snap_v2->cooked_reload_count == 1U &&
                      snap_v2->level_mesh_count == 2U &&
                      std::fabs(snap_v2->player_state.position.z - 10.0F) < 0.25F &&
                      gpu_v2.resident_slots == 6U && gpu_v2.reserved_slots == 0U &&
                      gpu_host_v2.textures.resident_slots ==
                          gpu_host_v1.textures.resident_slots &&
                      snap_v2->realtime_audio_attached &&
                      Access::AudioSnapshot(app).realtime_mix_attached &&
                      handle_v2.has_value() && handle_v2->valid(),
                "ReloadCookedSandboxPackage swaps transactionally to v2 (gen=2, floor z=8, 2 env meshes, 0 leaked meshes/textures)");

            // Corrupt the file on disk (1-bit flip) -> both direct API and interactive F5
            // must fail closed / fail soft and leave live v2 scene 100% untouched.
            auto serialized_v2 = omega::asset::SerializeCookedPackage(pkg_v2);
            Check(serialized_v2.has_value() && serialized_v2->size() > 64U,
                "v2 OOCOOK01 serializes for corruption test");
            if (serialized_v2 && serialized_v2->size() > 64U)
            {
                (*serialized_v2)[serialized_v2->size() - 1U] ^= std::byte{0x01U};
                Check(WriteFixtureBytes(pkg_path, *serialized_v2),
                    "corrupted OOCOOK01 writes over hot-reload path");
                auto bad_reload = app.ReloadCookedSandboxPackage();
                const auto snap_after_bad = app.sandbox_3d_snapshot();
                Check(!bad_reload.has_value() && snap_after_bad &&
                          snap_after_bad->cooked_cache_generation == 2U &&
                          snap_after_bad->cooked_reload_count == 1U &&
                          snap_after_bad->level_mesh_count == 2U &&
                          std::fabs(snap_after_bad->player_state.position.z - 10.0F) < 0.25F &&
                          Access::HostMeshSnapshot(app).resident_slots == 6U &&
                          snap_after_bad->realtime_audio_attached &&
                          Access::AudioSnapshot(app).realtime_mix_attached &&
                          Access::FirstResidentMeshHandle(app) == handle_v2,
                    "corrupt cooked package reload fails closed preserving live v2 scene and GPU handles untouched");
            }

            // Enter DiagnosticPlay, press F5 while corrupt -> app keeps running and preserves v2.
            auto play_run = app.Run(1, -1,
                omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
            Check(play_run.has_value(), "hot-reload sandbox enters DiagnosticPlay");
            Check(PushKey(SDL_SCANCODE_F5, true), "corrupt F5 keydown enqueues");
            Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
            auto f5_corrupt_run = app.Run(1);
            Check(PushKey(SDL_SCANCODE_F5, false), "corrupt F5 keyup enqueues");
            Check(f5_corrupt_run.has_value() &&
                      app.sandbox_3d_snapshot()->cooked_cache_generation == 2U &&
                      Access::FirstResidentMeshHandle(app) == handle_v2,
                "interactive F5 on corrupt package preserves live v2 scene without aborting");

            // Regression for Wave 5 BLOCKING #1 (part A): container-valid OOCOOK01
            // containing 0 renderable spatial meshes (audio-only) must fail closed
            // WITHOUT advancing cooked_asset_cache_->ActiveGeneration() and without
            // disturbing the live v2 scene or GPU residency.
            {
                omega::asset::CookedAssetPackage audio_only_pkg{};
                omega::asset::MonoPcm16IR cue{};
                cue.sample_rate_hz = 48000U;
                cue.samples.assign(2400U, static_cast<std::int16_t>(3000));
                audio_only_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
                    .key = "audio/only_cue",
                    .payload = std::move(cue),
                });
                Check(omega::asset::WriteCookedPackageAtomic(pkg_path, audio_only_pkg).has_value(),
                    "audio-only valid OOCOOK01 package writes atomically");
                auto audio_only_reload = app.ReloadCookedSandboxPackage();
                const auto snap_after_audio_only = app.sandbox_3d_snapshot();
                Check(!audio_only_reload.has_value() && snap_after_audio_only &&
                          Access::CookedCacheActiveGeneration(app) == 2U &&
                          snap_after_audio_only->cooked_cache_generation == 2U &&
                          snap_after_audio_only->cooked_reload_count == 1U &&
                          Access::HostMeshSnapshot(app).resident_slots == 6U &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              gpu_host_v1.textures.resident_slots &&
                          Access::FirstResidentMeshHandle(app) == handle_v2,
                    "reloading container-valid 0-mesh OOCOOK01 fails closed without advancing CookedAssetCache generation or leaking GPU resources");
            }

            // Write valid v3 package (floor z = 12.0F) and trigger live interactive F5 reload.
            omega::asset::CookedAssetPackage pkg_v3{};
            pkg_v3.chunks.push_back(omega::asset::CookedAssetChunk{
                .key = "levels/floor_v3",
                .payload = make_floor_mesh(12.0F),
            });
            Check(omega::asset::WriteCookedPackageAtomic(pkg_path, pkg_v3).has_value(),
                "hot-reload v3 OOCOOK01 package writes atomically");
            Check(PushKey(SDL_SCANCODE_F5, true), "valid F5 keydown enqueues");
            Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
            auto f5_v3_run = app.Run(1);
            Check(PushKey(SDL_SCANCODE_F5, false), "valid F5 keyup enqueues");
            const auto snap_v3 = app.sandbox_3d_snapshot();
            Check(f5_v3_run.has_value() && snap_v3 &&
                      snap_v3->cooked_cache_generation == 3U &&
                      snap_v3->cooked_reload_count == 2U &&
                      snap_v3->level_mesh_count == 1U &&
                      std::fabs(snap_v3->player_state.position.z - 14.0F) < 0.25F &&
                      Access::HostMeshSnapshot(app).resident_slots == 5U &&
                      Access::HostGpuSnapshot(app).textures.resident_slots ==
                          gpu_host_v1.textures.resident_slots,
                "interactive F5 hot-reloads valid v3 OOCOOK01 package (gen=3, floor z=12, 0 leaks)");

            // Regression for Wave 5 BLOCKING #1 (part B): a valid 2-chunk package
            // passes single-read staging and GPU BuildSandbox3DScenePresentation
            // (uploading candidate meshes + textures), then fails PublishPackage
            // under a 1-chunk cache budget -> candidate GPU presentation must roll
            // back via ReleaseDiagnosticScenePresentation with 0 leaked meshes or
            // textures and live v3 scene untouched!
            {
                const auto handle_v3 = Access::FirstResidentMeshHandle(app);
                Check(omega::asset::WriteCookedPackageAtomic(pkg_path, pkg_v2).has_value(),
                    "valid 2-chunk OOCOOK01 writes for PublishPackage rollback check");
                Check(Access::ReplaceCookedCacheWithTightBudget(app, 1U),
                    "tight 1-chunk CookedAssetCache configures cleanly");
                auto budget_reload = app.ReloadCookedSandboxPackage();
                Check(!budget_reload.has_value() &&
                          Access::CookedCacheActiveGeneration(app) == 0U &&
                          Access::HostMeshSnapshot(app).resident_slots == 5U &&
                          Access::HostMeshSnapshot(app).reserved_slots == 0U &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              gpu_host_v1.textures.resident_slots &&
                          Access::FirstResidentMeshHandle(app) == handle_v3,
                    "PublishPackage rejection rolls back candidate GPU presentation with 0 leaked meshes/textures and preserves live v3 scene");
            }

            Access::ReleaseDiagnosticScene(app);
            Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                      Access::HostGpuSnapshot(app).textures.resident_slots + 2U ==
                          gpu_host_v1.textures.resident_slots,
                "hot-reload sandbox teardown leaves 0 resident meshes and releases both textures");
        }
    }

    std::error_code rm_error;
    std::filesystem::remove_all(reload_dir, rm_error);
}

void TestSandboxCampaignProgressWideDb(const omega::runtime::RuntimeSettings& settings)
{
    // 11a. Wave 5 CampaignProgressStore persistence when confirmed profile+character
    //      exist and SaveDatabase supports kCampaignProgressKeyBytes (>= 128).
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path save_dir =
        std::filesystem::temp_directory_path() /
        ("omega-sandbox-campaign-wide-" + std::to_string(stamp));
    omega::persistence::SaveDatabaseLimits wide_limits{};
    wide_limits.max_key_bytes = omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;

    auto bootstrapped = omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);
    auto config = omega::runtime::ParseConfigText("");
    Check(bootstrapped.has_value() && config.has_value(),
        "wide-key NativePersistence bootstraps for sandbox campaign progress test");
    if (bootstrapped && config)
    {
        auto created = Access::CreateSandbox(std::move(*config), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            false, std::nullopt, std::nullopt, std::nullopt,
            std::make_unique<omega::app::NativePersistence>(std::move(*bootstrapped)));
        Check(created.has_value(), "3D sandbox creates with wide-key NativePersistence");
        if (created)
        {
            auto app = std::move(*created);
            const auto mk_profile = Access::ApplyCommand(
                app, omega::app::FrontEndCommand{
                         .type = omega::app::FrontEndCommandType::CreateFirstProfile});
            const auto sel_profile = Access::ApplyCommand(
                app, omega::app::FrontEndCommand{
                         .type = omega::app::FrontEndCommandType::SetActiveProfile,
                         .profile_slot = omega::app::FrontEndProfileSlot::First});
            const auto mk_char = Access::ApplyCommand(
                app, omega::app::FrontEndCommand{
                         .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
            const auto sel_char = Access::ApplyCommand(
                app, omega::app::FrontEndCommand{
                         .type = omega::app::FrontEndCommandType::SetActiveCharacter,
                         .character_slot = omega::app::FrontEndCharacterSlot::First});
            Check(mk_profile.has_value() && sel_profile.has_value() &&
                      mk_char.has_value() && sel_char.has_value() &&
                      app.active_profile_id().has_value() &&
                      app.active_character_id().has_value(),
                "confirmed profile + character establish cleanly on wide-key persistence");

            constexpr float kDt = 1.0F / 60.0F;
            for (int i = 0; i < 30; ++i)
                static_cast<void>(app.StepSandbox3D({.move_forward = 1.0F}, kDt));
            const auto after_obj1 = app.sandbox_3d_snapshot();
            auto* db = Access::PersistenceDatabase(app);
            Check(after_obj1 && after_obj1->campaign_progress_saves == 1U && db != nullptr,
                "completing objective 1 persists campaign progress once on wide-key DB");
            if (db != nullptr && app.active_profile_id() && app.active_character_id())
            {
                omega::profiles::CampaignProgressStore store(*db);
                auto loaded1 = store.Load(*app.active_profile_id(), *app.active_character_id());
                Check(loaded1.has_value() && loaded1->has_value() &&
                          (*loaded1)->progress.missions.size() == 1U &&
                          (*loaded1)->progress.missions[0U].checkpoint_mask == 1U &&
                          (*loaded1)->progress.missions[0U].status ==
                              omega::profiles::MissionProgressStatus::Unlocked,
                    "CampaignProgressStore reads back objective 1 checkpoint_mask=1 Unlocked");
            }

            // Neutralize NPC to complete objective 2 -> MissionOutcome::Succeeded -> Completed.
            for (int i = 0; i < 45; ++i)
                static_cast<void>(app.StepSandbox3D({.fire_held = true}, kDt));
            const auto after_obj2 = app.sandbox_3d_snapshot();
            Check(after_obj2 && after_obj2->campaign_progress_saves == 2U,
                "completing objective 2 persists updated campaign progress on wide-key DB");
            if (db != nullptr && app.active_profile_id() && app.active_character_id())
            {
                omega::profiles::CampaignProgressStore store(*db);
                auto loaded2 = store.Load(*app.active_profile_id(), *app.active_character_id());
                Check(loaded2.has_value() && loaded2->has_value() &&
                          (*loaded2)->progress.missions.size() == 1U &&
                          (*loaded2)->progress.missions[0U].mission_slot == 0U &&
                          (*loaded2)->progress.missions[0U].checkpoint_mask == 3U &&
                          (*loaded2)->progress.missions[0U].status ==
                              omega::profiles::MissionProgressStatus::Completed,
                    "CampaignProgressStore reads back full completion checkpoint_mask=3 Completed");

                if (loaded2 && *loaded2)
                {
                    // Synthetic identities exercise the application mapping and the
                    // real database without loading any owner game data. Existing
                    // standalone progress must survive both mounted level writes.
                    const auto legacy_progress = (*loaded2)->progress.missions;
                    const std::array<std::string, 3U> codes{"MINSK", "CUSTOM", "TORONTO1"};
                    Access::SetDiagnosticProgressLevel(app, "toronto1", codes, 11U);
                    const auto& initial_scenes = app.briefing_room_session().scenes();
                    Check(initial_scenes.size() == 3U &&
                              initial_scenes[0U].mission_slot == 41U &&
                              initial_scenes[1U].mission_slot == 1U &&
                              initial_scenes[2U].mission_slot == 32U &&
                              app.briefing_room_session().selected_index() == 2U,
                        "mounted briefing uses stable known slots with case-insensitive active selection");
                    // Selection is just a preview. Persistence follows the active
                    // loaded level even when the user browses another scene.
                    app.SelectNextBriefingScene();
                    Access::PersistDiagnosticProgress(app);
                    Access::SetDiagnosticProgressLevel(app, "MINSK", codes, 22U);
                    Access::PersistDiagnosticProgress(app);
                    auto mounted = store.Load(*app.active_profile_id(), *app.active_character_id());
                    Check(mounted && *mounted && (*mounted)->progress.missions.size() == 3U,
                        "two mounted levels preserve separate progress beside legacy slot zero");
                    if (mounted && *mounted)
                    {
                        const auto& records = (*mounted)->progress.missions;
                        const auto find_slot = [&records](const std::uint16_t slot) {
                            return std::find_if(records.begin(), records.end(),
                                [slot](const auto& record) { return record.mission_slot == slot; });
                        };
                        const auto legacy = find_slot(0U);
                        const auto toronto = find_slot(32U);
                        const auto minsk = find_slot(41U);
                        Check(legacy != records.end() && !legacy_progress.empty() &&
                                  *legacy == legacy_progress.front() &&
                                  toronto != records.end() && toronto->best_score == 1600U &&
                                  toronto->checkpoint_mask == 3U &&
                                  minsk != records.end() && minsk->best_score == 2700U &&
                                  minsk->checkpoint_mask == 3U,
                            "active mounted codes retain independent scores and checkpoints while legacy progress survives");
                        const auto saves_before_unknown = app.sandbox_3d_snapshot()->campaign_progress_saves;
                        Access::SetDiagnosticProgressLevel(app, "CUSTOM", codes, 99U);
                        Access::PersistDiagnosticProgress(app);
                        auto unknown = store.Load(*app.active_profile_id(), *app.active_character_id());
                        Check(unknown && *unknown &&
                                  (*unknown)->progress == (*mounted)->progress &&
                                  (*unknown)->revision == (*mounted)->revision &&
                                  app.sandbox_3d_snapshot()->campaign_progress_saves == saves_before_unknown,
                            "unknown mounted code never overwrites a diagnostic campaign record");
                        Access::SetDiagnosticProgressLevel(app, "MINSK", codes, 99U, false, true);
                        Access::PersistDiagnosticProgress(app);
                        const auto fallback = store.Load(*app.active_profile_id(), *app.active_character_id());
                        Check(fallback && *fallback && (*fallback)->revision == (*mounted)->revision &&
                                  (*fallback)->progress == (*mounted)->progress,
                            "synthetic fallback cannot claim progress on the requested mounted level");
                        Access::SetDiagnosticProgressLevel(app, "", {}, 33U, true);
                        Access::PersistDiagnosticProgress(app);
                        const auto cooked = store.Load(*app.active_profile_id(), *app.active_character_id());
                        Check(cooked && *cooked && (*cooked)->progress.missions.size() == 3U &&
                                  std::any_of((*cooked)->progress.missions.begin(),
                                      (*cooked)->progress.missions.end(), [](const auto& record) {
                                          return record.mission_slot == 0U && record.best_score == 3800U;
                                      }),
                            "cooked geometry still saves to the standalone diagnostic slot");
                    }
                    const std::array<std::string, 2U> reordered{"TORONTO1", "MINSK"};
                    Access::SetDiagnosticProgressLevel(app, "MINSK", reordered, 22U);
                    const auto& reordered_scenes = app.briefing_room_session().scenes();
                    Check(reordered_scenes.size() == 2U &&
                              reordered_scenes[0U].mission_slot == 32U &&
                              reordered_scenes[1U].mission_slot == 41U,
                        "mounted progress slots survive changed discovery order and filtered rosters");
                }
            }
            Access::ReleaseDiagnosticScene(app);
        }
    }

    std::error_code rm_error;
    std::filesystem::remove_all(save_dir, rm_error);
}

void TestSandboxCampaignProgressNarrowDbFailSoft(
    const omega::runtime::RuntimeSettings& settings)
{
    // 11b. Narrow default SaveDatabase (max_key_bytes = 96 < 103) must fail soft:
    //      zero campaign saves, sandbox objective completion still succeeds cleanly!
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path save_dir =
        std::filesystem::temp_directory_path() /
        ("omega-sandbox-campaign-narrow-" + std::to_string(stamp));
    omega::persistence::SaveDatabaseLimits narrow_limits{};
    narrow_limits.max_key_bytes = 96U;
    auto bootstrapped =
        omega::app::NativePersistence::Bootstrap(save_dir, narrow_limits);
    auto config = omega::runtime::ParseConfigText("");
    Check(bootstrapped.has_value() && config.has_value(),
        "narrow-key NativePersistence bootstraps for fail-soft test");
    if (bootstrapped && config)
    {
        auto created = Access::CreateSandbox(std::move(*config), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            false, std::nullopt, std::nullopt, std::nullopt,
            std::make_unique<omega::app::NativePersistence>(std::move(*bootstrapped)));
        Check(created.has_value(), "3D sandbox creates with narrow-key NativePersistence");
        if (created)
        {
            auto app = std::move(*created);
            static_cast<void>(Access::ApplyCommand(
                app, omega::app::FrontEndCommand{
                         .type = omega::app::FrontEndCommandType::CreateFirstProfile}));
            static_cast<void>(Access::ApplyCommand(
                app, omega::app::FrontEndCommand{
                         .type = omega::app::FrontEndCommandType::SetActiveProfile,
                         .profile_slot = omega::app::FrontEndProfileSlot::First}));
            static_cast<void>(Access::ApplyCommand(
                app, omega::app::FrontEndCommand{
                         .type = omega::app::FrontEndCommandType::CreateFirstCharacter}));
            static_cast<void>(Access::ApplyCommand(
                app, omega::app::FrontEndCommand{
                         .type = omega::app::FrontEndCommandType::SetActiveCharacter,
                         .character_slot = omega::app::FrontEndCharacterSlot::First}));

            constexpr float kDt = 1.0F / 60.0F;
            bool all_steps_ok = true;
            for (int i = 0; i < 30; ++i)
            {
                if (!app.StepSandbox3D({.move_forward = 1.0F}, kDt))
                {
                    all_steps_ok = false;
                    break;
                }
            }
            const auto after_obj1 = app.sandbox_3d_snapshot();
            Check(all_steps_ok && after_obj1 &&
                      after_obj1->objective_states[0U] ==
                          omega::gameplay::MissionObjectiveState::Completed &&
                      after_obj1->campaign_progress_saves == 0U,
                "narrow-key DB (96 < 103) fails soft with 0 campaign saves while sandbox play succeeds");
            Access::ReleaseDiagnosticScene(app);
        }
    }

    std::error_code rm_error;
    std::filesystem::remove_all(save_dir, rm_error);
}

void TestSpatialBvhCloseWallCameraNeverPushesBehind(
    const omega::runtime::RuntimeSettings& settings)
{
    // 12. Regression for Wave 5 IMPORTANT #1: when a wall sits closer than
    //     0.25 units behind the follow target (e.g. y = -0.10 while target is
    //     at y = 0), ComputeClippedSandboxFollowEye MUST keep active_camera_eye
    //     strictly in front of the wall (y > -0.10), never pushing behind it!
    omega::runtime::CookedSandboxScene close_wall_scene{};
    close_wall_scene.spatial.terrain_cells.push_back(omega::asset::SpatialMeshIR{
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
    });
    // Vertical wall right behind target at y = -0.10 spanning z in [2.5, 16.0]
    // (above player body at floor z=0..2 so player settles cleanly at (0,0,2.0),
    // while camera ray from target z=3.0 toward y=-16 hits wall at y=-0.10,
    // distance ~ 0.11 < 0.25!).
    close_wall_scene.spatial.terrain_cells.push_back(omega::asset::SpatialMeshIR{
        .vertices = {
            {.x = -20.0F, .y = -0.10F, .z = 2.5F},
            {.x = 20.0F, .y = -0.10F, .z = 2.5F},
            {.x = 20.0F, .y = -0.10F, .z = 16.0F},
            {.x = -20.0F, .y = -0.10F, .z = 16.0F},
        },
        .triangles = {
            {.vertex_indices = {0U, 1U, 2U}},
            {.vertex_indices = {0U, 2U, 3U}},
        },
    });
    close_wall_scene.spatial_chunk_count = 2U;
    close_wall_scene.total_package_chunks = 2U;

    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "close-wall config parses");
    if (!config)
        return;
    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::move(close_wall_scene));
    Check(created.has_value(), "close-wall cooked 3D sandbox creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto snap = app.sandbox_3d_snapshot();
    Check(snap && snap->follow_camera_clipped &&
              snap->active_camera_eye.y > -0.10F &&
              snap->active_camera_eye.y < snap->player_state.position.y,
        "close wall at y=-0.10 (< 0.25 units from target) keeps follow camera strictly in front of wall");
    auto frame = Access::CaptureCurrentFrame(app);
    Check(frame.has_value() && !frame->empty(),
        "close-wall clipped follow camera renders a valid offscreen frame");
    Access::ReleaseDiagnosticScene(app);
}

void TestStealthAuditoryAlertAndThrowableBallistics(
    const omega::runtime::RuntimeSettings& settings)
{
    // 13. Wave 6 stealth_cover auditory detection + zero-heap BallisticProjectilePool:
    //     (a) Unsuppressed shot facing away from an out-of-vision-range NPC (26 > 20)
    //         alerts/escalates the NPC via EvaluateNoiseStimulus.
    //     (b) Interactive 'G' key spawns an arcing throwable rendered live as a 3D
    //         marker mesh, bounces off SpatialBvh floor, detonates on fuse expiry,
    //         and deals splash damage via QuerySplashRadius neutralizing the NPC.
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "stealth/ballistics sandbox config parses");
    if (!config)
        return;
    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
    Check(created.has_value(), "stealth/ballistics sandbox creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto gpu_host0 = Access::HostGpuSnapshot(app);
    auto play_run = app.Run(1, -1,
        omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
    Check(play_run.has_value(), "stealth/ballistics sandbox enters DiagnosticPlay");

    // (a) Advance ~5 units forward so player sits at distance ~21 from the NPC
    //     (still strictly outside the NPC's 20-unit vision range, so Patrol stays
    //     unalerted), then turn 90 degrees (+X, away from the +Y NPC) and fire one
    //     unsuppressed shot -> within the 36-unit UnsuppressedShot hearing radius
    //     with intensity > 0.25 threshold, alerting the out-of-LOS NPC via
    //     EvaluateNoiseStimulus with 0 hitscan hits!
    constexpr float kDt = 1.0F / 60.0F;
    for (int i = 0; i < 12; ++i)
        static_cast<void>(app.StepSandbox3D({.move_forward = 1.0F}, kDt));
    const auto snap0 = app.sandbox_3d_snapshot();
    Check(snap0 && snap0->alerted_or_chasing_npc_count == 0U &&
              snap0->stealth_noise_alerts_triggered == 0U,
        "out-of-range NPC starts unalerted in Patrol before unsuppressed shot");
    auto shot_step = app.StepSandbox3D(
        {.yaw_delta = 1.5707963F, .fire_held = true}, kDt);
    const auto after_noise = app.sandbox_3d_snapshot();
    Check(shot_step.has_value() && after_noise &&
              after_noise->player_shots_fired == 1U &&
              after_noise->player_hits_landed == 0U &&
              after_noise->stealth_noise_alerts_triggered >= 1U &&
              after_noise->alerted_or_chasing_npc_count == 1U,
        "unsuppressed shot facing away alerts out-of-LOS NPC via EvaluateNoiseStimulus");

    // (b) Turn back toward +Y and press interactive 'G' hotkey to throw an arcing
    //     projectile; verify live 3D marker draw, SpatialBvh floor bounce, and detonation.
    Check(app.StepSandbox3D({.yaw_delta = -1.5707963F}, kDt).has_value(),
        "player turns back toward +Y");
    const std::size_t draws_before_throw = Access::ActiveMeshDrawList(app).size();
    Check(PushKey(SDL_SCANCODE_G, true), "throw hotkey 'G' keydown enqueues");
    Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
    auto throw_run = app.Run(1);
    Check(PushKey(SDL_SCANCODE_G, false), "throw hotkey 'G' keyup enqueues");
    const auto after_throw = app.sandbox_3d_snapshot();
    Check(throw_run.has_value() && after_throw &&
              after_throw->projectiles_spawned == 1U &&
              after_throw->active_projectile_count == 1U &&
              Access::ActiveMeshDrawList(app).size() == draws_before_throw + 1U,
        "pressing 'G' spawns an arcing throwable and appends its live 3D marker mesh draw command");

    for (int i = 0; i < 100; ++i)
    {
        if (!app.StepSandbox3D({}, kDt))
        {
            Check(false, "throwable flight/bounce/detonation step succeeds");
            break;
        }
    }
    const auto after_detonate = app.sandbox_3d_snapshot();
    Check(after_detonate &&
              after_detonate->projectile_bounces >= 1U &&
              after_detonate->projectile_detonations == 1U &&
              after_detonate->active_projectile_count == 0U &&
              after_detonate->projectile_splash_hits >= 1U,
        "throwable bounces off SpatialBvh floor, detonates on fuse expiry, and lands splash hit via QuerySplashRadius");

    // (c) Regression for Wave 6 NIT #4: neutralizing NPC 0 while NPC 1 remains
    //     alive must continue animating shared npc_mesh_handle from living NPC 1
    //     without freezing or leaking GPU slots.
    {
        Check(Access::AddSecondLivingNpcAndNeutralizeFirst(app),
            "second living NPC attaches while NPC 0 is neutralized");
        const auto npc_handle_before = Access::SandboxNpcMeshHandle(app);
        const std::uint64_t uploads_before = app.sandbox_3d_snapshot()->actor_skin_uploads;
        Check(app.StepSandbox3D({}, kDt).has_value(),
            "sandbox steps cleanly with NPC 0 neutralized and NPC 1 alive");
        const auto after_npc1_step = app.sandbox_3d_snapshot();
        const auto& mixed_draws = Access::ActiveMeshDrawList(app);
        const auto neut_handle = Access::SandboxNpcNeutralizedMeshHandle(app);
        const auto alert_handle = Access::SandboxNpcAlertMeshHandle(app);
        const auto live_handle = Access::SandboxNpcMeshHandle(app);
        const auto expected_npc1_mesh =
            alert_handle.valid() ? alert_handle : live_handle;
        const std::size_t expected_slots = alert_handle.valid() ? 8U : 7U;
        bool saw_distinct_npc_meshes = false;
        if (mixed_draws.size() >= 5U)
        {
            // Env(2) + Player(1) + NPC0(neutralized) + NPC1(alive/alert)
            saw_distinct_npc_meshes =
                mixed_draws.commands()[3U].mesh == neut_handle &&
                mixed_draws.commands()[4U].mesh == expected_npc1_mesh &&
                neut_handle != expected_npc1_mesh;
        }
        Check(after_npc1_step &&
                  after_npc1_step->npc_count == 2U &&
                  after_npc1_step->alive_npc_count == 1U &&
                  npc_handle_before.valid() &&
                  live_handle.valid() &&
                  neut_handle.valid() &&
                  saw_distinct_npc_meshes &&
                  after_npc1_step->actor_skin_uploads >= uploads_before + 2U &&
                  Access::HostMeshSnapshot(app).resident_slots == expected_slots,
            "neutralizing NPC 0 gives it a distinct Band-3 slate mesh while living NPC 1 keeps animating Band-1/2 mesh in-place with 0 leaks");
    }

    Access::ReleaseDiagnosticScene(app);
    const auto gpu_clean = Access::HostMeshSnapshot(app);
    const auto gpu_host_clean = Access::HostGpuSnapshot(app);
    Check(gpu_clean.resident_slots == 0U && gpu_clean.reserved_slots == 0U &&
              gpu_host_clean.textures.resident_slots + 2U ==
                  gpu_host0.textures.resident_slots,
        "stealth/ballistics sandbox teardown leaves 0 resident meshes and releases both textures");
}

void TestLiveAudioMixStreamAttachEnqueueAndDetach(
    const omega::runtime::RuntimeSettings& settings)
{
    // 14. Wave 7 real-time AudioMixStream -> SdlAudioService attach, lock-free
    //     SPSC cue enqueue across gunfire/reload/throw/detonation/objective,
    //     hot-reload re-attach, and clean detach before teardown.
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "live-audio sandbox config parses");
    if (!config)
        return;
    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
    Check(created.has_value(), "live-audio sandbox creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto audio0 = Access::AudioSnapshot(app);
    const auto snap0 = app.sandbox_3d_snapshot();
    Check(audio0.realtime_mix_attached && snap0 && snap0->realtime_audio_attached &&
              snap0->realtime_audio_enqueued == 0U,
        "3D sandbox attaches lock-free AudioMixStream to SdlAudioService on startup");

    constexpr float kDt = 1.0F / 60.0F;
    // Trigger gunfire cue -> reload cue -> throwable cue -> detonation + optional bonus cue.
    Check(app.StepSandbox3D({.fire_held = true}, kDt).has_value(),
        "live-audio gunfire step succeeds");
    Check(app.StepSandbox3D({.reload_pressed = true}, kDt).has_value(),
        "live-audio reload step succeeds");
    Check(app.StepSandbox3D({.throw_pressed = true}, kDt).has_value(),
        "live-audio throw step succeeds");
    for (int i = 0; i < 100; ++i)
    {
        if (!app.StepSandbox3D({}, kDt))
        {
            Check(false, "live-audio detonation step succeeds");
            break;
        }
    }
    const auto after_cues = app.sandbox_3d_snapshot();
    Check(after_cues && after_cues->realtime_audio_attached &&
              after_cues->realtime_audio_enqueued >= 5U &&
              after_cues->mission_graph_bonus_completed &&
              (after_cues->mission_graph_checkpoint_mask & 4U) == 4U,
        "gunfire, reload, throw, detonation, and optional bonus enqueue lock-free SPSC AudioMixStream cues");

    // Clean teardown must detach the live stream from SdlAudioService BEFORE
    // destroying AudioMixStream so no dangling pointer can ever be observed.
    Access::ReleaseDiagnosticScene(app);
    const auto audio_after_release = Access::AudioSnapshot(app);
    Check(!audio_after_release.realtime_mix_attached,
        "ReleaseDiagnosticScene detaches AudioMixStream cleanly from SdlAudioService");
}

void TestMissionGraphCheckpointsAndTacticalClearColor(
    const omega::runtime::RuntimeSettings& settings)
{
    // 15. Wave 7 MissionGraphRuntime multi-phase DAG, F6/F7 transactional
    //     checkpoint save/restore, HUD PH/CHK display, and tactical dark-navy
    //     clear color (10, 15, 26, 255) in DiagnosticPlay vs default in menus.
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "mission-graph checkpoint sandbox config parses");
    if (!config)
        return;
    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
    Check(created.has_value(), "mission-graph checkpoint sandbox creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto gpu_host0 = Access::HostGpuSnapshot(app);

    // Menus preserve default clear color; DiagnosticPlay activates tactical dark navy.
    Access::SetFrontEndMode(app, omega::app::FrontEndMode::Title);
    Check(Access::ActiveClearColor(app) == omega::runtime::kDefaultRenderClearColor,
        "Title menu preserves default render clear color");

    auto play_run = app.Run(1, -1,
        omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
    Check(play_run.has_value() &&
              Access::ActiveClearColor(app) == kExpectedTactical3DClearColor,
        "3D sandbox DiagnosticPlay uses tactical dark-navy clear color (10, 15, 26, 255)");

    auto navy_frame = Access::CaptureCurrentFrame(app);
    Check(navy_frame.has_value() && !navy_frame->empty() &&
              CountExactPixels(*navy_frame, kExpectedTactical3DClearColor) > 0U &&
              CountNonClearPixels(*navy_frame, kExpectedTactical3DClearColor) > 0U,
        "3D sandbox offscreen render shows tactical dark-navy sky pixels and lit 3D geometry");

    // Fail-closed restore before any checkpoint is captured.
    Check(!app.RestoreSandbox3DCheckpoint().has_value(),
        "RestoreSandbox3DCheckpoint fails closed before any checkpoint is captured");

    // Verify initial Phase 1 DAG state (Obj 1 Active, Obj 2 Locked, Obj 3 Optional Active).
    const auto snap0 = app.sandbox_3d_snapshot();
    Check(snap0 && snap0->mission_graph_active &&
              snap0->mission_graph_phase == 1U &&
              snap0->mission_graph_total_phases == 2U &&
              snap0->objective_states[0U] ==
                  omega::gameplay::MissionObjectiveState::Active &&
              snap0->objective_states[1U] ==
                  omega::gameplay::MissionObjectiveState::Locked &&
              snap0->objective_states[2U] ==
                  omega::gameplay::MissionObjectiveState::Active &&
              !snap0->checkpoint_saved &&
              snap0->hud_text.find("PH 1/2") != std::string::npos &&
              snap0->hud_text.find("CHK") == std::string::npos,
        "initial MissionGraphRuntime starts in Phase 1 with Obj 2 Locked and no CHK badge");

    // Walk into Phase 1 trigger -> completes Obj 1, unlocks Obj 2, enters Phase 2.
    constexpr float kDt = 1.0F / 60.0F;
    for (int i = 0; i < 30; ++i)
        static_cast<void>(app.StepSandbox3D({.move_forward = 1.0F}, kDt));
    const auto phase2_snap = app.sandbox_3d_snapshot();
    Check(phase2_snap && phase2_snap->mission_graph_phase == 2U &&
              phase2_snap->objective_states[0U] ==
                  omega::gameplay::MissionObjectiveState::Completed &&
              phase2_snap->objective_states[1U] ==
                  omega::gameplay::MissionObjectiveState::Active &&
              phase2_snap->mission_graph_checkpoint_mask == 1U &&
              phase2_snap->hud_text.find("PH 2/2") != std::string::npos,
        "completing Phase 1 unlocks Phase 2 (EliminateGroup) and updates HUD to PH 2/2");

    // Press interactive F6 hotkey to capture Phase 2 checkpoint.
    Check(PushKey(SDL_SCANCODE_F6, true), "checkpoint capture F6 keydown enqueues");
    Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
    auto f6_run = app.Run(1);
    Check(PushKey(SDL_SCANCODE_F6, false), "checkpoint capture F6 keyup enqueues");
    const auto after_f6 = app.sandbox_3d_snapshot();
    Check(f6_run.has_value() && after_f6 && after_f6->checkpoint_saved &&
              after_f6->checkpoint_capture_count == 1U &&
              after_f6->hud_text.find("CHK") != std::string::npos,
        "pressing F6 captures in-memory MissionGraphRuntime checkpoint and shows CHK badge on HUD");
    const float saved_player_y = after_f6 ? after_f6->player_state.position.y : 0.0F;
    const std::uint16_t saved_mag = after_f6 ? after_f6->active_magazine_ammo : 0U;

    // Mutate state heavily: neutralize NPC (MissionOutcome::Succeeded), spend ammo, and move.
    for (int i = 0; i < 45; ++i)
        static_cast<void>(app.StepSandbox3D({.move_forward = 1.0F, .fire_held = true}, kDt));
    const auto mutated = app.sandbox_3d_snapshot();
    Check(mutated && mutated->alive_npc_count == 0U &&
              mutated->mission_outcome == omega::gameplay::MissionOutcome::Succeeded &&
              mutated->active_magazine_ammo < saved_mag &&
              mutated->player_state.position.y > saved_player_y + 2.0F &&
              mutated->mission_graph_checkpoint_mask == 3U,
        "post-checkpoint combat completes Phase 2 (Succeeded), spends ammo, and moves player");

    // Press interactive F7 hotkey to rewind transactionally back to the F6 checkpoint!
    Check(PushKey(SDL_SCANCODE_F7, true), "checkpoint restore F7 keydown enqueues");
    Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
    auto f7_run = app.Run(1);
    Check(PushKey(SDL_SCANCODE_F7, false), "checkpoint restore F7 keyup enqueues");
    const auto after_f7 = app.sandbox_3d_snapshot();
    Check(f7_run.has_value() && after_f7 &&
              after_f7->checkpoint_restore_count == 1U &&
              after_f7->mission_outcome == omega::gameplay::MissionOutcome::InProgress &&
              after_f7->objective_states[0U] ==
                  omega::gameplay::MissionObjectiveState::Completed &&
              after_f7->objective_states[1U] ==
                  omega::gameplay::MissionObjectiveState::Active &&
              after_f7->mission_graph_checkpoint_mask == 1U &&
              after_f7->alive_npc_count == 1U &&
              after_f7->active_magazine_ammo == saved_mag &&
              std::abs(after_f7->player_state.position.y - saved_player_y) < 0.75F &&
              after_f7->hud_text.find("OBJ 1/2") != std::string::npos &&
              after_f7->hud_text.find("PH 2/2") != std::string::npos &&
              after_f7->hud_text.find("CHK") != std::string::npos,
        "pressing F7 restores MissionGraphRuntime, player position, ammo, NPC life, and HUD transactionally");

    // Re-complete Phase 2 cleanly after restore to prove restored runtime stays live.
    for (int i = 0; i < 45; ++i)
        static_cast<void>(app.StepSandbox3D({.fire_held = true}, kDt));
    const auto after_recomplete = app.sandbox_3d_snapshot();
    Check(after_recomplete &&
              after_recomplete->mission_outcome ==
                  omega::gameplay::MissionOutcome::Succeeded &&
              after_recomplete->mission_graph_checkpoint_mask == 3U &&
              after_recomplete->hud_text.find("OBJ 2/2") != std::string::npos,
        "restored MissionGraphRuntime advances cleanly back to Succeeded");

    // Direct Capture -> move/fire -> Restore proves exact player_anim_time &
    // player_walk_blend restoration and active audio voice stop on rewind.
    Check(app.StepSandbox3D({.move_forward = 1.0F}, kDt).has_value(),
        "pre-capture walk step establishes non-zero player_walk_blend");
    Check(app.CaptureSandbox3DCheckpoint().has_value(),
        "direct CaptureSandbox3DCheckpoint succeeds while walking");
    const auto anim_saved = app.sandbox_3d_snapshot();
    Check(anim_saved && anim_saved->player_walk_blend > 0.5F,
        "captured checkpoint records active walking blend");
    const float saved_anim_time = anim_saved ? anim_saved->player_anim_time : 0.0F;
    const float saved_walk_blend = anim_saved ? anim_saved->player_walk_blend : 0.0F;
    for (int i = 0; i < 10; ++i)
        static_cast<void>(app.StepSandbox3D({.fire_held = (i == 9)}, kDt));
    const auto anim_mutated = app.sandbox_3d_snapshot();
    Check(anim_mutated && anim_mutated->player_anim_time > saved_anim_time + 0.1F &&
              anim_mutated->player_walk_blend < 0.1F &&
              anim_mutated->audio_active_voices >= 1U,
        "post-capture idle+fire advances player_anim_time, drops walk_blend, and activates audio voice");
    Check(app.RestoreSandbox3DCheckpoint().has_value(),
        "direct RestoreSandbox3DCheckpoint succeeds");
    const auto anim_restored = app.sandbox_3d_snapshot();
    Check(anim_restored && anim_restored->player_anim_time == saved_anim_time &&
              anim_restored->player_walk_blend == saved_walk_blend &&
              anim_restored->audio_active_voices == 0U,
        "RestoreSandbox3DCheckpoint restores exact player_anim_time/player_walk_blend and stops active audio voices");

    Access::ReleaseDiagnosticScene(app);
    const auto gpu_clean = Access::HostMeshSnapshot(app);
    const auto gpu_host_clean = Access::HostGpuSnapshot(app);
    Check(!Access::AudioSnapshot(app).realtime_mix_attached &&
              gpu_clean.resident_slots == 0U && gpu_clean.reserved_slots == 0U &&
              gpu_host_clean.textures.resident_slots + 2U ==
                  gpu_host0.textures.resident_slots,
        "mission-graph checkpoint sandbox teardown detaches audio and leaks 0 GPU resources");
}

void TestLiveCoopUdpMultiplayerSandbox(
    const omega::runtime::RuntimeSettings& settings)
{
    // 16. Wave 8 live 127.0.0.1 UDP co-op multiplayer in OmegaApp --3d-sandbox:
    //     Host OmegaApp (--mp-host=0 ephemeral port) + live MpSessionRunner client
    //     exchanging OOPOSE01 poses over OS loopback UDP, rendering the connected
    //     remote peer LIVE as a distinct Emerald-Green Band-4 rigged 11-joint
    //     humanoid, updating HUD to MP H:1, freeing its GPU slot on disconnect,
    //     and tearing down cleanly with 0 leaks.
    {
        auto bad_cfg = omega::runtime::ParseConfigText("");
        Check(bad_cfg.has_value(), "MP mutual-exclusion config parses");
        if (bad_cfg)
        {
            const omega::runtime::LaunchMpJoinTarget join_target{
                .ipv4_octets = {127U, 0U, 0U, 1U},
                .port = 27960U,
            };
            auto both = Access::CreateSandbox(std::move(*bad_cfg), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                false, std::nullopt, std::nullopt, std::nullopt, nullptr,
                std::uint16_t{0U}, join_target);
            Check(!both.has_value(),
                "OmegaApp rejects combining mp_host_port and mp_join_target fail-closed");
        }
    }

    auto host_config = omega::runtime::ParseConfigText("");
    Check(host_config.has_value(), "MP host sandbox config parses");
    if (!host_config)
        return;

    auto created_host = Access::CreateSandbox(std::move(*host_config), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::nullopt, std::nullopt, nullptr,
        std::uint16_t{0U}, std::nullopt, std::nullopt, std::string{"AlphaLead"});
    Check(created_host.has_value(), "MP host 3D sandbox creates cleanly on ephemeral UDP port");
    if (!created_host)
        return;

    auto host_app = std::move(*created_host);
    const auto gpu_host0 = Access::HostGpuSnapshot(host_app);
    const auto snap0 = host_app.sandbox_3d_snapshot();
    Check(snap0 && snap0->mp_session_active && snap0->mp_is_host &&
              snap0->mp_bound_port != 0U && snap0->mp_remote_peer_count == 0U &&
              snap0->mp_local_player_name == "AlphaLead" &&
              snap0->hud_text.find("MP H:0") != std::string::npos,
        "MP host 3D sandbox starts live UDP host session with custom mp_player_name and displays MP H:0 on HUD");
    if (!snap0 || snap0->mp_bound_port == 0U)
        return;

    auto play_run = host_app.Run(1, -1,
        omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
    Check(play_run.has_value(), "MP host 3D sandbox enters DiagnosticPlay");
    const std::size_t draws_before_peer = Access::ActiveMeshDrawList(host_app).size();

    // Launch a real in-process OS loopback UDP client pointing at the host's bound port.
    omega::multiplayer_net::MpSessionRunner client;
    const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
        .host_endpoint =
            omega::multiplayer_net::MpIpv4Endpoint::Loopback(snap0->mp_bound_port),
        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
        .player_name = "CoopAlly",
        .client_nonce = 777U,
        .auto_ready = true,
        .interpolation_delay_ms = 0U,
    };
    const auto client_started = client.StartClient(client_cfg, 0U);
    Check(client_started.has_value() && client.IsRunning(),
        "in-process live UDP MpSessionRunner client starts against host port");

    constexpr float kDt = 1.0F / 60.0F;
    constexpr float kClientX = 6.0F;
    constexpr float kClientY = 8.0F;
    constexpr float kClientZ = 2.0F;
    std::uint32_t client_tick = 0U;
    bool peer_synced = false;
    for (int step = 0; step < 30; ++step)
    {
        const omega::multiplayer::SandboxActorPoseFrame client_pose{
            .peer_slot = 1U,
            .tick = ++client_tick,
            .pos = {kClientX, kClientY, kClientZ},
            .yaw_radians = 0.75F,
            .anim_phase = static_cast<float>(step) * kDt,
            .hp = 100.0F,
            .flags = omega::multiplayer::kSandboxPoseFlagMoving,
            .objective_mask = 0U,
        };
        static_cast<void>(client.Step(static_cast<double>(kDt), client_pose));
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        const auto host_step = host_app.StepSandbox3D({.move_forward = 0.1F}, kDt);
        Check(host_step.has_value(), "MP host sandbox step succeeds");
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        const auto s = host_app.sandbox_3d_snapshot();
        if (s && s->mp_remote_peer_count == 1U && s->mp_remote_peers_with_pose == 1U &&
            s->mp_pose_packets_received >= 2U)
        {
            peer_synced = true;
            break;
        }
    }

    const auto synced_snap = host_app.sandbox_3d_snapshot();
    const auto& synced_draws = Access::ActiveMeshDrawList(host_app);
    const auto peer_mesh = Access::SandboxRemotePeerMeshHandle(host_app, 0U);
    bool found_peer_draw_cmd = false;
    bool peer_draw_world_origin_ok = false;
    for (std::size_t i = 0U; i < synced_draws.size(); ++i)
    {
        if (synced_draws.commands()[i].mesh == peer_mesh &&
            synced_draws.commands()[i].texture == Access::SandboxHudTexture(host_app))
        {
            found_peer_draw_cmd = true;
            const auto& cmd = synced_draws.commands()[i];
            peer_draw_world_origin_ok =
                std::isfinite(cmd.world_origin.x) &&
                std::isfinite(cmd.world_origin.y) &&
                std::isfinite(cmd.world_origin.z) &&
                std::isfinite(cmd.normal_yaw_radians) &&
                std::fabs(cmd.world_origin.x - kClientX) < 0.5F &&
                std::fabs(cmd.world_origin.y - kClientY) < 0.5F;
            break;
        }
    }
    const auto client_peers = client.RemotePeerSnapshots();
    Check(peer_synced && synced_snap &&
              synced_snap->mp_remote_peer_count == 1U &&
              synced_snap->mp_remote_peers_with_pose == 1U &&
              std::fabs(synced_snap->mp_remote_peer_positions[0U].x - kClientX) < 0.5F &&
              std::fabs(synced_snap->mp_remote_peer_positions[0U].y - kClientY) < 0.5F &&
              std::fabs(synced_snap->mp_remote_peer_positions[0U].z - kClientZ) < 0.5F &&
              synced_snap->hud_text.find("MP H:1") != std::string::npos &&
              peer_mesh.valid() &&
              synced_draws.size() == draws_before_peer + 1U &&
              found_peer_draw_cmd &&
              peer_draw_world_origin_ok &&
              Access::HostMeshSnapshot(host_app).resident_slots == 7U &&
              !client_peers.empty() && client_peers[0U].has_pose &&
              client_peers[0U].player_name.view() == "AlphaLead",
        "live 127.0.0.1 UDP co-op sync renders connected remote peer as smooth-shaded Emerald Band-4 humanoid at client world position with world_origin + normal_yaw_radians, propagates AlphaLead host name, and updates HUD to MP H:1");

    auto coop_frame = Access::CaptureCurrentFrame(host_app);
    Check(coop_frame.has_value() && !coop_frame->empty() &&
              CountNonClearPixels(*coop_frame, kExpectedTactical3DClearColor) > 0U,
        "offscreen capture of live co-op 3D sandbox renders remote peer humanoid cleanly");

    // Verify per-remote-peer skinning cache skips redundant re-upload when
    // RefreshSandbox3DDrawList runs with unchanged (anim_phase, flags).
    {
        const std::uint64_t uploads_before_refresh =
            synced_snap ? synced_snap->actor_skin_uploads : 0U;
        Check(host_app.SetSandbox3DCameraMode(
                  omega::app::Sandbox3DCameraMode::ThirdPersonFollow).has_value(),
            "idle RefreshSandbox3DDrawList succeeds with connected remote peer");
        const auto after_idle_refresh = host_app.sandbox_3d_snapshot();
        Check(after_idle_refresh &&
                  after_idle_refresh->actor_skin_uploads == uploads_before_refresh &&
                  Access::SandboxRemotePeerMeshHandle(host_app, 0U) == peer_mesh,
            "remote peer skinning cache skips redundant GPU upload when anim_phase and flags are unchanged");
    }

    // Graceful client disconnect must clear remote peer and release its GPU mesh slot immediately.
    client.Stop(client.current_time_ms() + 16U);
    for (int step = 0; step < 6; ++step)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        static_cast<void>(host_app.StepSandbox3D({}, kDt));
    }
    const auto after_dc = host_app.sandbox_3d_snapshot();
    Check(after_dc && after_dc->mp_remote_peer_count == 0U &&
              after_dc->hud_text.find("MP H:0") != std::string::npos &&
              !Access::SandboxRemotePeerMeshHandle(host_app, 0U).valid() &&
              Access::ActiveMeshDrawList(host_app).size() == draws_before_peer &&
              Access::HostMeshSnapshot(host_app).resident_slots == 6U,
        "remote peer disconnect removes Emerald humanoid draw command, updates HUD to MP H:0, and frees GPU slot immediately");

    Access::ReleaseDiagnosticScene(host_app);
    const auto gpu_clean = Access::HostMeshSnapshot(host_app);
    const auto gpu_host_clean = Access::HostGpuSnapshot(host_app);
    Check(!Access::AudioSnapshot(host_app).realtime_mix_attached &&
              gpu_clean.resident_slots == 0U && gpu_clean.reserved_slots == 0U &&
              gpu_host_clean.textures.resident_slots + 2U ==
                  gpu_host0.textures.resident_slots,
        "live co-op MP sandbox teardown stops UDP runner cleanly and leaks 0 GPU resources");
}

[[nodiscard]] std::optional<std::filesystem::path> LocateResearchFacilityScene()
{
    const std::array<std::filesystem::path, 5U> candidates{{
        std::filesystem::path("samples/sdk6/research_facility.ooscene"),
        std::filesystem::path("../samples/sdk6/research_facility.ooscene"),
        std::filesystem::path("../../samples/sdk6/research_facility.ooscene"),
        std::filesystem::path("../../../samples/sdk6/research_facility.ooscene"),
        std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
            "samples" / "sdk6" / "research_facility.ooscene",
    }};
    for (const auto& candidate : candidates)
    {
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec) && !ec)
            return candidate;
    }
    return std::nullopt;
}

void TestResearchFacilityManifestCoverAndCheckpoints(
    const omega::runtime::RuntimeSettings& settings)
{
    // 17. Wave 9 manifest-driven --3d-sandbox booting cooked research_facility.ooscene:
    //     proves data-driven spawn, 3-phase 5-node MissionGraphRuntime DAG,
    //     4 triggers, 3 multi-waypoint patrolling NPCs, 6 authored cover boxes
    //     (24 CoverSegments), interactive 'C' tactical cover snap + CVR HUD badge,
    //     and F6/F7 checkpoint rewind preserving cover & mission state.
    const auto scene_path = LocateResearchFacilityScene();
    Check(scene_path.has_value(), "research_facility.ooscene locates cleanly");
    if (!scene_path)
        return;

    std::ifstream in(*scene_path, std::ios::binary);
    const std::string scene_text(
        (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto parsed = omega::asset::ParseProjectSceneSource(scene_text);
    Check(parsed.has_value(), "research_facility.ooscene parses cleanly");
    if (!parsed)
        return;
    auto compiled = omega::asset::CompileProjectSceneToCookedPackage(*parsed);
    Check(compiled.has_value(), "research_facility.ooscene compiles to OOCOOK01 package");
    if (!compiled)
        return;
    auto cooked_scene = omega::runtime::LoadCookedSandboxSceneFromPackage(*compiled);
    Check(cooked_scene.has_value() && cooked_scene->scene_manifest.has_value(),
        "CookedSandboxScene extracts CookedSceneManifestIR from research_facility package");
    if (!cooked_scene)
        return;

    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "research_facility sandbox config parses");
    if (!config)
        return;

    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::move(*cooked_scene));
    Check(created.has_value(), "research_facility cooked manifest boots in 3D sandbox");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto gpu_host0 = Access::HostGpuSnapshot(app);
    const auto snap0 = app.sandbox_3d_snapshot();
    Check(snap0 && snap0->uses_cooked_package_geometry &&
              snap0->uses_scene_manifest &&
              snap0->level_mesh_count == 18U &&
              snap0->player_state.grounded &&
              std::fabs(snap0->player_state.position.x - (-6.0F)) < 0.75F &&
              std::fabs(snap0->player_state.position.y - (-16.0F)) < 0.75F &&
              snap0->mission_graph_active &&
              snap0->mission_graph_total_phases == 3U &&
              snap0->mission_graph_node_count == 5U &&
              snap0->mission_graph_total_required == 4U &&
              snap0->mission_graph_phase == 1U &&
              snap0->total_triggers == 4U &&
              snap0->npc_count == 3U &&
              snap0->alive_npc_count == 3U &&
              snap0->cover_segment_count == 24U &&
              !snap0->player_in_cover &&
              snap0->follow_camera_clipped &&
              snap0->active_camera_eye.y > -20.0F &&
              snap0->hud_text.find("OBJ 0/4") != std::string::npos &&
              snap0->hud_text.find("PH 1/3") != std::string::npos,
        "research_facility boots with manifest spawn (-6,-16), wall-clipped follow camera inside wall_south_atrium, 3-phase 5-node DAG (PH 1/3, OBJ 0/4), 4 triggers, 3 patrolling NPCs, and 24 cover segments");

    auto play_run = app.Run(1, -1,
        omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
    Check(play_run.has_value(), "research_facility sandbox enters DiagnosticPlay");

    // Walk north (+Y) from (-6, -16) toward cover_atrium_desk_w (south face y=-11, x in [-8,-3]).
    constexpr float kDt = 1.0F / 60.0F;
    for (int i = 0; i < 12; ++i)
        static_cast<void>(app.StepSandbox3D({.move_forward = 1.0F}, kDt));

    // Press interactive 'C' hotkey to snap into tactical cover behind cover_atrium_desk_w.
    Check(PushKey(SDL_SCANCODE_C, true), "cover snap 'C' keydown enqueues");
    Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
    auto cover_run = app.Run(1);
    Check(PushKey(SDL_SCANCODE_C, false), "cover snap 'C' keyup enqueues");
    const auto in_cover_snap = app.sandbox_3d_snapshot();
    Check(cover_run.has_value() && in_cover_snap &&
              in_cover_snap->player_in_cover &&
              in_cover_snap->active_cover_height.has_value() &&
              *in_cover_snap->active_cover_height == omega::gameplay::CoverHeight::LowCover &&
              in_cover_snap->hud_text.find("CVR") != std::string::npos,
        "pressing 'C' snaps player to authored low cover behind cover_atrium_desk_w and displays CVR badge on HUD");

    // Verify crouched LowCover actually blocks an alerted/chasing NPC firing from
    // the north side of cover_atrium_desk_w (realistic eye/crouched Z heights).
    Access::SetSandboxNpcEngagingAt(app, 0U,
        omega::asset::Float3IR{.x = -6.0F, .y = -5.0F, .z = 2.0F},
        omega::asset::Float3IR{.x = 0.0F, .y = -1.0F, .z = 0.0F});
    for (int i = 0; i < 36; ++i)
        static_cast<void>(app.StepSandbox3D({}, kDt));
    const auto cover_blocked_snap = app.sandbox_3d_snapshot();
    Check(cover_blocked_snap && cover_blocked_snap->player_in_cover &&
              cover_blocked_snap->cover_blocked_shots >= 1U &&
              cover_blocked_snap->player_health.hitpoints == 100.0F,
        "crouched LowCover behind cover_atrium_desk_w blocks alerted NPC sight/fire with zero player damage");

    // Capture F6 checkpoint while in cover.
    Check(PushKey(SDL_SCANCODE_F6, true), "facility F6 checkpoint keydown enqueues");
    Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
    auto f6_run = app.Run(1);
    Check(PushKey(SDL_SCANCODE_F6, false), "facility F6 checkpoint keyup enqueues");
    const auto after_f6 = app.sandbox_3d_snapshot();
    Check(f6_run.has_value() && after_f6 && after_f6->checkpoint_saved &&
              after_f6->player_in_cover &&
              after_f6->hud_text.find("CVR") != std::string::npos &&
              after_f6->hud_text.find("CHK") != std::string::npos,
        "F6 captures checkpoint in research_facility while preserving CVR + CHK HUD badges");

    // Toggle 'C' off -> exits cover cleanly, then move toward atrium_entry trigger (-2,-7).
    Check(PushKey(SDL_SCANCODE_C, true), "cover release 'C' keydown enqueues");
    Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
    auto uncover_run = app.Run(1);
    Check(PushKey(SDL_SCANCODE_C, false), "cover release 'C' keyup enqueues");
    const auto after_uncover = app.sandbox_3d_snapshot();
    Check(uncover_run.has_value() && after_uncover &&
              !after_uncover->player_in_cover &&
              after_uncover->hud_text.find("CVR") == std::string::npos,
        "pressing 'C' a second time cleanly exits cover and removes CVR badge");

    // Strafe east (+X) and walk north (+Y) into atrium_entry trigger (-2, -7, r=3).
    for (int i = 0; i < 30; ++i)
        static_cast<void>(app.StepSandbox3D({.move_forward = 1.0F, .move_strafe = 0.75F}, kDt));
    const auto after_trigger = app.sandbox_3d_snapshot();
    Check(after_trigger && after_trigger->fired_triggers >= 1U &&
              after_trigger->mission_graph_completed_required >= 1U &&
              after_trigger->hud_text.find("OBJ 1/4") != std::string::npos,
        "entering manifest atrium_entry trigger completes reach_atrium (OBJ 1/4)");

    // Press F7 to rewind transactionally back to the in-cover checkpoint!
    Check(PushKey(SDL_SCANCODE_F7, true), "facility F7 restore keydown enqueues");
    Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
    auto f7_run = app.Run(1);
    Check(PushKey(SDL_SCANCODE_F7, false), "facility F7 restore keyup enqueues");
    const auto after_f7 = app.sandbox_3d_snapshot();
    Check(f7_run.has_value() && after_f7 &&
              after_f7->player_in_cover &&
              after_f7->fired_triggers == 0U &&
              after_f7->mission_graph_completed_required == 0U &&
              after_f7->hud_text.find("OBJ 0/4") != std::string::npos &&
              after_f7->hud_text.find("CVR") != std::string::npos,
        "F7 rewinds research_facility transactionally back to in-cover state with OBJ 0/4 and CVR restored");

    auto facility_frame = Access::CaptureCurrentFrame(app);
    Check(facility_frame.has_value() && !facility_frame->empty() &&
              CountNonClearPixels(*facility_frame, kExpectedTactical3DClearColor) > 0U,
        "offscreen capture of manifest-driven research_facility renders lit 3D scene");

    Access::ReleaseDiagnosticScene(app);
    const auto gpu_clean = Access::HostMeshSnapshot(app);
    const auto gpu_host_clean = Access::HostGpuSnapshot(app);
    Check(gpu_clean.resident_slots == 0U && gpu_clean.reserved_slots == 0U &&
              gpu_host_clean.textures.resident_slots + 2U ==
                  gpu_host0.textures.resident_slots,
        "research_facility manifest sandbox teardown leaves 0 resident meshes and releases both textures");
}

void TestInputProfileFileAutoLoadAndFailSoft(
    const omega::runtime::RuntimeSettings& settings)
{
    // 18. Wave 9 input_bindings.cfg auto-load into SdlInputService:
    //     valid custom profile loads cleanly; corrupt or unsafe path fails soft
    //     to DefaultInputBindingProfile without aborting startup.
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        ("omega-sandbox-input-profile-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(dir, dir_ec);
    const std::filesystem::path valid_cfg = dir / "input_bindings.cfg";
    const std::filesystem::path corrupt_cfg = dir / "corrupt_bindings.cfg";

    omega::runtime::InputBindingProfile custom_profile =
        omega::runtime::DefaultInputBindingProfile();
    const auto rebound = omega::runtime::RebindAction(
        custom_profile, omega::runtime::LogicalInputAction::MoveForward,
        omega::runtime::BindingSlot::Primary,
        omega::runtime::NeutralControlBinding::Key(omega::runtime::NeutralKeyCode::V),
        omega::runtime::RebindConflictPolicy::SwapWithConflictingSlot);
    const auto saved = omega::runtime::SaveInputBindingProfileToFile(valid_cfg, custom_profile);
    Check(!dir_ec && rebound.has_value() && saved.has_value(),
        "custom input_bindings.cfg writes atomically for auto-load test");

    if (rebound && saved)
    {
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "valid input-profile sandbox config parses");
        if (config)
        {
            auto created = Access::CreateSandbox(std::move(*config), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                false, std::nullopt, std::nullopt, std::nullopt, nullptr,
                std::nullopt, std::nullopt, valid_cfg);
            Check(created.has_value(), "sandbox boots with custom input_bindings.cfg");
            if (created)
            {
                auto app = std::move(*created);
                const auto snap = app.sandbox_3d_snapshot();
                Check(app.input_profile_loaded_from_file() &&
                          snap && snap->input_profile_loaded_from_file &&
                          snap->input_profile_conflict_free &&
                          app.active_input_binding_profile() == custom_profile,
                    "OmegaApp auto-loads valid input_bindings.cfg directly into SdlInputService");
                Access::ReleaseDiagnosticScene(app);
            }
        }
    }

    // Corrupt file fails soft to defaults.
    {
        std::ofstream bad_out(corrupt_cfg, std::ios::binary);
        bad_out << "not_a_valid_key=BadToken\n";
    }
    {
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "empty config parses for corrupt input_bindings fail-soft test");
        if (config)
        {
            auto created = Access::CreateSandbox(std::move(*config), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                false, std::nullopt, std::nullopt, std::nullopt, nullptr,
                std::nullopt, std::nullopt, corrupt_cfg);
            Check(created.has_value(), "corrupt input_bindings.cfg fails soft without aborting boot");
            if (created)
            {
                auto app = std::move(*created);
                Check(!app.input_profile_loaded_from_file() &&
                          app.active_input_binding_profile() ==
                              omega::runtime::DefaultInputBindingProfile(),
                    "corrupt input_bindings.cfg leaves SdlInputService at DefaultInputBindingProfile");
                Access::ReleaseDiagnosticScene(app);
            }
        }
    }

    std::error_code rm_ec;
    std::filesystem::remove_all(dir, rm_ec);
}

void TestWave9RegressionsTriggerReentryCrossFloorCoverAndSurviveNeutralize(
    const omega::runtime::RuntimeSettings& settings)
{
    // 19. Wave 9 review-fix regressions:
    //     (a) entering a downstream Phase-2 trigger before Phase 1 completes must
    //         NOT latch trigger.fired; re-entering after Phase 1 completes succeeds;
    //     (b) a ground-floor player standing beneath 2nd-floor cover_walkway_shield
    //         must NOT snap to the upper-floor cover segment;
    //     (c) Survive -> Neutralize + optional Neutralize completes cleanly even
    //         when all NPCs were already neutralized before Survive finishes.
    constexpr float kDt = 1.0F / 60.0F;
    const auto scene_path = LocateResearchFacilityScene();
    Check(scene_path.has_value(), "regression test locates research_facility.ooscene");
    if (scene_path)
    {
        std::ifstream in(*scene_path, std::ios::binary);
        const std::string scene_text(
            (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto parsed = omega::asset::ParseProjectSceneSource(scene_text);
        Check(parsed.has_value(), "regression test parses research_facility.ooscene");
        if (parsed)
        {
            auto compiled = omega::asset::CompileProjectSceneToCookedPackage(*parsed);
            Check(compiled.has_value(), "regression test compiles research_facility");
            if (compiled)
            {
                auto cooked_scene = omega::runtime::LoadCookedSandboxSceneFromPackage(*compiled);
                auto config = omega::runtime::ParseConfigText("");
                Check(cooked_scene.has_value() && config.has_value(),
                    "regression test cooks research_facility cleanly");
                if (cooked_scene && config)
                {
                    auto created = Access::CreateSandbox(std::move(*config), settings,
                        omega::runtime::ContentStartupState{}, false,
                        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                        false, std::nullopt, std::move(*cooked_scene));
                    Check(created.has_value(), "regression test boots research_facility");
                    if (created)
                    {
                        auto app = std::move(*created);
                        // (a) Early entry into Phase-2 security_override trigger (20, -5)
                        //     before Phase-1 atrium_entry (-2, -7) must NOT latch it.
                        Access::SetSandboxPlayerPosition(app,
                            omega::asset::Float3IR{.x = 20.0F, .y = -5.0F, .z = 2.0F});
                        Check(app.StepSandbox3D({}, kDt).has_value(), "early trigger step succeeds");
                        const auto after_early = app.sandbox_3d_snapshot();
                        Check(after_early && after_early->fired_triggers == 0U &&
                                  after_early->mission_graph_completed_required == 0U,
                            "entering downstream security_override trigger before Phase 1 does NOT latch trigger.fired");

                        // Complete Phase-1 atrium_entry (-2, -7), then re-enter security_override.
                        Access::SetSandboxPlayerPosition(app,
                            omega::asset::Float3IR{.x = -2.0F, .y = -7.0F, .z = 2.0F});
                        Check(app.StepSandbox3D({}, kDt).has_value(), "Phase-1 trigger step succeeds");
                        const auto after_phase1 = app.sandbox_3d_snapshot();
                        Check(after_phase1 && after_phase1->fired_triggers == 1U &&
                                  after_phase1->mission_graph_completed_required == 1U,
                            "completing Phase-1 atrium_entry advances required objectives to 1");

                        Access::SetSandboxPlayerPosition(app,
                            omega::asset::Float3IR{.x = 20.0F, .y = -5.0F, .z = 2.0F});
                        Check(app.StepSandbox3D({}, kDt).has_value(), "re-entering Phase-2 trigger succeeds");
                        const auto after_reentry = app.sandbox_3d_snapshot();
                        Check(after_reentry && after_reentry->fired_triggers == 2U &&
                                  after_reentry->mission_graph_completed_required == 2U,
                            "re-entering security_override after Phase 1 succeeds without soft-lock");

                        // (b) Cross-floor cover isolation: ground-floor player (feet z=0)
                        //     directly beneath 2nd-floor cover_walkway_shield (z=3.5..4.6,
                        //     x in [-6,4], y in [10.5,11.2]) must NOT snap to upper-floor cover.
                        Access::SetSandboxPlayerPosition(app,
                            omega::asset::Float3IR{.x = 0.0F, .y = 9.0F, .z = 2.0F});
                        Check(app.StepSandbox3D({.toggle_cover_pressed = true}, kDt).has_value(),
                            "cross-floor cover probe step succeeds");
                        const auto after_floor_probe = app.sandbox_3d_snapshot();
                        Check(after_floor_probe && !after_floor_probe->player_in_cover,
                            "ground-floor player directly beneath 2nd-floor cover_walkway_shield does NOT snap cross-floor");

                        Access::ReleaseDiagnosticScene(app);
                    }
                }
            }
        }
    }

    // (c) Survive -> Neutralize + optional Neutralize without soft-lock when all
    //     NPCs are neutralized before Survive finishes.
    {
        constexpr std::string_view kSurviveNeutralizeScene =
            "OOSCENE1\n"
            "floor pad -10 -10 10 10 0\n"
            "spawn 0 -4 0.1\n"
            "objective hold_brief survive 1 1 - 0.1\n"
            "objective clear_after neutralize 1 2 hold_brief\n"
            "objective bonus_elim neutralize 0 2 -\n"
            "patrol lone_guard 1.0 0,4,0.1 0,6,0.1\n";
        auto parsed = omega::asset::ParseProjectSceneSource(kSurviveNeutralizeScene);
        Check(parsed.has_value(), "Survive->Neutralize regression scene parses");
        if (parsed)
        {
            auto compiled = omega::asset::CompileProjectSceneToCookedPackage(*parsed);
            Check(compiled.has_value(), "Survive->Neutralize regression scene compiles");
            if (compiled)
            {
                auto cooked_scene = omega::runtime::LoadCookedSandboxSceneFromPackage(*compiled);
                auto config = omega::runtime::ParseConfigText("");
                Check(cooked_scene.has_value() && config.has_value(),
                    "Survive->Neutralize regression scene cooks cleanly");
                if (cooked_scene && config)
                {
                    auto created = Access::CreateSandbox(std::move(*config), settings,
                        omega::runtime::ContentStartupState{}, false,
                        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                        false, std::nullopt, std::move(*cooked_scene));
                    Check(created.has_value(), "Survive->Neutralize regression scene boots");
                    if (created)
                    {
                        auto app = std::move(*created);
                        Access::NeutralizeAllSandboxNpcs(app);
                        // Step past 0.1s SurviveTimer without firing again.
                        for (int i = 0; i < 12; ++i)
                            static_cast<void>(app.StepSandbox3D({}, kDt));
                        const auto final_snap = app.sandbox_3d_snapshot();
                        Check(final_snap &&
                                  final_snap->mission_outcome ==
                                      omega::gameplay::MissionOutcome::Succeeded &&
                                  final_snap->mission_graph_completed_required == 2U &&
                                  final_snap->mission_graph_bonus_completed,
                            "Survive->Neutralize and optional Neutralize both complete cleanly when all NPCs died prior to timer expiry");
                        Access::ReleaseDiagnosticScene(app);
                    }
                }
            }
        }
    }
}

void TestTacticalCrouchAimBlendingAndCheckpoints(
    const omega::runtime::RuntimeSettings& settings)
{
    // 19. Wave 10 M4 live tactical crouch/aim animation blending and F6/F7
    //     checkpoint blend preservation in --3d-sandbox.
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "tactical blending sandbox config parses");
    if (!config)
        return;

    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
    Check(created.has_value(), "tactical blending 3D sandbox creates cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto vertex_dist = [](const omega::asset::Float3IR& a,
                                const omega::asset::Float3IR& b) noexcept -> float {
        const float dx = a.x - b.x;
        const float dy = a.y - b.y;
        const float dz = a.z - b.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };

    // Place player right beside the synthetic arena cover block ([-22..-14, 8..12, 0..12]).
    Access::SetSandboxPlayerPosition(
        app, omega::asset::Float3IR{.x = -18.0F, .y = 6.0F, .z = 2.0F});
    constexpr float kDt = 1.0F / 60.0F;
    Check(app.StepSandbox3D({}, kDt).has_value(), "tactical idle baseline step succeeds");
    const auto idle_snap = app.sandbox_3d_snapshot();
    Check(idle_snap && !idle_snap->player_in_cover &&
              idle_snap->player_crouch_blend == 0.0F &&
              idle_snap->player_aim_blend == 0.0F &&
              !idle_snap->uses_cooked_animation_clips &&
              idle_snap->cooked_animation_clip_count == 0U,
        "standing idle baseline starts with zero crouch/aim blend and procedural clips");
    if (!idle_snap)
        return;

    // (a) Snap into cover -> crouch_blend ramps > 0 on first step and reaches 1.0,
    //     measurably shifting player_skinned_sample_vertex; leaving cover returns to 0.
    Check(app.StepSandbox3D({.toggle_cover_pressed = true}, kDt).has_value(),
        "tactical cover snap step succeeds");
    const auto cover_first = app.sandbox_3d_snapshot();
    Check(cover_first && cover_first->player_in_cover &&
              cover_first->player_crouch_blend > 0.0F &&
              cover_first->player_crouch_blend < 1.0F,
        "snapping into cover ramps player_crouch_blend smoothly above 0 on first step");

    for (int i = 0; i < 10; ++i)
        static_cast<void>(app.StepSandbox3D({}, kDt));
    const auto cover_full = app.sandbox_3d_snapshot();
    Check(cover_full && cover_full->player_in_cover &&
              cover_full->player_crouch_blend == 1.0F &&
              vertex_dist(cover_full->player_skinned_sample_vertex,
                  idle_snap->player_skinned_sample_vertex) > 0.05F,
        "holding cover reaches player_crouch_blend == 1.0 and measurably shifts skinned sample vertex");

    Check(app.StepSandbox3D({.toggle_cover_pressed = true}, kDt).has_value(),
        "tactical cover exit step succeeds");
    for (int i = 0; i < 10; ++i)
        static_cast<void>(app.StepSandbox3D({}, kDt));
    const auto cover_cleared = app.sandbox_3d_snapshot();
    Check(cover_cleared && !cover_cleared->player_in_cover &&
              cover_cleared->player_crouch_blend == 0.0F &&
              vertex_dist(cover_cleared->player_skinned_sample_vertex,
                  idle_snap->player_skinned_sample_vertex) < 1e-3F,
        "leaving cover smoothly blends player_crouch_blend back to 0 and restores standing pose");

    // (b) Hold fire -> aim_blend ramps > 0 and reaches 1.0, shifting skinned sample vertex.
    Check(app.StepSandbox3D({.fire_held = true}, kDt).has_value(),
        "tactical fire-aim first step succeeds");
    const auto aim_first = app.sandbox_3d_snapshot();
    Check(aim_first && aim_first->player_aim_blend > 0.0F &&
              aim_first->player_aim_blend < 1.0F,
        "holding fire ramps player_aim_blend smoothly above 0 on first step");

    for (int i = 0; i < 10; ++i)
        static_cast<void>(app.StepSandbox3D({.fire_held = true}, kDt));
    const auto aim_full = app.sandbox_3d_snapshot();
    Check(aim_full && aim_full->player_aim_blend == 1.0F &&
              vertex_dist(aim_full->player_skinned_sample_vertex,
                  idle_snap->player_skinned_sample_vertex) > 0.02F,
        "holding fire reaches player_aim_blend == 1.0 and measurably shifts skinned sample vertex");

    // Release fire back to zero, then build a combined intermediate crouch+aim pose and
    // verify F6/F7 checkpoint capture/restore preserves both blend weights and skinned pose.
    for (int i = 0; i < 10; ++i)
        static_cast<void>(app.StepSandbox3D({}, kDt));
    Check(app.StepSandbox3D({.toggle_cover_pressed = true}, kDt).has_value(),
        "re-entering cover for checkpoint test succeeds");
    for (int i = 0; i < 3; ++i)
        static_cast<void>(app.StepSandbox3D({}, kDt));
    for (int i = 0; i < 2; ++i)
        static_cast<void>(app.StepSandbox3D({.fire_held = true}, kDt));

    const auto pre_chk = app.sandbox_3d_snapshot();
    Check(pre_chk && pre_chk->player_in_cover &&
              pre_chk->player_crouch_blend > 0.5F &&
              pre_chk->player_aim_blend > 0.1F &&
              pre_chk->player_aim_blend < 1.0F,
        "pre-checkpoint state has non-zero crouch and intermediate aim blend weights");
    Check(app.CaptureSandbox3DCheckpoint().has_value(),
        "F6 CaptureSandbox3DCheckpoint succeeds with active crouch+aim blends");

    // Exit cover and release fire until both blends return to 0.
    static_cast<void>(app.StepSandbox3D({.toggle_cover_pressed = true}, kDt));
    for (int i = 0; i < 12; ++i)
        static_cast<void>(app.StepSandbox3D({}, kDt));
    const auto cleared_before_restore = app.sandbox_3d_snapshot();
    Check(cleared_before_restore && !cleared_before_restore->player_in_cover &&
              cleared_before_restore->player_crouch_blend == 0.0F &&
              cleared_before_restore->player_aim_blend == 0.0F,
        "live crouch and aim blends clear to 0 before F7 checkpoint restore");

    Check(app.RestoreSandbox3DCheckpoint().has_value(),
        "F7 RestoreSandbox3DCheckpoint succeeds");
    const auto restored = app.sandbox_3d_snapshot();
    Check(restored && pre_chk && restored->player_in_cover &&
              std::fabs(restored->player_crouch_blend - pre_chk->player_crouch_blend) < 1e-5F &&
              std::fabs(restored->player_aim_blend - pre_chk->player_aim_blend) < 1e-5F &&
              vertex_dist(restored->player_skinned_sample_vertex,
                  pre_chk->player_skinned_sample_vertex) < 1e-4F,
        "F7 checkpoint restore preserves player_crouch_blend, player_aim_blend, and skinned sample vertex");

    Access::ReleaseDiagnosticScene(app);
    Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
        "tactical blending sandbox teardown leaves 0 resident meshes");
}

void TestCookedAnimationClipsBootHotReloadAndFallback(
    const omega::runtime::RuntimeSettings& settings)
{
    // 20. Wave 10 cooked AnimationClip boot, fail-soft skeleton-mismatch fallback,
    //     F5 ReloadCookedSandboxPackage hot-reload of updated clips, and corrupt-file
    //     rollback preserving live cooked clips untouched.
    const auto actor_res = omega::runtime::BuildDiagnosticHumanoidActor();
    Check(actor_res.has_value() && actor_res->model.skeleton.has_value(),
        "diagnostic humanoid actor builds for cooked animation test");
    if (!actor_res || !actor_res->model.skeleton)
        return;
    const omega::asset::SkeletonIR& skeleton = *actor_res->model.skeleton;

    auto base_idle = omega::runtime::BuildDiagnosticIdleClip(skeleton);
    auto base_walk = omega::runtime::BuildDiagnosticWalkClip(skeleton);
    auto base_crouch = omega::runtime::BuildDiagnosticCrouchClip(skeleton);
    Check(base_idle.has_value() && base_walk.has_value() && base_crouch.has_value(),
        "procedural humanoid clips build for cooked override test");
    if (!base_idle || !base_walk || !base_crouch)
        return;

    const auto proc_frame = omega::runtime::EvaluateAnimatedActorMesh(
        *actor_res, *base_idle, 0.0F, true);
    Check(proc_frame.has_value() && proc_frame->positions.size() > 200U,
        "procedural idle reference frame evaluates cleanly");
    if (!proc_frame || proc_frame->positions.size() <= 200U)
        return;
    const float proc_sample_z = proc_frame->positions[200U].z;

    auto shift_pelvis_z = [](omega::runtime::AnimationClip clip,
                             const float delta_z) -> omega::runtime::AnimationClip {
        for (omega::runtime::AnimationJointTrack& track : clip.tracks)
        {
            if (track.joint_index == 0U)
            {
                for (omega::runtime::AnimationKeyframe& key : track.keyframes)
                    key.transform.translation.z += delta_z;
            }
        }
        return clip;
    };

    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path anim_dir =
        std::filesystem::temp_directory_path() /
        ("omega-cooked-anim-sandbox-" + std::to_string(stamp));
    std::error_code dir_error;
    std::filesystem::create_directories(anim_dir, dir_error);
    const std::filesystem::path pkg_path = anim_dir / "tactical_anim.oocook";

    const auto make_floor = []() -> omega::asset::SpatialMeshIR {
        return omega::asset::SpatialMeshIR{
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
        };
    };

    // v1 package: valid 11-joint "idle" (+0.50 Z) + valid 11-joint "crouch" (-0.20 Z)
    //             + mismatched 10-joint "aim" (must fail soft to procedural fallback!).
    const auto v1_idle_cooked = omega::runtime::ConvertRuntimeAnimationClipToCooked(
        shift_pelvis_z(*base_idle, 0.50F), "idle", true,
        omega::runtime::kDiagnosticHumanoidJointCount);
    const auto v1_crouch_cooked = omega::runtime::ConvertRuntimeAnimationClipToCooked(
        shift_pelvis_z(*base_crouch, -0.20F), "crouch", true,
        omega::runtime::kDiagnosticHumanoidJointCount);
    auto v1_bad_aim_cooked = omega::runtime::ConvertRuntimeAnimationClipToCooked(
        *base_idle, "aim", true, omega::runtime::kDiagnosticHumanoidJointCount);
    Check(v1_idle_cooked.has_value() && v1_crouch_cooked.has_value() &&
              v1_bad_aim_cooked.has_value(),
        "v1 cooked animation clips convert cleanly");
    if (v1_idle_cooked && v1_crouch_cooked && v1_bad_aim_cooked)
    {
        v1_bad_aim_cooked->tracks.pop_back();
        v1_bad_aim_cooked->joint_count = omega::runtime::kDiagnosticHumanoidJointCount - 1U;

        omega::asset::CookedAssetPackage pkg_v1{};
        pkg_v1.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "levels/anim_floor",
            .payload = make_floor(),
        });
        pkg_v1.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "anim/idle",
            .payload = *v1_idle_cooked,
        });
        pkg_v1.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "anim/crouch",
            .payload = *v1_crouch_cooked,
        });
        pkg_v1.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "anim/aim_mismatched",
            .payload = *v1_bad_aim_cooked,
        });

        const auto wrote_v1 = omega::asset::WriteCookedPackageAtomic(pkg_path, pkg_v1);
        auto loaded_v1 = omega::runtime::LoadCookedSandboxSceneFromFile(pkg_path);
        auto config = omega::runtime::ParseConfigText("");
        Check(!dir_error && wrote_v1.has_value() && loaded_v1.has_value() && config.has_value(),
            "v1 cooked animation package writes and loads");
        if (wrote_v1 && loaded_v1 && config)
        {
            auto created = Access::CreateSandbox(std::move(*config), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                false, std::nullopt, std::move(*loaded_v1), pkg_path);
            Check(created.has_value(), "3D sandbox boots with cooked animation package v1");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_host0 = Access::HostGpuSnapshot(app);
                const auto snap_v1 = app.sandbox_3d_snapshot();
                Check(snap_v1 && snap_v1->uses_cooked_animation_clips &&
                          snap_v1->cooked_animation_clip_count == 2U &&
                          std::fabs((snap_v1->player_skinned_sample_vertex.z - proc_sample_z) -
                                    0.50F) < 0.02F,
                    "booting with cooked idle/crouch (+ mismatched 10-joint aim) loads 2 overrides, fails soft on mismatch, and drives skinned pose with cooked idle");

                // v2 package: updated "idle" (+1.10 Z), "crouch", and "walk" (3 overrides).
                const auto v2_idle_cooked = omega::runtime::ConvertRuntimeAnimationClipToCooked(
                    shift_pelvis_z(*base_idle, 1.10F), "idle", true,
                    omega::runtime::kDiagnosticHumanoidJointCount);
                const auto v2_walk_cooked = omega::runtime::ConvertRuntimeAnimationClipToCooked(
                    *base_walk, "walk", true,
                    omega::runtime::kDiagnosticHumanoidJointCount);
                Check(v2_idle_cooked.has_value() && v2_walk_cooked.has_value(),
                    "v2 cooked animation clips convert cleanly");
                if (v2_idle_cooked && v2_walk_cooked)
                {
                    omega::asset::CookedAssetPackage pkg_v2{};
                    pkg_v2.chunks.push_back(omega::asset::CookedAssetChunk{
                        .key = "levels/anim_floor",
                        .payload = make_floor(),
                    });
                    pkg_v2.chunks.push_back(omega::asset::CookedAssetChunk{
                        .key = "anim/idle",
                        .payload = *v2_idle_cooked,
                    });
                    pkg_v2.chunks.push_back(omega::asset::CookedAssetChunk{
                        .key = "anim/crouch",
                        .payload = *v1_crouch_cooked,
                    });
                    pkg_v2.chunks.push_back(omega::asset::CookedAssetChunk{
                        .key = "anim/walk",
                        .payload = *v2_walk_cooked,
                    });
                    Check(omega::asset::WriteCookedPackageAtomic(pkg_path, pkg_v2).has_value(),
                        "v2 cooked animation package writes atomically");

                    const auto reloaded_v2 = app.ReloadCookedSandboxPackage();
                    const auto snap_v2 = app.sandbox_3d_snapshot();
                    Check(reloaded_v2.has_value() && *reloaded_v2 == 2U && snap_v2 &&
                              snap_v2->uses_cooked_animation_clips &&
                              snap_v2->cooked_animation_clip_count == 3U &&
                              std::fabs((snap_v2->player_skinned_sample_vertex.z - proc_sample_z) -
                                        1.10F) < 0.02F &&
                              Access::HostMeshSnapshot(app).resident_slots == 5U &&
                              Access::HostGpuSnapshot(app).textures.resident_slots ==
                                  gpu_host0.textures.resident_slots,
                        "F5 ReloadCookedSandboxPackage hot-reloads updated cooked animation clips (count=3, new idle Z=+1.10) with zero GPU leaks");

                    // Corrupt package on disk -> reload fails closed and preserves v2 live clips.
                    auto serialized_v2 = omega::asset::SerializeCookedPackage(pkg_v2);
                    Check(serialized_v2.has_value() && serialized_v2->size() > 64U,
                        "v2 cooked animation package serializes for corruption check");
                    if (serialized_v2 && serialized_v2->size() > 64U)
                    {
                        (*serialized_v2)[serialized_v2->size() - 1U] ^= std::byte{0x01U};
                        Check(WriteFixtureBytes(pkg_path, *serialized_v2),
                            "corrupted animation package writes over reload path");
                        const auto bad_reload = app.ReloadCookedSandboxPackage();
                        const auto step_after_bad = app.StepSandbox3D({}, 1.0F / 60.0F);
                        const auto snap_after_bad = app.sandbox_3d_snapshot();
                        Check(!bad_reload.has_value() && step_after_bad.has_value() &&
                                  snap_after_bad &&
                                  snap_after_bad->cooked_cache_generation == 2U &&
                                  snap_after_bad->uses_cooked_animation_clips &&
                                  snap_after_bad->cooked_animation_clip_count == 3U &&
                                  std::fabs((snap_after_bad->player_skinned_sample_vertex.z -
                                             proc_sample_z) -
                                            1.10F) < 0.02F,
                            "corrupt package reload fails closed and preserves prior v2 cooked animation clips untouched");
                    }
                }

                Access::ReleaseDiagnosticScene(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          Access::HostGpuSnapshot(app).textures.resident_slots + 2U ==
                              gpu_host0.textures.resident_slots,
                    "cooked animation sandbox teardown leaves 0 resident meshes and releases both textures");
            }
        }
    }

    std::error_code rm_error;
    std::filesystem::remove_all(anim_dir, rm_error);
}

void TestLiveTwoInstanceCoopEventsAndMissionConvergence(
    const omega::runtime::RuntimeSettings& settings)
{
    // 21. Wave 11 live 2-instance loopback UDP OOCOOP01 co-op gameplay event
    //     replication (WeaponShot, ThrowableToss, NpcDamaged, ObjectiveCompleted,
    //     CheckpointSynced) and authoritative shared objective convergence across
    //     two live OmegaApp --3d-sandbox instances.
    auto host_cfg = omega::runtime::ParseConfigText("");
    auto client_cfg = omega::runtime::ParseConfigText("");
    Check(host_cfg.has_value() && client_cfg.has_value(),
        "2-instance co-op sandbox configs parse");
    if (!host_cfg || !client_cfg)
        return;

    auto created_host = Access::CreateSandbox(std::move(*host_cfg), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::nullopt, std::nullopt, nullptr,
        std::uint16_t{0U}, std::nullopt, std::nullopt, std::string{"HostLead"});
    Check(created_host.has_value(), "2-instance co-op host OmegaApp creates cleanly");
    if (!created_host)
        return;

    auto host_app = std::move(*created_host);
    const auto host_snap0 = host_app.sandbox_3d_snapshot();
    Check(host_snap0 && host_snap0->mp_session_active && host_snap0->mp_is_host &&
              host_snap0->mp_bound_port != 0U,
        "2-instance co-op host binds an ephemeral loopback UDP port");
    if (!host_snap0 || host_snap0->mp_bound_port == 0U)
        return;

    const omega::runtime::LaunchMpJoinTarget join_target{
        .ipv4_octets = {127U, 0U, 0U, 1U},
        .port = host_snap0->mp_bound_port,
    };
    auto created_client = Access::CreateSandbox(std::move(*client_cfg), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::nullopt, std::nullopt, nullptr,
        std::nullopt, join_target, std::nullopt, std::string{"ClientAlly"});
    Check(created_client.has_value(),
        "2-instance co-op client OmegaApp creates cleanly pointing at host port");
    if (!created_client)
        return;

    auto client_app = std::move(*created_client);
    const auto host_gpu0 = Access::HostGpuSnapshot(host_app);
    const auto client_gpu0 = Access::HostGpuSnapshot(client_app);

    constexpr float kDt = 1.0F / 60.0F;
    auto pump_pair = [&](const omega::app::Sandbox3DInput& host_in,
                         const omega::app::Sandbox3DInput& client_in) {
        static_cast<void>(host_app.StepSandbox3D(host_in, kDt));
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        static_cast<void>(client_app.StepSandbox3D(client_in, kDt));
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    };

    // 1. Handshake until both live OmegaApp instances are InMatch with remote poses.
    bool both_in_match = false;
    for (int step = 0; step < 40; ++step)
    {
        pump_pair({}, {});
        const auto hs = host_app.sandbox_3d_snapshot();
        const auto cs = client_app.sandbox_3d_snapshot();
        if (hs && cs && hs->mp_remote_peers_with_pose == 1U &&
            cs->mp_remote_peers_with_pose == 1U)
        {
            both_in_match = true;
            break;
        }
    }
    Check(both_in_match,
        "host and client OmegaApp --3d-sandbox instances reach InMatch with remote poses");

    if (both_in_match)
    {
        // 2. Host walks into Trigger 0 (completes ReachZone objective 1 -> ObjectiveCompleted).
        for (int step = 0; step < 30; ++step)
        {
            pump_pair({.move_forward = 1.0F}, {});
            const auto hs = host_app.sandbox_3d_snapshot();
            if (hs && hs->mission_graph_completed_required >= 1U)
                break;
        }

        // 3. Host fires weapon at NPC 0 until neutralized (WeaponShot + NpcDamaged +
        //    EliminateGroup ObjectiveCompleted) and tosses a 'G' throwable (ThrowableToss).
        bool throw_sent = false;
        for (int step = 0; step < 45; ++step)
        {
            omega::app::Sandbox3DInput host_in{};
            host_in.fire_held = true;
            if (!throw_sent && step == 2)
            {
                host_in.throw_pressed = true;
                throw_sent = true;
            }
            pump_pair(host_in, {});
            const auto hs = host_app.sandbox_3d_snapshot();
            if (hs && hs->alive_npc_count == 0U && throw_sent)
                break;
        }

        // 4. Host captures checkpoint (CheckpointSynced), then pump both peers to flush UDP.
        Check(host_app.CaptureSandbox3DCheckpoint().has_value(),
            "host CaptureSandbox3DCheckpoint succeeds during live co-op match");
        for (int step = 0; step < 12; ++step)
            pump_pair({}, {});

        const auto host_after = host_app.sandbox_3d_snapshot();
        const auto client_after = client_app.sandbox_3d_snapshot();
        Check(host_after && client_after &&
                  host_after->mp_coop_events_sent >= 4U &&
                  client_after->mp_coop_events_received >= 4U &&
                  client_after->mp_remote_projectiles_spawned >= 1U &&
                  client_after->mp_remote_npc_hits_applied >= 1U &&
                  client_after->alive_npc_count == 0U &&
                  host_after->mp_shared_objective_mask != 0U &&
                  (host_after->mp_shared_objective_mask & 0x3U) == 0x3U &&
                  client_after->mp_shared_objective_mask ==
                      host_after->mp_shared_objective_mask &&
                  client_after->mp_coop_objective_syncs >= 2U &&
                  client_after->mission_outcome ==
                      omega::gameplay::MissionOutcome::Succeeded,
            "live 2-instance UDP co-op replicates WeaponShot, ThrowableToss, NpcDamaged/kill, ObjectiveCompleted, and converges both peers to shared mission completion");

        // 5. Bidirectional check: client fires + throws back to host, and verify no echo loop.
        pump_pair({}, {.fire_held = true, .throw_pressed = true});
        for (int step = 0; step < 10; ++step)
            pump_pair({}, {});
        const auto host_bidi = host_app.sandbox_3d_snapshot();
        const auto client_bidi = client_app.sandbox_3d_snapshot();
        Check(host_bidi && client_bidi &&
                  client_bidi->mp_coop_events_sent >= 2U &&
                  host_bidi->mp_coop_events_received >= 2U &&
                  host_bidi->mp_remote_projectiles_spawned >= 1U,
            "bidirectional co-op replication delivers client WeaponShot and ThrowableToss back to host");

        // 6. Idle steps must produce zero objective echo loops.
        const std::uint64_t host_sent_steady = host_bidi ? host_bidi->mp_coop_events_sent : 0U;
        const std::uint64_t client_sent_steady =
            client_bidi ? client_bidi->mp_coop_events_sent : 0U;
        for (int step = 0; step < 6; ++step)
            pump_pair({}, {});
        const auto host_steady = host_app.sandbox_3d_snapshot();
        const auto client_steady = client_app.sandbox_3d_snapshot();
        Check(host_steady && client_steady &&
                  host_steady->mp_coop_events_sent == host_sent_steady &&
                  client_steady->mp_coop_events_sent == client_sent_steady,
            "converged shared objectives produce zero co-op event echo loops");
    }

    Access::ReleaseDiagnosticScene(client_app);
    Access::ReleaseDiagnosticScene(host_app);
    Check(Access::HostMeshSnapshot(client_app).resident_slots == 0U &&
              Access::HostGpuSnapshot(client_app).textures.resident_slots + 2U ==
                  client_gpu0.textures.resident_slots &&
              Access::HostMeshSnapshot(host_app).resident_slots == 0U &&
              Access::HostGpuSnapshot(host_app).textures.resident_slots + 2U ==
                  host_gpu0.textures.resident_slots,
        "2-instance co-op sandbox teardown releases all GPU meshes and textures cleanly");

    // Release SDL GPU/audio/input clients on both peers before either SdlPlatformService calls SDL_Quit().
    Access::ReleaseSdlServicesBeforePeerQuit(client_app);
    Access::ReleaseSdlServicesBeforePeerQuit(host_app);
}

void TestLiveF3TelemetryHudOverlay(
    const omega::runtime::RuntimeSettings& settings)
{
    // 22. Wave 11 live M8 FrameTimeTracker and F3 HUD telemetry overlay in --3d-sandbox.
    {
        auto config = omega::runtime::ParseConfigText("");
        Check(config.has_value(), "telemetry HUD sandbox config parses");
        if (!config)
            return;

        auto created = Access::CreateSandbox(std::move(*config), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
        Check(created.has_value(), "telemetry HUD 3D sandbox creates cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        const auto snap0 = app.sandbox_3d_snapshot();
        Check(!app.telemetry_hud_enabled() &&
                  app.frame_time_snapshot().total_frames_recorded == 0U &&
                  snap0 && !snap0->telemetry_hud_enabled &&
                  snap0->hud_text.find("AMMO ") == 0U &&
                  snap0->hud_text.find("FT ") == std::string::npos,
            "telemetry HUD starts disabled with zero frames recorded and clean default HUD line");

        // Run 3 live DiagnosticPlay frames to populate FrameTimeTracker.
        auto run3 = app.Run(3, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
        const auto ft3 = app.frame_time_snapshot();
        Check(run3.has_value() && run3->rendered_frames == 3 &&
                  ft3.total_frames_recorded >= 3U && ft3.sample_count >= 3U &&
                  ft3.avg_ms > 0.0 && ft3.fps_avg > 0.0,
            "running 3 live sandbox frames records >= 3 samples in FrameTimeTracker");

        // Toggle telemetry HUD ON programmatically -> compact F3 line fits <= 448px.
        Check(app.ToggleTelemetryHud() && app.telemetry_hud_enabled(),
            "ToggleTelemetryHud enables telemetry overlay");
        const auto snap_on = app.sandbox_3d_snapshot();
        Check(snap_on && snap_on->telemetry_hud_enabled &&
                  snap_on->telemetry_hud_summary.find("FT ") != std::string::npos &&
                  snap_on->telemetry_hud_summary.find("AVG ") != std::string::npos &&
                  snap_on->telemetry_hud_summary.find("P99 ") != std::string::npos &&
                  snap_on->telemetry_hud_summary.find("FPS") != std::string::npos &&
                  snap_on->hud_text.find("F3 ") == 0U &&
                  snap_on->hud_text.find("FT ") != std::string::npos &&
                  snap_on->hud_text.find("AVG ") != std::string::npos &&
                  snap_on->hud_text.find("P99 ") != std::string::npos &&
                  snap_on->hud_text.find("FPS") != std::string::npos &&
                  snap_on->hud_text.find(snap_on->telemetry_hud_summary) != std::string::npos &&
                  MeasureHudTextWidthPx(snap_on->hud_text) <= 448U,
            "enabled telemetry HUD exposes compact F3 FT/AVG/P99/FPS line strictly <= 448px");

        // Interactive F3 key toggles telemetry HUD OFF and back ON in DiagnosticPlay.
        Check(PushKey(SDL_SCANCODE_F3, true), "F3 telemetry off keydown enqueues");
        auto f3_off_run = app.Run(1);
        Check(PushKey(SDL_SCANCODE_F3, false), "F3 telemetry off keyup enqueues");
        const auto snap_f3_off = app.sandbox_3d_snapshot();
        Check(f3_off_run.has_value() && !app.telemetry_hud_enabled() &&
                  snap_f3_off && !snap_f3_off->telemetry_hud_enabled &&
                  snap_f3_off->hud_text.find("AMMO ") == 0U &&
                  snap_f3_off->hud_text.find("FT ") == std::string::npos,
            "interactive F3 toggles telemetry HUD off cleanly and restores default HUD line");

        Check(PushKey(SDL_SCANCODE_F3, true), "F3 telemetry on keydown enqueues");
        auto f3_on_run = app.Run(1);
        Check(PushKey(SDL_SCANCODE_F3, false), "F3 telemetry on keyup enqueues");
        const auto snap_f3_on = app.sandbox_3d_snapshot();
        Check(f3_on_run.has_value() && app.telemetry_hud_enabled() &&
                  snap_f3_on && snap_f3_on->telemetry_hud_enabled &&
                  snap_f3_on->hud_text.find("F3 ") == 0U &&
                  snap_f3_on->hud_text.find("FT ") != std::string::npos &&
                  snap_f3_on->hud_text.find("AVG ") != std::string::npos &&
                  snap_f3_on->hud_text.find("P99 ") != std::string::npos &&
                  snap_f3_on->hud_text.find("FPS") != std::string::npos &&
                  MeasureHudTextWidthPx(snap_f3_on->hud_text) <= 448U &&
                  app.frame_time_snapshot().total_frames_recorded >= 5U,
            "interactive F3 toggles telemetry HUD back on strictly <= 448px with updated frame count");

        Access::ReleaseDiagnosticScene(app);
        Check(Access::HostMeshSnapshot(app).resident_slots == 0U,
            "telemetry HUD sandbox teardown leaves 0 resident meshes");
    }

    // Verify worst-case simultaneous HUD badges (CVR + CHK + MP host) with F3 enabled
    // remain completely untruncated inside the 448px HUD strip.
    {
        const auto scene_path = LocateResearchFacilityScene();
        Check(scene_path.has_value(),
            "full-badge telemetry HUD locates research_facility.ooscene");
        if (!scene_path)
            return;

        std::ifstream in(*scene_path, std::ios::binary);
        const std::string scene_text(
            (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto parsed = omega::asset::ParseProjectSceneSource(scene_text);
        Check(parsed.has_value(),
            "full-badge telemetry HUD parses research_facility.ooscene");
        if (!parsed)
            return;
        auto compiled = omega::asset::CompileProjectSceneToCookedPackage(*parsed);
        Check(compiled.has_value(),
            "full-badge telemetry HUD compiles research_facility package");
        if (!compiled)
            return;
        auto cooked_scene = omega::runtime::LoadCookedSandboxSceneFromPackage(*compiled);
        Check(cooked_scene.has_value(),
            "full-badge telemetry HUD loads CookedSandboxScene");
        if (!cooked_scene)
            return;
        auto full_cfg = omega::runtime::ParseConfigText("");
        Check(full_cfg.has_value(), "full-badge telemetry HUD config parses");
        if (!full_cfg)
            return;

        auto created_full = Access::CreateSandbox(std::move(*full_cfg), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            false, std::nullopt, std::move(*cooked_scene), std::nullopt, nullptr,
            std::uint16_t{0U}, std::nullopt, std::nullopt, std::string{"HudHost"});
        Check(created_full.has_value(),
            "full-badge telemetry HUD sandbox creates cleanly");
        if (!created_full)
            return;

        auto full_app = std::move(*created_full);
        auto full_run = full_app.Run(3, -1,
            omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
        constexpr float kDt = 1.0F / 60.0F;
        for (int i = 0; i < 12; ++i)
            static_cast<void>(full_app.StepSandbox3D({.move_forward = 1.0F}, kDt));
        static_cast<void>(
            full_app.StepSandbox3D({.toggle_cover_pressed = true}, kDt));
        const auto chk = full_app.CaptureSandbox3DCheckpoint();
        Check(full_run.has_value() && chk.has_value() &&
                  full_app.ToggleTelemetryHud(),
            "full-badge sandbox activates cover, checkpoint, MP host, and F3 telemetry HUD");

        const auto snap_full = full_app.sandbox_3d_snapshot();
        Check(snap_full && snap_full->telemetry_hud_enabled &&
                  snap_full->player_in_cover && snap_full->checkpoint_saved &&
                  snap_full->mp_session_active &&
                  snap_full->hud_text.find("F3 ") == 0U &&
                  snap_full->hud_text.find("FT ") != std::string::npos &&
                  snap_full->hud_text.find("AVG ") != std::string::npos &&
                  snap_full->hud_text.find("P99 ") != std::string::npos &&
                  snap_full->hud_text.find("FPS") != std::string::npos &&
                  snap_full->hud_text.find("CVR") != std::string::npos &&
                  snap_full->hud_text.find("CHK") != std::string::npos &&
                  snap_full->hud_text.find("MP H:0") != std::string::npos &&
                  MeasureHudTextWidthPx(snap_full->hud_text) <= 448U,
            "full-badge F3 telemetry HUD (CVR + CHK + MP H:0) displays FT/AVG/P99/FPS strictly <= 448px");

        Access::ReleaseDiagnosticScene(full_app);
        Check(Access::HostMeshSnapshot(full_app).resident_slots == 0U,
            "full-badge telemetry HUD teardown leaves 0 resident meshes");
    }
}

void TestRemoteThrowableDetonationDoesNotEcho(
    const omega::runtime::RuntimeSettings& settings)
{
    // 24. Wave 11 regression: a remote ThrowableToss visual proxy detonating while
    //     the mission is InProgress must play its audio cue without mutating local
    //     bounce/detonation/stealth counters, completing the optional bonus, or
    //     echoing ObjectiveCompleted back over UDP.
    auto host_cfg = omega::runtime::ParseConfigText("");
    auto client_cfg = omega::runtime::ParseConfigText("");
    Check(host_cfg.has_value() && client_cfg.has_value(),
        "remote-throwable regression sandbox configs parse");
    if (!host_cfg || !client_cfg)
        return;

    auto created_host = Access::CreateSandbox(std::move(*host_cfg), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::nullopt, std::nullopt, nullptr,
        std::uint16_t{0U}, std::nullopt, std::nullopt, std::string{"HostThrower"});
    Check(created_host.has_value(), "remote-throwable host OmegaApp creates cleanly");
    if (!created_host)
        return;

    auto host_app = std::move(*created_host);
    const auto host_snap0 = host_app.sandbox_3d_snapshot();
    Check(host_snap0 && host_snap0->mp_session_active && host_snap0->mp_is_host &&
              host_snap0->mp_bound_port != 0U,
        "remote-throwable host binds an ephemeral loopback UDP port");
    if (!host_snap0 || host_snap0->mp_bound_port == 0U)
        return;

    const omega::runtime::LaunchMpJoinTarget join_target{
        .ipv4_octets = {127U, 0U, 0U, 1U},
        .port = host_snap0->mp_bound_port,
    };
    auto created_client = Access::CreateSandbox(std::move(*client_cfg), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::nullopt, std::nullopt, nullptr,
        std::nullopt, join_target, std::nullopt, std::string{"ClientReceiver"});
    Check(created_client.has_value(), "remote-throwable client OmegaApp creates cleanly");
    if (!created_client)
        return;

    auto client_app = std::move(*created_client);
    constexpr float kDt = 1.0F / 60.0F;
    auto pump_pair = [&](const omega::app::Sandbox3DInput& host_in,
                         const omega::app::Sandbox3DInput& client_in) {
        static_cast<void>(host_app.StepSandbox3D(host_in, kDt));
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        static_cast<void>(client_app.StepSandbox3D(client_in, kDt));
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    };

    bool both_in_match = false;
    for (int step = 0; step < 40; ++step)
    {
        pump_pair({}, {});
        const auto hs = host_app.sandbox_3d_snapshot();
        const auto cs = client_app.sandbox_3d_snapshot();
        if (hs && cs && hs->mp_remote_peers_with_pose == 1U &&
            cs->mp_remote_peers_with_pose == 1U)
        {
            both_in_match = true;
            break;
        }
    }
    Check(both_in_match, "remote-throwable host and client reach InMatch");

    if (both_in_match)
    {
        // Host tosses one throwable; pump just until client spawns the visual proxy
        // (well before the 1.25s = 75-frame fuse expires on the host).
        pump_pair({.throw_pressed = true}, {});
        bool remote_spawned = false;
        for (int step = 0; step < 20; ++step)
        {
            const auto cs = client_app.sandbox_3d_snapshot();
            if (cs && cs->mp_remote_projectiles_spawned >= 1U)
            {
                remote_spawned = true;
                break;
            }
            pump_pair({}, {});
        }
        Check(remote_spawned,
            "receiving peer spawns remote ThrowableToss visual proxy");

        if (remote_spawned)
        {
            const auto client_before = client_app.sandbox_3d_snapshot();
            const std::uint32_t audio_voices_before =
                client_before ? client_before->audio_voices_triggered : 0U;

            // Step ONLY the receiving peer for 90 frames (1.5s > 1.25s fuse,
            // < 5.0s heartbeat timeout) so the remote visual proxy bounces and
            // detonates locally while the mission remains InProgress and the host
            // has not published any ObjectiveCompleted event.
            for (int step = 0; step < 90; ++step)
            {
                static_cast<void>(client_app.StepSandbox3D({}, kDt));
            }

            const auto client_after = client_app.sandbox_3d_snapshot();
            Check(client_after &&
                      client_after->mission_outcome ==
                          omega::gameplay::MissionOutcome::InProgress &&
                      client_after->mp_remote_projectiles_spawned >= 1U &&
                      client_after->active_projectile_count == 0U &&
                      client_after->projectile_bounces == 0U &&
                      client_after->projectile_detonations == 0U &&
                      client_after->stealth_noise_alerts_triggered == 0U &&
                      client_after->mp_coop_events_sent == 0U &&
                      !client_after->mission_graph_bonus_completed &&
                      client_after->audio_voices_triggered > audio_voices_before,
                "remote ThrowableToss visual proxy detonates with audio cue but zero local bounce/detonation/stealth/bonus mutations or ObjectiveCompleted echo");
        }
    }

    Access::ReleaseDiagnosticScene(client_app);
    Access::ReleaseDiagnosticScene(host_app);
    Check(Access::HostMeshSnapshot(client_app).resident_slots == 0U &&
              Access::HostMeshSnapshot(host_app).resident_slots == 0U,
        "remote-throwable regression teardown releases all GPU meshes cleanly");

    // Release SDL GPU/audio/input clients on both peers before either SdlPlatformService calls SDL_Quit().
    Access::ReleaseSdlServicesBeforePeerQuit(client_app);
    Access::ReleaseSdlServicesBeforePeerQuit(host_app);
}

void TestLiveBriefingRoomAndInteractiveControlsEditor(
    const omega::runtime::RuntimeSettings& settings)
{
    // 23. Wave 11 live BriefingRoomSession (synced from CampaignProgressStore)
    //     and InteractiveControlsEditor (live conflict-free cycling + atomic
    //     input_bindings.cfg save and reload into a second OmegaApp instance).
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-briefing-controls-" + std::to_string(stamp));
    const std::filesystem::path save_dir = work_dir / "save";
    const std::filesystem::path bindings_cfg = work_dir / "input_bindings.cfg";
    std::error_code dir_ec;
    std::filesystem::create_directories(save_dir, dir_ec);
    Check(!dir_ec, "briefing/controls test temp directory creates cleanly");

    omega::runtime::InputBindingProfile saved_profile{};
    bool profile_saved_ok = false;

    {
        omega::persistence::SaveDatabaseLimits wide_limits{};
        wide_limits.max_key_bytes =
            omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
        auto bootstrapped =
            omega::app::NativePersistence::Bootstrap(save_dir, wide_limits);
        auto config = omega::runtime::ParseConfigText("");
        Check(bootstrapped.has_value() && config.has_value(),
            "wide-key NativePersistence bootstraps for briefing/controls test");
        if (bootstrapped && config)
        {
            auto created = Access::CreateSandbox(std::move(*config), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                false, std::nullopt, std::nullopt, std::nullopt,
                std::make_unique<omega::app::NativePersistence>(
                    std::move(*bootstrapped)));
            Check(created.has_value(),
                "3D sandbox creates for briefing/controls test");
            if (created)
            {
                auto app = std::move(*created);
                Check(app.briefing_room_session().scenes().size() == 3U &&
                          app.briefing_room_session().selected_index() == 0U &&
                          app.briefing_room_session().CanDeploySelectedScene(),
                    "BriefingRoomSession initializes with 3 SDK-6 scenes and slot 0 unlocked");

                app.SelectNextBriefingScene();
                Check(app.briefing_room_session().selected_index() == 1U &&
                          !app.briefing_room_session().CanDeploySelectedScene(),
                    "SelectNextBriefingScene selects slot 1 (dockyard_infiltration), locked prior to slot 0 completion");

                app.SelectPreviousBriefingScene();
                Check(app.briefing_room_session().selected_index() == 0U,
                    "SelectPreviousBriefingScene returns cleanly to slot 0");

                // Establish confirmed profile + character and complete sandbox mission
                // to verify BriefingRoomSession auto-refreshes from CampaignProgressStore.
                const auto mk_p = Access::ApplyCommand(app, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstProfile});
                const auto sel_p = Access::ApplyCommand(app, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveProfile,
                    .profile_slot = omega::app::FrontEndProfileSlot::First});
                const auto mk_c = Access::ApplyCommand(app, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::CreateFirstCharacter});
                const auto sel_c = Access::ApplyCommand(app, omega::app::FrontEndCommand{
                    .type = omega::app::FrontEndCommandType::SetActiveCharacter,
                    .character_slot = omega::app::FrontEndCharacterSlot::First});
                Check(mk_p.has_value() && sel_p.has_value() &&
                          mk_c.has_value() && sel_c.has_value(),
                    "profile and character confirm for briefing room persistence refresh");

                constexpr float kDt = 1.0F / 60.0F;
                for (int i = 0; i < 30; ++i)
                    static_cast<void>(app.StepSandbox3D({.move_forward = 1.0F}, kDt));
                for (int i = 0; i < 45; ++i)
                    static_cast<void>(app.StepSandbox3D({.fire_held = true}, kDt));

                Check(app.briefing_room_session().summary().completed_missions == 1U &&
                          app.briefing_room_session().IsSceneUnlocked(1U),
                    "persisting completed sandbox mission refreshes BriefingRoomSession and unlocks scene 1");

                // Exercise InteractiveControlsEditor live cycling & atomic save.
                const omega::runtime::InputBindingProfile initial_profile =
                    app.active_input_binding_profile();
                app.SelectNextControlsAction();
                Check(app.controls_editor().selected_action_index() == 1U,
                    "SelectNextControlsAction advances selection");
                app.SelectPreviousControlsAction();
                Check(app.controls_editor().selected_action_index() == 0U,
                    "SelectPreviousControlsAction moves selection back");

                const auto cycled = app.CycleActiveControlsBinding();
                const omega::runtime::InputBindingProfile cycled_profile =
                    app.active_input_binding_profile();
                const auto snap_after_cycle = app.sandbox_3d_snapshot();
                Check(cycled.has_value() &&
                          cycled_profile != initial_profile &&
                          cycled_profile == app.controls_editor().profile() &&
                          omega::runtime::DetectConflicts(cycled_profile).empty() &&
                          snap_after_cycle && snap_after_cycle->input_profile_conflict_free,
                    "CycleActiveControlsBinding updates SdlInputService and sandbox conflict-free");

                const auto saved = app.SaveActiveControlsProfile(bindings_cfg);
                Check(saved.has_value() && !app.controls_editor().dirty(),
                    "SaveActiveControlsProfile writes input_bindings.cfg atomically");
                if (saved)
                {
                    saved_profile = cycled_profile;
                    profile_saved_ok = true;
                }

                // Error path must not echo raw host paths.
                const auto bad_save =
                    app.SaveActiveControlsProfile(std::filesystem::path{});
                Check(!bad_save.has_value() &&
                          bad_save.error().find(work_dir.string()) == std::string::npos,
                    "SaveActiveControlsProfile fails closed on empty path without leaking host paths");

                Access::ReleaseDiagnosticScene(app);
            }
        }
    }

    // Boot a second OmegaApp instance pointing at the saved input_bindings.cfg and
    // verify the saved profile reloads cleanly into SdlInputService and ControlsEditor.
    if (profile_saved_ok)
    {
        auto config2 = omega::runtime::ParseConfigText("");
        Check(config2.has_value(), "reload-check sandbox config parses");
        if (config2)
        {
            auto created2 = Access::CreateSandbox(std::move(*config2), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                false, std::nullopt, std::nullopt, std::nullopt, nullptr,
                std::nullopt, std::nullopt, bindings_cfg);
            Check(created2.has_value(),
                "second OmegaApp boots with saved input_bindings.cfg");
            if (created2)
            {
                auto app2 = std::move(*created2);
                Check(app2.input_profile_loaded_from_file() &&
                          app2.active_input_binding_profile() == saved_profile &&
                          app2.controls_editor().profile() == saved_profile,
                    "saved input_bindings.cfg reloads identically into second OmegaApp instance");
                Access::ReleaseDiagnosticScene(app2);
            }
        }
    }

    std::error_code rm_ec;
    std::filesystem::remove_all(work_dir, rm_ec);
}

void TestPcControlsModal(const omega::runtime::RuntimeSettings& settings)
{
    using Action = omega::runtime::LogicalInputAction;
    using Binding = omega::runtime::NeutralControlBinding;
    using Key = omega::runtime::NeutralKeyCode;
    using Mouse = omega::runtime::NeutralMouseButton;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto work_dir = std::filesystem::temp_directory_path() /
        ("omega-pc-controls-" + std::to_string(stamp));
    const auto path = work_dir / "input_bindings.cfg";
    std::error_code ec;
    std::filesystem::create_directories(work_dir, ec);
    Check(!ec, "PC controls isolated directory creates");
    const auto defaults = omega::runtime::DefaultInputBindingProfile();
    auto persisted = defaults;
    bool saved_ok = false;
    {
        auto cfg = omega::runtime::ParseConfigText("");
        Check(cfg.has_value(), "PC controls settings parse");
        if (!cfg)
            return;
        auto created = Access::CreateSandbox(std::move(*cfg), settings, {}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            false, std::nullopt, std::nullopt, std::nullopt, nullptr,
            std::nullopt, std::nullopt, path);
        Check(created.has_value(), "PC controls sandbox creates with explicit profile path");
        if (!created)
            return;
        auto& app = *created;
        const auto menu_textures = Access::HostGpuSnapshot(app).textures.resident_slots;
        Check(PushKey(SDL_SCANCODE_F2, true), "menu F2 press enqueues");
        Check(app.Run(1).has_value(), "menu ignores controls shortcut");
        Check(PushKey(SDL_SCANCODE_F2, false), "menu F2 release enqueues");
        Check(app.Run(1).has_value() &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == menu_textures,
            "F2 in the menu cannot allocate the DiagnosticPlay controls modal");
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "PC controls fixture enters DiagnosticPlay");
        const auto baseline = Access::HostGpuSnapshot(app).textures;
        const auto mesh_slots = Access::HostMeshSnapshot(app).resident_slots;
        const auto step = [&]() {
            Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
            Check(app.Run(1).has_value(), "PC controls event frame runs");
        };
        const auto tap = [&](const SDL_Scancode key) {
            Check(PushKey(key, true), "PC controls keydown enqueues");
            step();
            Check(PushKey(key, false), "PC controls keyup enqueues");
            step();
        };
        const auto modal = [&]() {
            return Access::ActiveMeshDrawList(app).empty() &&
                   Access::ActiveOverlayDrawList(app).commands().size() == 1U;
        };
        tap(SDL_SCANCODE_F2);
        const auto opened = Access::HostGpuSnapshot(app).textures;
        Check(modal() && opened.resident_slots == baseline.resident_slots + 1U &&
                  opened.resident_logical_bytes == baseline.resident_logical_bytes +
                      640ULL * 448ULL * 4ULL &&
                  Access::HostMeshSnapshot(app).resident_slots == mesh_slots,
            "F2 opens one full-screen controls texture without scene draws or mesh churn");
        const auto before = app.sandbox_3d_snapshot();
        tap(SDL_SCANCODE_W);
        tap(SDL_SCANCODE_F8);
        tap(SDL_SCANCODE_F9);
        const auto paused = app.sandbox_3d_snapshot();
        Check(before && paused && before->player_state == paused->player_state &&
                  before->player_anim_time == paused->player_anim_time &&
                  before->npc_shots_fired == paused->npc_shots_fired &&
                  before->active_level_code == paused->active_level_code,
            "modal movement and F8/F9 leave gameplay simulation and level unchanged");

        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_S); // MoveBack owns S, so MoveForward cannot take it.
        tap(SDL_SCANCODE_F8);
        Check(modal() && app.active_input_binding_profile() == defaults &&
                  omega::runtime::DetectConflicts(app.active_input_binding_profile()).empty(),
            "capturing a conflicting key preserves the live conflict-free profile");
        for (int i = 0; i < 7; ++i)
            tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_UP);
        tap(SDL_SCANCODE_DOWN); // Navigate both ways, ending at Jump.
        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_Z);
        Check(app.active_input_binding_profile() == defaults,
            "a fresh captured keyboard key edits only the draft");
        tap(SDL_SCANCODE_DOWN); // Sprint.
        tap(SDL_SCANCODE_RETURN);
        SDL_Event mouse{};
        mouse.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        mouse.button.button = SDL_BUTTON_MIDDLE;
        mouse.button.down = true;
        Check(SDL_PushEvent(&mouse), "controls mouse button down enqueues");
        step();
        mouse.type = SDL_EVENT_MOUSE_BUTTON_UP;
        mouse.button.down = false;
        Check(SDL_PushEvent(&mouse), "controls mouse button release enqueues");
        step();
        Check(app.active_input_binding_profile() == defaults,
            "captured mouse button remains in the draft until F8");
        tap(SDL_SCANCODE_F8);
        persisted = app.active_input_binding_profile();
        const auto loaded = omega::runtime::LoadInputBindingProfileFromFile(path);
        saved_ok = loaded && *loaded == persisted &&
            persisted.actions[static_cast<std::size_t>(Action::Jump)].primary == Binding::Key(Key::Z) &&
            persisted.actions[static_cast<std::size_t>(Action::Sprint)].primary == Binding::Mouse(Mouse::Middle);
        Check(saved_ok && modal() && persisted == app.controls_editor().profile(),
            "F8 saves and applies keyboard and mouse bindings while keeping the modal open");

        tap(SDL_SCANCODE_F9);
        Check(app.active_input_binding_profile() == persisted,
            "F9 resets only the draft");
        tap(SDL_SCANCODE_ESCAPE);
        Check(!modal() && !Access::ActiveMeshDrawList(app).empty() &&
                  app.active_input_binding_profile() == persisted &&
                  Access::HostGpuSnapshot(app).textures.resident_slots == baseline.resident_slots &&
                  Access::HostGpuSnapshot(app).textures.resident_logical_bytes == baseline.resident_logical_bytes,
            "Escape discards draft reset and releases the controls texture");

        tap(SDL_SCANCODE_F2);
        for (int i = 0; i < 7; ++i)
            tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_DELETE);
        tap(SDL_SCANCODE_ESCAPE);
        Check(app.active_input_binding_profile() == persisted,
            "closing after Delete discards the cleared draft binding");
        tap(SDL_SCANCODE_F2);
        for (int i = 0; i < 7; ++i)
            tap(SDL_SCANCODE_DOWN);
        tap(SDL_SCANCODE_DELETE);
        tap(SDL_SCANCODE_F8);
        Check(!app.active_input_binding_profile().actions[
                  static_cast<std::size_t>(Action::Jump)].primary.IsBound(),
            "Delete followed by F8 actually clears the selected primary binding");
        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_Z);
        tap(SDL_SCANCODE_F8);
        Check(app.active_input_binding_profile() == persisted,
            "a cleared binding can be recaptured and saved");
        tap(SDL_SCANCODE_ESCAPE);
        tap(SDL_SCANCODE_F2);
        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_ESCAPE);
        Check(modal(), "Escape while listening cancels capture without closing");
        tap(SDL_SCANCODE_RETURN);
        tap(SDL_SCANCODE_F2);
        Check(modal(), "F2 while listening cancels capture without closing");
        tap(SDL_SCANCODE_F2);
        Check(!modal() && app.active_input_binding_profile() == persisted,
            "F2 browsing closes without changing saved bindings");
        // A directory at the explicit output path makes the writer reject the
        // destination. Preserve the owned saved file beside it for the reload
        // case, and restore it before this app's lifetime ends.
        const auto backup = work_dir / "saved_bindings.cfg";
        std::filesystem::rename(path, backup, ec);
        Check(!ec, "save-failure fixture preserves the saved profile");
        if (!ec)
        {
            const bool directory_created = std::filesystem::create_directory(path, ec);
            Check(directory_created && !ec, "save-failure fixture creates directory destination");
            if (directory_created && !ec)
            {
                tap(SDL_SCANCODE_F2);
                tap(SDL_SCANCODE_RETURN);
                tap(SDL_SCANCODE_B); // Free key for the first action, MoveForward.
                tap(SDL_SCANCODE_F8);
                Check(modal() && app.active_input_binding_profile() == persisted &&
                          app.controls_editor().profile() == persisted &&
                          std::filesystem::is_directory(path),
                    "failed F8 save retains the live profile, draft modal and destination");
                tap(SDL_SCANCODE_ESCAPE);
                Check(!modal() && app.active_input_binding_profile() == persisted &&
                          Access::HostGpuSnapshot(app).textures.resident_slots == baseline.resident_slots,
                    "Escape safely discards the draft after a failed save");
                std::filesystem::remove(path, ec);
                Check(!ec, "save-failure directory removes cleanly");
            }
            std::filesystem::rename(backup, path, ec);
            Check(!ec, "saved profile restores for the next app lifetime");
        }
        Access::ReleaseDiagnosticScene(app);
        Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                  Access::HostGpuSnapshot(app).textures.resident_slots + 2U == baseline.resident_slots,
            "controls modal and sandbox teardown leave no extra GPU resources");
    }
    if (saved_ok)
    {
        auto cfg = omega::runtime::ParseConfigText("");
        Check(cfg.has_value(), "persisted PC controls settings parse");
        if (cfg)
        {
            auto reloaded = Access::CreateSandbox(std::move(*cfg), settings, {}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                false, std::nullopt, std::nullopt, std::nullopt, nullptr,
                std::nullopt, std::nullopt, path);
            Check(reloaded && reloaded->input_profile_loaded_from_file() &&
                      reloaded->active_input_binding_profile() == persisted,
                "a fresh app lifetime reloads exactly the saved PC controls");
            if (reloaded)
            {
                Check(reloaded->Run(1, -1,
                          omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
                    "reloaded bindings enter DiagnosticPlay");
                Check(PushKey(SDL_SCANCODE_SPACE, true), "old Jump key enqueues");
                Access::SetNextRunElapsedOverride(*reloaded, std::chrono::milliseconds(17));
                Check(reloaded->Run(1).has_value(), "old Jump key frame runs");
                const auto no_jump = reloaded->sandbox_3d_snapshot();
                Check(no_jump && no_jump->player_state.grounded &&
                          no_jump->player_state.velocity.z <= 0.0F,
                    "the previous Space binding no longer triggers Jump");
                Check(PushKey(SDL_SCANCODE_SPACE, false), "old Jump release enqueues");
                Check(reloaded->Run(1).has_value(), "old Jump release frame runs");

                Check(PushKey(SDL_SCANCODE_W, true), "mouse Sprint movement enqueues");
                SDL_Event sprint_mouse{};
                sprint_mouse.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
                sprint_mouse.button.button = SDL_BUTTON_MIDDLE;
                sprint_mouse.button.down = true;
                Check(SDL_PushEvent(&sprint_mouse), "persisted Sprint mouse press enqueues");
                Access::SetNextRunElapsedOverride(*reloaded, std::chrono::milliseconds(17));
                Check(reloaded->Run(1).has_value(), "mouse Sprint frame runs");
                const auto sprinting = reloaded->sandbox_3d_snapshot();
                Check(sprinting && no_jump && sprinting->player_sprinting &&
                          sprinting->player_state.position.y > no_jump->player_state.position.y,
                    "persisted middle mouse binding sprints while moving");
                sprint_mouse.type = SDL_EVENT_MOUSE_BUTTON_UP;
                sprint_mouse.button.down = false;
                Check(SDL_PushEvent(&sprint_mouse), "persisted Sprint mouse release enqueues");
                Access::SetNextRunElapsedOverride(*reloaded, std::chrono::milliseconds(17));
                Check(reloaded->Run(1).has_value(), "mouse Sprint release frame runs");
                const auto walking = reloaded->sandbox_3d_snapshot();
                Check(walking && !walking->player_sprinting,
                    "releasing the mapped mouse button stops Sprint");
                Check(PushKey(SDL_SCANCODE_W, false), "Sprint movement release enqueues");
                Check(reloaded->Run(1).has_value(), "Sprint movement release frame runs");
                Check(PushKey(SDL_SCANCODE_Z, true), "persisted Jump key enqueues");
                Access::SetNextRunElapsedOverride(*reloaded, std::chrono::milliseconds(17));
                Check(reloaded->Run(1).has_value(), "persisted Jump key frame runs");
                const auto jumped = reloaded->sandbox_3d_snapshot();
                Check(PushKey(SDL_SCANCODE_Z, false), "persisted Jump release enqueues");
                Check(reloaded->Run(1).has_value() && jumped &&
                          !jumped->player_state.grounded && jumped->player_state.velocity.z > 0.0F,
                    "persisted Z binding reaches SDL gameplay input and jumps");
                Access::ReleaseDiagnosticScene(*reloaded);
            }
        }
    }
    std::filesystem::remove_all(work_dir, ec);
}

void TestBufferedPcPressEdges(const omega::runtime::RuntimeSettings& settings)
{
    auto cfg = omega::runtime::ParseConfigText("");
    Check(cfg.has_value(), "buffered PC edges settings parse");
    if (!cfg)
        return;
    auto created = Access::CreateSandbox(std::move(*cfg), settings, {}, false);
    Check(created.has_value(), "buffered PC edges synthetic sandbox creates");
    if (!created)
        return;
    auto& app = *created;
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "buffered PC edges fixture enters gameplay");
    const auto frame = [&](const int milliseconds, const std::uint64_t steps) {
        Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(milliseconds));
        const auto run = app.Run(1);
        Check(run && run->executed_simulation_steps == steps,
            "buffered PC edge frame executes the requested simulation steps");
    };
    const auto press = [&](const SDL_Scancode key) {
        Check(PushKey(key, true), "buffered PC key press enqueues");
        frame(0, 0U);
        Check(PushKey(key, false), "buffered PC key release enqueues");
        frame(0, 0U);
    };
    {
        const auto original = app.sandbox_3d_snapshot();
        Check(original.has_value(), "buffered Cover fixture has a settled player");
        // Same south face of the synthetic cover box as the tactical blend test.
        Access::SetSandboxPlayerPosition(app, {-18.0F, 6.0F, 2.0F});
        frame(17, 1U);
        press(SDL_SCANCODE_C);
        const auto pending = app.sandbox_3d_snapshot();
        Check(pending && !pending->player_in_cover,
            "released Cover press waits during zero-step frames");
        frame(34, 2U);
        const auto covered = app.sandbox_3d_snapshot();
        Check(covered && covered->player_in_cover,
            "released Cover press is consumed once across two simulation steps");
        frame(17, 1U);
        const auto holding = app.sandbox_3d_snapshot();
        Check(holding && holding->player_in_cover,
            "the consumed Cover press cannot toggle again on a later frame");
        press(SDL_SCANCODE_C);
        frame(34, 2U);
        const auto released = app.sandbox_3d_snapshot();
        Check(released && !released->player_in_cover,
            "a second buffered Cover press releases cover exactly once");
        if (original)
            Access::SetSandboxPlayerPosition(app, original->player_state.position);
        frame(17, 1U);
    }
    const auto initial = app.sandbox_3d_snapshot();
    press(SDL_SCANCODE_SPACE);
    const auto pending_jump = app.sandbox_3d_snapshot();
    Check(initial && pending_jump && pending_jump->player_state == initial->player_state,
        "a released Jump press waits for a simulation step");
    frame(34, 2U);
    const auto jumped = app.sandbox_3d_snapshot();
    Check(jumped && initial && !jumped->player_state.grounded &&
              jumped->player_state.velocity.z > 0.0F &&
              jumped->audio_jump_cues_triggered == initial->audio_jump_cues_triggered + 1U,
        "a released Space press survives zero-step frames and jumps exactly once");
    press(SDL_SCANCODE_F);
    frame(34, 2U);
    const auto fired = app.sandbox_3d_snapshot();
    Check(fired && jumped && fired->player_shots_fired == jumped->player_shots_fired + 1U,
        "a released Fire press survives zero-step frames and fires exactly one shot");
    frame(34, 2U);
    const auto after_fire = app.sandbox_3d_snapshot();
    Check(fired && after_fire && after_fire->player_shots_fired == fired->player_shots_fired,
        "the consumed Fire press cannot fire again on a later simulation frame");
    press(SDL_SCANCODE_G);
    frame(34, 2U);
    const auto thrown = app.sandbox_3d_snapshot();
    Check(thrown && jumped && thrown->projectiles_spawned == jumped->projectiles_spawned + 1U,
        "a released Throw press survives zero-step frames and spawns exactly one projectile");

    // Opening the modal consumes any pending gameplay action before its pause.
    press(SDL_SCANCODE_G);
    press(SDL_SCANCODE_F2);
    Check(Access::ActiveMeshDrawList(app).empty(), "F2 enters modal with pending Throw");
    frame(34, 0U);
    press(SDL_SCANCODE_F2);
    frame(17, 1U);
    const auto closed = app.sandbox_3d_snapshot();
    Check(closed && thrown && closed->projectiles_spawned == thrown->projectiles_spawned,
        "closing the modal cannot replay Throw buffered before it opened");

    press(SDL_SCANCODE_G);
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    Check(SDL_PushEvent(&lost), "focus loss with pending Throw enqueues");
    frame(0, 0U);
    frame(17, 1U);
    const auto unfocused = app.sandbox_3d_snapshot();
    Check(unfocused && closed && unfocused->projectiles_spawned == closed->projectiles_spawned,
        "focus loss discards pending gameplay presses before simulation resumes");
    Access::ReleaseDiagnosticScene(app);
}

void AppendIsoU32(std::vector<std::byte>& bytes, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
    {
        bytes.push_back(
            static_cast<std::byte>(static_cast<std::uint8_t>((value >> shift) & 0xFFU)));
    }
}

void AppendIsoS16(std::vector<std::byte>& bytes, const std::int16_t value)
{
    const auto raw = static_cast<std::uint16_t>(value);
    bytes.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(raw & 0xFFU)));
    bytes.push_back(
        static_cast<std::byte>(static_cast<std::uint8_t>((raw >> 8U) & 0xFFU)));
}

void AppendIsoF32(std::vector<std::byte>& bytes, const float value)
{
    AppendIsoU32(bytes, std::bit_cast<std::uint32_t>(value));
}

void AppendIsoText(std::vector<std::byte>& bytes, const std::string_view text)
{
    for (const char ch : text)
    {
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
    }
}

void WriteIsoF32(std::vector<std::byte>& bytes, const std::size_t offset,
    const float value)
{
    WriteFixtureU32(bytes, offset, std::bit_cast<std::uint32_t>(value));
}

void WriteIsoText(std::vector<std::byte>& bytes, const std::size_t offset,
    const std::string_view text)
{
    for (std::size_t i = 0U; i < text.size(); ++i)
    {
        bytes[offset + i] =
            static_cast<std::byte>(static_cast<unsigned char>(text[i]));
    }
}

[[nodiscard]] std::vector<std::byte> IsoBytes(const std::string_view text)
{
    std::vector<std::byte> out;
    out.reserve(text.size());
    AppendIsoText(out, text);
    return out;
}

struct IsoHogMember
{
    std::string_view name;
    std::vector<std::byte> payload;
};

[[nodiscard]] std::vector<std::byte> MakeIsoMultiMemberHog(
    const std::span<const IsoHogMember> members,
    const std::size_t trailing_zero_bytes = 0U)
{
    const std::size_t names_offset = 0x14U + 4U * (members.size() + 1U);
    std::size_t names_end = names_offset;
    std::size_t payload_bytes = 0U;
    for (const auto& member : members)
    {
        names_end += member.name.size() + 1U;
        payload_bytes += member.payload.size();
    }
    const std::size_t data_offset = (names_end + 15U) & ~std::size_t{15U};
    std::vector<std::byte> bytes(data_offset, std::byte{0U});
    WriteFixtureU32(bytes, 0x00U, 0x4052673DU);
    WriteFixtureU32(bytes, 0x04U, static_cast<std::uint32_t>(members.size()));
    WriteFixtureU32(bytes, 0x08U, 0x14U);
    WriteFixtureU32(bytes, 0x0CU, static_cast<std::uint32_t>(names_offset));
    WriteFixtureU32(bytes, 0x10U, static_cast<std::uint32_t>(data_offset));

    std::size_t name_cursor = names_offset;
    std::uint32_t payload_cursor = 0U;
    for (std::size_t i = 0U; i < members.size(); ++i)
    {
        WriteFixtureU32(bytes, 0x14U + 4U * i, payload_cursor);
        for (const char ch : members[i].name)
        {
            bytes[name_cursor++] =
                static_cast<std::byte>(static_cast<unsigned char>(ch));
        }
        ++name_cursor;
        payload_cursor += static_cast<std::uint32_t>(members[i].payload.size());
    }
    WriteFixtureU32(bytes, 0x14U + 4U * members.size(), payload_cursor);
    bytes.reserve(data_offset + payload_bytes + trailing_zero_bytes);
    for (const auto& member : members)
        bytes.insert(bytes.end(), member.payload.begin(), member.payload.end());
    bytes.resize(bytes.size() + trailing_zero_bytes, std::byte{0U});
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeIsoWalkableFloorCol(
    const float half_extent, const float floor_z)
{
    std::vector<std::byte> bytes(208U, std::byte{0U});
    bytes[0U] = std::byte{'C'};
    bytes[1U] = std::byte{'O'};
    bytes[2U] = std::byte{'L'};
    bytes[3U] = std::byte{5U};
    WriteFixtureU32(bytes, 4U, 0U);
    WriteFixtureU32(bytes, 8U, 48U);
    WriteFixtureU32(bytes, 12U, 1U);
    WriteFixtureU32(bytes, 16U, 48U);
    WriteFixtureU32(bytes, 20U, 2U);
    WriteFixtureU32(bytes, 24U, 96U);
    WriteFixtureU32(bytes, 28U, 4U);
    WriteFixtureU32(bytes, 32U, 128U);
    WriteFixtureU32(bytes, 36U, 192U);
    WriteFixtureU32(bytes, 40U, 2U);
    WriteFixtureU32(bytes, 44U, 208U);

    // Leaf 0 bounds (exact vertex min/max).
    WriteIsoF32(bytes, 48U, -half_extent);
    WriteIsoF32(bytes, 52U, -half_extent);
    WriteIsoF32(bytes, 56U, floor_z);
    WriteIsoF32(bytes, 60U, 1.0F);
    WriteIsoF32(bytes, 64U, half_extent);
    WriteIsoF32(bytes, 68U, half_extent);
    WriteIsoF32(bytes, 72U, floor_z);
    WriteIsoF32(bytes, 76U, 1.0F);
    WriteFixtureU32(bytes, 80U, 2U);
    WriteFixtureU32(bytes, 84U, 192U);

    // Triangle 0: (0, 1, 2) and Triangle 1: (0, 2, 3), +Z upward normals.
    WriteFixtureU16(bytes, 100U, 0U);
    WriteFixtureU16(bytes, 102U, 1U);
    WriteFixtureU16(bytes, 104U, 2U);
    WriteFixtureU16(bytes, 116U, 0U);
    WriteFixtureU16(bytes, 118U, 2U);
    WriteFixtureU16(bytes, 120U, 3U);

    // 4 vertices at offsets 128, 144, 160, 176.
    auto write_vtx = [&](const std::size_t off, const float x, const float y) {
        WriteIsoF32(bytes, off, x);
        WriteIsoF32(bytes, off + 4U, y);
        WriteIsoF32(bytes, off + 8U, floor_z);
        WriteIsoF32(bytes, off + 12U, 1.0F);
    };
    write_vtx(128U, -half_extent, -half_extent);
    write_vtx(144U, half_extent, -half_extent);
    write_vtx(160U, half_extent, half_extent);
    write_vtx(176U, -half_extent, half_extent);

    // Leaf triangle reference table at offset 192 (two u32s + 8 zero pad bytes).
    WriteFixtureU32(bytes, 192U, 0U);
    WriteFixtureU32(bytes, 196U, 1U);
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeIsoVumWithVisualGeometry(
    const std::string_view first_name)
{
    constexpr std::uint32_t kNamesEnd = 132U;
    constexpr std::uint32_t kMaterialsEnd = 316U;
    constexpr std::uint32_t kPayloadA = 368U;
    constexpr std::uint32_t kPayloadB = 384U;
    constexpr std::uint32_t kFirstMaterial = kNamesEnd;
    constexpr std::uint32_t kSecondMaterial = kNamesEnd + 92U;
    constexpr std::uint32_t kMetadataT = kMaterialsEnd;
    constexpr std::uint32_t kMetadataQ = kMaterialsEnd + 16U;
    constexpr std::uint32_t kMetadataP = kMaterialsEnd + 32U;
    constexpr std::uint8_t kVertexCount = 4U;

    if (first_name.size() != 8U)
        return {};

    auto append_vif_code = [](std::vector<std::byte>& out,
                              const std::uint8_t cmd, const std::uint8_t num) {
        out.push_back(std::byte{0U});
        out.push_back(std::byte{0U});
        out.push_back(static_cast<std::byte>(num));
        out.push_back(static_cast<std::byte>(cmd));
    };
    auto pad_to = [](std::vector<std::byte>& out, const std::size_t align) {
        while ((out.size() % align) != 0U)
            out.push_back(std::byte{0U});
    };

    std::vector<std::byte> vif_bytes;
    append_vif_code(vif_bytes, 0x6CU, 2U);
    AppendIsoF32(vif_bytes, -10.0F);
    AppendIsoF32(vif_bytes, -2.0F);
    AppendIsoF32(vif_bytes, -1.0F);
    AppendIsoF32(vif_bytes, 1.0F);
    AppendIsoF32(vif_bytes, 10.0F);
    AppendIsoF32(vif_bytes, 2.0F);
    AppendIsoF32(vif_bytes, 1.0F);
    AppendIsoF32(vif_bytes, 1.0F);

    append_vif_code(vif_bytes, 0x69U, kVertexCount);
    constexpr std::array<std::int16_t, 4U> kPosSamples{0, 32767, -32768, 16384};
    for (const std::int16_t sample : kPosSamples)
    {
        AppendIsoS16(vif_bytes, sample);
        AppendIsoS16(vif_bytes, sample);
        AppendIsoS16(vif_bytes, sample);
    }
    pad_to(vif_bytes, 4U);

    append_vif_code(vif_bytes, 0x6AU, kVertexCount);
    for (std::uint8_t i = 0U; i < kVertexCount; ++i)
    {
        vif_bytes.push_back(std::byte{255U});
        vif_bytes.push_back(std::byte{128U});
        vif_bytes.push_back(std::byte{64U});
    }
    pad_to(vif_bytes, 4U);

    append_vif_code(vif_bytes, 0x65U, kVertexCount);
    for (std::uint8_t i = 0U; i < kVertexCount; ++i)
    {
        AppendIsoS16(vif_bytes, static_cast<std::int16_t>(i == 0U ? 4096 : 2048));
        AppendIsoS16(vif_bytes, static_cast<std::int16_t>(i == 0U ? 2048 : 1024));
    }
    pad_to(vif_bytes, 16U);

    const std::uint32_t primary_end =
        kPayloadB + static_cast<std::uint32_t>(vif_bytes.size());
    std::vector<std::byte> bytes(primary_end + 16U, std::byte{0U});
    WriteIsoText(bytes, 0U, "VUMS");
    WriteFixtureU32(bytes, 4U, 2U);
    WriteFixtureU32(bytes, 12U, 3U);
    WriteFixtureU32(bytes, 16U, 1U);
    WriteFixtureU32(bytes, 20U, 2U);
    WriteFixtureU32(bytes, 24U, 2U);
    WriteFixtureU32(bytes, 28U, 1U);
    WriteFixtureU32(bytes, 80U, kNamesEnd);
    WriteFixtureU32(bytes, 84U, kMaterialsEnd);
    WriteFixtureU32(bytes, 88U, primary_end);
    WriteFixtureU32(bytes, 92U, kPayloadA);
    WriteFixtureU32(bytes, 96U, kPayloadB);
    WriteIsoText(bytes, 112U, first_name);
    WriteIsoText(bytes, 121U, "DETAIL.TDX");

    auto write_mtrl = [&](const std::size_t off,
                          const std::span<const std::uint32_t> name_indices) {
        constexpr std::uint32_t kInactive = 0xFFFFFFFFU;
        WriteIsoText(bytes, off, "MTRL");
        WriteFixtureU32(bytes, off + 68U, kInactive);
        WriteFixtureU32(bytes, off + 84U, kInactive);
        for (std::size_t slot = 0U; slot < 3U; ++slot)
        {
            WriteFixtureU32(bytes, off + 56U + slot * 4U,
                slot < name_indices.size() ? name_indices[slot] : kInactive);
            WriteFixtureU32(bytes, off + 72U + slot * 4U, kInactive);
        }
        if (name_indices.size() == 1U)
        {
            WriteFixtureU32(bytes, off + 72U, 2U);
        }
        else
        {
            WriteFixtureU32(bytes, off + 72U, 2U);
            WriteFixtureU32(bytes, off + 76U, 12U);
            WriteFixtureU32(bytes, off + 80U, 14U);
        }
        WriteFixtureU32(bytes, off + 88U, static_cast<std::uint32_t>(name_indices.size()));
    };
    constexpr std::array<std::uint32_t, 1U> kMtrl0{0U};
    constexpr std::array<std::uint32_t, 3U> kMtrl1{1U, 0U, 1U};
    write_mtrl(kFirstMaterial, kMtrl0);
    write_mtrl(kSecondMaterial, kMtrl1);

    WriteFixtureU32(bytes, kMetadataT + 8U, kMetadataQ);
    WriteFixtureU32(bytes, kMetadataQ + 4U, kPayloadA);
    WriteFixtureU32(bytes, kPayloadA + 4U, kPayloadB + 16U);
    WriteFixtureU32(bytes, kMetadataQ + 12U, primary_end - 16U);
    WriteFixtureU32(bytes, kMetadataP, primary_end - 12U);
    WriteFixtureU32(bytes, kMetadataP + 8U, primary_end - 8U);
    WriteFixtureU32(bytes, kMetadataP + 12U, primary_end - 4U);
    std::copy(vif_bytes.begin(), vif_bytes.end(),
        bytes.begin() + static_cast<std::ptrdiff_t>(kPayloadB));
    std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(primary_end), bytes.end(),
        std::byte{0xA5U});
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeIsoPopWithObjects()
{
    std::vector<std::byte> bytes;
    AppendIsoU32(bytes, 70U);
    AppendIsoText(bytes, "TER:");
    AppendIsoU32(bytes, 1U);
    AppendIsoU32(bytes, 4U);
    AppendIsoU32(bytes, 10U);
    AppendIsoText(bytes, "CELLA.VUM");
    bytes.push_back(std::byte{0U});
    while ((bytes.size() % 4U) != 0U)
        bytes.push_back(std::byte{0U});
    AppendIsoText(bytes, "GOB:");

    // Post-TER NPC: section with 1 valid spawn record.
    AppendIsoText(bytes, "NPC:");
    AppendIsoU32(bytes, 1U);
    {
        const std::size_t record_start = bytes.size();
        AppendIsoU32(bytes, 12U);
        AppendIsoU32(bytes, 0x1001U);
        AppendIsoText(bytes, "guard_a.mdl");
        bytes.push_back(std::byte{0U});
        while (((bytes.size() - record_start) % 4U) != 0U)
            bytes.push_back(std::byte{0U});
        AppendIsoU32(bytes, 0xFFFFFF00U);
        AppendIsoU32(bytes, 200U);
        AppendIsoU32(bytes, 100U);
        AppendIsoF32(bytes, 12.0F);
        AppendIsoF32(bytes, 24.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 1.0F);
    }

    AppendIsoText(bytes, "WPN:");
    AppendIsoU32(bytes, 0U);

    // Post-TER NOD: section with 2 valid nav nodes.
    AppendIsoText(bytes, "NOD:");
    AppendIsoU32(bytes, 2U);
    auto append_nod = [&](const std::uint32_t id, const float x, const float y,
                          const std::uint32_t neighbor, const std::uint32_t weight) {
        AppendIsoU32(bytes, 12U);
        AppendIsoU32(bytes, id);
        AppendIsoU32(bytes, 0U);
        AppendIsoU32(bytes, 0U);
        AppendIsoF32(bytes, x);
        AppendIsoF32(bytes, y);
        AppendIsoF32(bytes, 0.0F);
        for (int i = 0; i < 6; ++i)
            AppendIsoF32(bytes, 0.0F);
        AppendIsoU32(bytes, 1U);
        AppendIsoU32(bytes, neighbor);
        AppendIsoU32(bytes, weight);
    };
    append_nod(100U, 1.0F, 2.0F, 1U, 50U);
    append_nod(101U, 10.0F, 20.0F, 0U, 75U);

    AppendIsoText(bytes, "GEN:");
    AppendIsoU32(bytes, 0U);
    AppendIsoText(bytes, "BOX:");
    AppendIsoU32(bytes, 1U);
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeIsoDirect24Tdx8x8()
{
    constexpr std::uint16_t kWidth = 8U;
    constexpr std::uint16_t kHeight = 8U;
    constexpr std::uint32_t kDescriptorBytes = 128U;
    constexpr std::uint32_t kPrimaryBase = 0x20U;
    constexpr std::uint32_t kPrimaryStart = kPrimaryBase + kDescriptorBytes;
    constexpr std::uint32_t kPayloadBytes = kWidth * kHeight * 3U;
    constexpr std::uint32_t kStride = kPrimaryStart + kPayloadBytes;

    std::vector<std::byte> bytes(64U, std::byte{0U});
    WriteFixtureU16(bytes, 0x00U, 5U);
    WriteFixtureU16(bytes, 0x02U, 0U);
    WriteFixtureU16(bytes, 0x04U, kWidth);
    WriteFixtureU16(bytes, 0x06U, kHeight);
    WriteFixtureU16(bytes, 0x08U, 24U);
    WriteFixtureU16(bytes, 0x0AU, 0x01U);
    WriteFixtureU16(bytes, 0x0CU, 1U);
    WriteFixtureU16(bytes, 0x0EU, 1U);
    WriteFixtureU16(bytes, 0x22U, 1U);
    WriteFixtureU16(bytes, 0x24U, 1U);
    WriteFixtureU16(bytes, 0x26U, 0U);
    WriteFixtureU16(bytes, 0x34U, static_cast<std::uint16_t>(kDescriptorBytes));
    WriteFixtureU16(bytes, 0x36U, 0U);
    WriteFixtureU32(bytes, 0x38U, kStride);

    std::vector<std::byte> block(kStride, std::byte{0U});
    WriteFixtureU32(block, 0x00U, 0x20U);
    WriteFixtureU32(block, 0x18U, kPrimaryBase);
    WriteFixtureU32(block, 0x1CU, kPrimaryBase);
    constexpr std::size_t kObject = kPrimaryBase + 0x20U;
    WriteFixtureU32(block, kObject + 0x04U, 0x01U << 24U);
    WriteFixtureU32(block, kObject + 0x20U, kWidth);
    WriteFixtureU32(block, kObject + 0x24U, kHeight);
    WriteFixtureU32(block, kObject + 0x40U, kPayloadBytes / 4U);
    WriteFixtureU32(block, kObject + 0x54U, 0U);
    for (std::uint32_t y = 0U; y < kHeight; ++y)
    {
        for (std::uint32_t x = 0U; x < kWidth; ++x)
        {
            const std::size_t off = kPrimaryStart + (y * kWidth + x) * 3U;
            block[off + 0U] =
                static_cast<std::byte>(static_cast<std::uint8_t>(220U - x * 16U));
            block[off + 1U] =
                static_cast<std::byte>(static_cast<std::uint8_t>(48U + y * 24U));
            block[off + 2U] =
                static_cast<std::byte>(static_cast<std::uint8_t>(32U + (x + y) * 12U));
        }
    }
    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeIsoSyntheticVag(
    const std::uint8_t flags, const std::uint8_t nibble_byte,
    const std::uint32_t frame_count = 4U)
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
    bytes[0x12U] = std::byte{0x56U};
    bytes[0x13U] = std::byte{0x22U};
    for (std::uint32_t f = 0U; f < frame_count; ++f)
    {
        const std::size_t base = 48U + static_cast<std::size_t>(f) * 16U;
        bytes[base] = std::byte{0x04U};
        bytes[base + 1U] = static_cast<std::byte>(flags);
        for (std::size_t i = 0U; i < 14U; ++i)
            bytes[base + 2U + i] = static_cast<std::byte>(nibble_byte);
    }
    return bytes;
}

struct SyntheticIsoFile
{
    std::string name;
    std::vector<std::byte> payload;
};

struct SyntheticIsoDir
{
    std::string name;
    std::vector<SyntheticIsoFile> files;
    std::vector<SyntheticIsoDir> subdirs;
};

[[nodiscard]] std::vector<std::byte> BuildSyntheticIso9660Image(
    const SyntheticIsoDir& root)
{
    constexpr std::size_t kSectorBytes = 2048U;
    auto write_both_u16 = [](std::vector<std::byte>& img, const std::size_t off,
                             const std::uint16_t val) {
        img[off] = static_cast<std::byte>(static_cast<std::uint8_t>(val & 0xFFU));
        img[off + 1U] = static_cast<std::byte>(static_cast<std::uint8_t>((val >> 8U) & 0xFFU));
        img[off + 2U] = static_cast<std::byte>(static_cast<std::uint8_t>((val >> 8U) & 0xFFU));
        img[off + 3U] = static_cast<std::byte>(static_cast<std::uint8_t>(val & 0xFFU));
    };
    auto write_both_u32 = [](std::vector<std::byte>& img, const std::size_t off,
                             const std::uint32_t val) {
        img[off] = static_cast<std::byte>(static_cast<std::uint8_t>(val & 0xFFU));
        img[off + 1U] = static_cast<std::byte>(static_cast<std::uint8_t>((val >> 8U) & 0xFFU));
        img[off + 2U] = static_cast<std::byte>(static_cast<std::uint8_t>((val >> 16U) & 0xFFU));
        img[off + 3U] = static_cast<std::byte>(static_cast<std::uint8_t>((val >> 24U) & 0xFFU));
        img[off + 4U] = static_cast<std::byte>(static_cast<std::uint8_t>((val >> 24U) & 0xFFU));
        img[off + 5U] = static_cast<std::byte>(static_cast<std::uint8_t>((val >> 16U) & 0xFFU));
        img[off + 6U] = static_cast<std::byte>(static_cast<std::uint8_t>((val >> 8U) & 0xFFU));
        img[off + 7U] = static_cast<std::byte>(static_cast<std::uint8_t>(val & 0xFFU));
    };
    auto rec_len = [](const std::size_t id_len) noexcept -> std::size_t {
        return 33U + id_len + ((id_len % 2U) == 0U ? 1U : 0U);
    };
    auto advance_cursor = [&](std::size_t& cursor, const std::size_t len) noexcept {
        const std::size_t in_sec = cursor % kSectorBytes;
        if (in_sec + len > kSectorBytes)
            cursor += kSectorBytes - in_sec;
    };
    auto write_record = [&](std::vector<std::byte>& img, std::size_t& cursor,
                            const std::uint32_t extent_sector,
                            const std::uint32_t data_length,
                            const bool is_dir,
                            const std::span<const std::byte> id) {
        const std::size_t len = rec_len(id.size());
        advance_cursor(cursor, len);
        const std::size_t start = cursor;
        img[start] = static_cast<std::byte>(static_cast<std::uint8_t>(len));
        write_both_u32(img, start + 2U, extent_sector);
        write_both_u32(img, start + 10U, data_length);
        img[start + 25U] = is_dir ? std::byte{0x02U} : std::byte{0U};
        write_both_u16(img, start + 28U, 1U);
        img[start + 32U] = static_cast<std::byte>(static_cast<std::uint8_t>(id.size()));
        std::copy(id.begin(), id.end(),
            img.begin() + static_cast<std::ptrdiff_t>(start + 33U));
        cursor += len;
    };

    struct FlatDir
    {
        const SyntheticIsoDir* spec = nullptr;
        std::size_t parent_index = 0U;
        std::vector<std::size_t> child_dirs;
        std::vector<std::size_t> child_files;
        std::uint32_t extent_sector = 0U;
        std::uint32_t data_length = 0U;
    };
    struct FlatFile
    {
        const SyntheticIsoFile* spec = nullptr;
        std::uint32_t extent_sector = 0U;
    };

    std::vector<FlatDir> dirs;
    std::vector<FlatFile> files;
    const auto flatten = [&](const auto& self, const SyntheticIsoDir& dir,
                             const std::size_t parent_index) -> std::size_t {
        const std::size_t my_idx = dirs.size();
        dirs.push_back(FlatDir{
            .spec = &dir,
            .parent_index = parent_index,
            .child_dirs = {},
            .child_files = {},
            .extent_sector = 0U,
            .data_length = 0U,
        });
        for (const auto& f : dir.files)
        {
            const std::size_t f_idx = files.size();
            files.push_back(FlatFile{.spec = &f, .extent_sector = 0U});
            dirs[my_idx].child_files.push_back(f_idx);
        }
        for (const auto& sub : dir.subdirs)
        {
            const std::size_t sub_idx = self(self, sub, my_idx);
            dirs[my_idx].child_dirs.push_back(sub_idx);
        }
        return my_idx;
    };
    flatten(flatten, root, 0U);

    std::uint32_t next_sector = 18U;
    for (auto& d : dirs)
    {
        std::size_t cursor = rec_len(1U) + rec_len(1U);
        for (const std::size_t f_idx : d.child_files)
        {
            const std::size_t r = rec_len(files[f_idx].spec->name.size() + 2U);
            advance_cursor(cursor, r);
            cursor += r;
        }
        for (const std::size_t c_idx : d.child_dirs)
        {
            const std::size_t r = rec_len(dirs[c_idx].spec->name.size());
            advance_cursor(cursor, r);
            cursor += r;
        }
        const std::size_t sectors =
            std::max<std::size_t>(1U, (cursor + kSectorBytes - 1U) / kSectorBytes);
        d.extent_sector = next_sector;
        d.data_length = static_cast<std::uint32_t>(sectors * kSectorBytes);
        next_sector += static_cast<std::uint32_t>(sectors);
    }
    for (auto& f : files)
    {
        const std::size_t sectors = std::max<std::size_t>(
            1U, (f.spec->payload.size() + kSectorBytes - 1U) / kSectorBytes);
        f.extent_sector = next_sector;
        next_sector += static_cast<std::uint32_t>(sectors);
    }

    const std::uint32_t volume_sectors = next_sector;
    std::vector<std::byte> image(
        static_cast<std::size_t>(volume_sectors) * kSectorBytes, std::byte{0U});

    constexpr std::array<std::byte, 5U> kSignature{
        std::byte{'C'}, std::byte{'D'}, std::byte{'0'}, std::byte{'0'}, std::byte{'1'}};
    const std::size_t primary = 16U * kSectorBytes;
    image[primary] = std::byte{1U};
    std::copy(kSignature.begin(), kSignature.end(),
        image.begin() + static_cast<std::ptrdiff_t>(primary + 1U));
    image[primary + 6U] = std::byte{1U};
    write_both_u32(image, primary + 80U, volume_sectors);
    write_both_u16(image, primary + 120U, 1U);
    write_both_u16(image, primary + 124U, 1U);
    write_both_u16(image, primary + 128U, static_cast<std::uint16_t>(kSectorBytes));
    image[primary + 881U] = std::byte{1U};

    constexpr std::array<std::byte, 1U> kCurrentDirId{std::byte{0U}};
    constexpr std::array<std::byte, 1U> kParentDirId{std::byte{1U}};
    std::size_t root_desc_cursor = primary + 156U;
    write_record(image, root_desc_cursor, dirs[0U].extent_sector,
        dirs[0U].data_length, true, kCurrentDirId);

    const std::size_t terminator = 17U * kSectorBytes;
    image[terminator] = std::byte{0xFFU};
    std::copy(kSignature.begin(), kSignature.end(),
        image.begin() + static_cast<std::ptrdiff_t>(terminator + 1U));
    image[terminator + 6U] = std::byte{1U};

    for (const auto& d : dirs)
    {
        std::size_t cursor = static_cast<std::size_t>(d.extent_sector) * kSectorBytes;
        const auto& parent = dirs[d.parent_index];
        write_record(image, cursor, d.extent_sector, d.data_length, true, kCurrentDirId);
        write_record(image, cursor, parent.extent_sector, parent.data_length, true, kParentDirId);
        for (const std::size_t f_idx : d.child_files)
        {
            const std::string iso_name = files[f_idx].spec->name + ";1";
            write_record(image, cursor, files[f_idx].extent_sector,
                static_cast<std::uint32_t>(files[f_idx].spec->payload.size()), false,
                std::as_bytes(std::span<const char>{iso_name.data(), iso_name.size()}));
        }
        for (const std::size_t c_idx : d.child_dirs)
        {
            const std::string& sub_name = dirs[c_idx].spec->name;
            write_record(image, cursor, dirs[c_idx].extent_sector,
                dirs[c_idx].data_length, true,
                std::as_bytes(std::span<const char>{sub_name.data(), sub_name.size()}));
        }
    }
    for (const auto& f : files)
    {
        if (!f.spec->payload.empty())
        {
            const std::size_t off = static_cast<std::size_t>(f.extent_sector) * kSectorBytes;
            std::copy(f.spec->payload.begin(), f.spec->payload.end(),
                image.begin() + static_cast<std::ptrdiff_t>(off));
        }
    }
    return image;
}

[[nodiscard]] omega::asset::TextureStorageIR MakeCookedPacked24Texture(
    const std::uint32_t width, const std::uint32_t height,
    const std::uint8_t base_r)
{
    std::vector<std::byte> raw(static_cast<std::size_t>(width) * height * 3U, std::byte{0U});
    for (std::uint32_t y = 0U; y < height; ++y)
    {
        for (std::uint32_t x = 0U; x < width; ++x)
        {
            const std::size_t off = (static_cast<std::size_t>(y) * width + x) * 3U;
            raw[off + 0U] = static_cast<std::byte>(
                static_cast<std::uint8_t>((base_r + x * 12U) & 0xFFU));
            raw[off + 1U] = static_cast<std::byte>(
                static_cast<std::uint8_t>((40U + y * 16U) & 0xFFU));
            raw[off + 2U] = static_cast<std::byte>(
                static_cast<std::uint8_t>((64U + (x + y) * 8U) & 0xFFU));
        }
    }
    omega::asset::TextureStoragePlaneIR plane{};
    plane.width = width;
    plane.height = height;
    plane.element_encoding = omega::asset::TextureTransferElementEncoding::Packed24;
    plane.bytes = std::move(raw);

    omega::asset::TextureStorageBlockIR block{};
    block.planes.push_back(std::move(plane));

    omega::asset::TextureStorageIR storage{};
    storage.width = width;
    storage.height = height;
    storage.sample_encoding = omega::asset::TextureSampleEncoding::Packed24;
    storage.blocks.push_back(std::move(block));
    return storage;
}

[[nodiscard]] std::vector<std::byte> MakeIsoIndexed8Tdx16x16()
{
    constexpr std::uint16_t kWidth = 16U;
    constexpr std::uint16_t kHeight = 16U;
    constexpr std::uint32_t kDescriptorBytes = 128U;
    constexpr std::uint32_t kPrimaryBase = 0xA0U;
    constexpr std::uint32_t kSecondaryBase = 0x20U;
    constexpr std::uint32_t kPaletteTarget = kSecondaryBase + kDescriptorBytes + 128U;
    constexpr std::uint32_t kPrimaryStart = kPrimaryBase + kDescriptorBytes + 0x400U;
    constexpr std::uint32_t kPrimaryBytes = static_cast<std::uint32_t>(kWidth) * kHeight;
    constexpr std::uint32_t kStride = kPrimaryStart + kPrimaryBytes;

    std::vector<std::byte> bytes(64U, std::byte{0U});
    WriteFixtureU16(bytes, 0x00U, 5U);
    WriteFixtureU16(bytes, 0x02U, 1U);
    WriteFixtureU16(bytes, 0x04U, kWidth);
    WriteFixtureU16(bytes, 0x06U, kHeight);
    WriteFixtureU16(bytes, 0x08U, 8U);
    WriteFixtureU16(bytes, 0x0AU, 0x13U);
    WriteFixtureU16(bytes, 0x0CU, 2U);
    WriteFixtureU16(bytes, 0x0EU, 1U);
    WriteFixtureU16(bytes, 0x10U, 16U);
    WriteFixtureU16(bytes, 0x12U, 16U);
    WriteFixtureU16(bytes, 0x14U, 32U);
    WriteFixtureU16(bytes, 0x18U, 1U);
    WriteFixtureU16(bytes, 0x1AU, 4U);
    WriteFixtureU16(bytes, 0x22U, 1U);
    WriteFixtureU16(bytes, 0x24U, 1U);
    WriteFixtureU16(bytes, 0x26U, 1U);
    WriteFixtureU16(bytes, 0x34U, static_cast<std::uint16_t>(kDescriptorBytes));
    WriteFixtureU16(bytes, 0x36U, 128U);
    WriteFixtureU32(bytes, 0x38U, kStride);

    std::vector<std::byte> block(kStride, std::byte{0U});
    WriteFixtureU32(block, 0x00U, 0x20U);
    WriteFixtureU32(block, 0x14U, 0x20U);
    WriteFixtureU32(block, 0x18U, kPrimaryBase);
    WriteFixtureU32(block, 0x1CU, kSecondaryBase);

    constexpr std::size_t kPrimaryObj = kPrimaryBase + 0x20U;
    WriteFixtureU32(block, kPrimaryObj + 0x04U, 0x13U << 24U);
    WriteFixtureU32(block, kPrimaryObj + 0x20U, kWidth);
    WriteFixtureU32(block, kPrimaryObj + 0x24U, kHeight);
    WriteFixtureU32(block, kPrimaryObj + 0x40U, kPrimaryBytes / 4U);
    WriteFixtureU32(block, kPrimaryObj + 0x54U, 0U);

    constexpr std::size_t kPaletteObj = kSecondaryBase + 0x20U;
    WriteFixtureU32(block, kPaletteObj + 0x04U, 0U);
    WriteFixtureU32(block, kPaletteObj + 0x20U, 16U);
    WriteFixtureU32(block, kPaletteObj + 0x24U, 16U);
    WriteFixtureU32(block, kPaletteObj + 0x40U, 256U);
    WriteFixtureU32(block, kPaletteObj + 0x54U, 0U);

    for (std::uint32_t entry = 0U; entry < 256U; ++entry)
    {
        const std::size_t off = kPaletteTarget + static_cast<std::size_t>(entry) * 4U;
        block[off + 0U] = static_cast<std::byte>(static_cast<std::uint8_t>(entry & 0xFFU));
        block[off + 1U] = static_cast<std::byte>(static_cast<std::uint8_t>((0x40U + (entry >> 1U)) & 0xFFU));
        block[off + 2U] = static_cast<std::byte>(static_cast<std::uint8_t>((entry ^ 0x31U) & 0xFFU));
        block[off + 3U] = static_cast<std::byte>(0x80U);
    }
    for (std::uint32_t i = 0U; i < kPrimaryBytes; ++i)
    {
        block[kPrimaryStart + i] =
            static_cast<std::byte>(static_cast<std::uint8_t>((0x31U + i) & 0xFFU));
    }

    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

[[nodiscard]] omega::asset::TextureStorageIR MakeCookedIndexed8Texture(
    const std::uint32_t width, const std::uint32_t height)
{
    std::vector<std::byte> indices(static_cast<std::size_t>(width) * height, std::byte{0U});
    for (std::uint32_t y = 0U; y < height; ++y)
    {
        for (std::uint32_t x = 0U; x < width; ++x)
        {
            indices[static_cast<std::size_t>(y) * width + x] =
                static_cast<std::byte>(static_cast<std::uint8_t>(((x * 7U) + (y * 13U)) & 0xFFU));
        }
    }

    omega::asset::TextureStoragePlaneIR plane{};
    plane.width = width;
    plane.height = height;
    plane.element_encoding = omega::asset::TextureTransferElementEncoding::Packed8;
    plane.bytes = std::move(indices);

    omega::asset::TexturePaletteStorageIR palette{};
    palette.width = 16U;
    palette.height = 16U;
    palette.entries.resize(256U);
    for (std::uint32_t i = 0U; i < 256U; ++i)
    {
        palette.entries[i] = std::array<std::byte, 4U>{
            static_cast<std::byte>(static_cast<std::uint8_t>(i)),
            static_cast<std::byte>(static_cast<std::uint8_t>(255U - i)),
            static_cast<std::byte>(static_cast<std::uint8_t>((i * 3U) & 0xFFU)),
            std::byte{0x80U},
        };
    }

    omega::asset::TextureStorageBlockIR block{};
    block.planes.push_back(std::move(plane));
    block.palette = std::move(palette);

    omega::asset::TextureStorageIR storage{};
    storage.width = width;
    storage.height = height;
    storage.sample_encoding = omega::asset::TextureSampleEncoding::Indexed8;
    storage.blocks.push_back(std::move(block));
    return storage;
}

void TestSyntheticIsoAndCookedLevelLiveAssets(
    const omega::runtime::RuntimeSettings& settings)
{
    // 25. Wave 12-5 end-to-end live ISO9660 level asset loading (TDX texture,
    //     VAG audio cues, provisional VUM visual mesh count & POP NPC/nav counts)
    //     plus cooked cook-level package texture + hot-reload in --3d-sandbox.
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-w12-5-iso-sandbox-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(work_dir, dir_ec);
    Check(!dir_ec, "W12-5 synthetic ISO sandbox temp directory creates cleanly");
    if (dir_ec)
        return;

    // Part A: Synthetic ISO9660 .iso image mounted via StartContent(MINSK).
    {
        const std::vector<std::byte> col_floor = MakeIsoWalkableFloorCol(40.0F, 0.0F);
        const std::vector<std::byte> vum_visual = MakeIsoVumWithVisualGeometry("WALL.TDX");
        const std::array<IsoHogMember, 2U> cell_members{
            IsoHogMember{.name = "CELLA.VUM", .payload = vum_visual},
            IsoHogMember{.name = "FLOOR.COL", .payload = col_floor},
        };
        const std::vector<std::byte> cell_hog = MakeIsoMultiMemberHog(cell_members, 11U);
        const std::array<IsoHogMember, 1U> data_members{
            IsoHogMember{.name = "CELLA.HOG", .payload = cell_hog},
        };
        const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
        const std::vector<std::byte> pop_bytes = MakeIsoPopWithObjects();

        const std::vector<std::byte> tdx_8x8 = MakeIsoDirect24Tdx8x8();
        const std::array<IsoHogMember, 1U> tex_members{
            IsoHogMember{.name = "WALL.TDX", .payload = tdx_8x8},
        };
        const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
        const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});

        const std::array<IsoHogMember, 2U> sfx_members{
            IsoHogMember{.name = "ALPHA_FIRE.VAG", .payload = MakeIsoSyntheticVag(0x00U, 0x31U)},
            IsoHogMember{.name = "BETA_OBJ.VAG", .payload = MakeIsoSyntheticVag(0x02U, 0x52U)},
        };
        const std::vector<std::byte> sfx_hog = MakeIsoMultiMemberHog(sfx_members);

        SyntheticIsoDir iso_root{
            .name = "",
            .files = {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = IsoBytes(
                        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = IsoBytes("synthetic boot placeholder"),
                },
            },
            .subdirs = {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs = {
                        SyntheticIsoDir{
                            .name = "MINSK",
                            .files = {
                                SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                                SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                                SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                                SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                                SyntheticIsoFile{.name = "SFX.HOG", .payload = sfx_hog},
                            },
                            .subdirs = {},
                        },
                    },
                },
            },
        };

        const std::filesystem::path iso_path = work_dir / "synthetic_minsk.iso";
        const std::vector<std::byte> iso_bytes = BuildSyntheticIso9660Image(iso_root);
        Check(WriteFixtureBytes(iso_path, iso_bytes),
            "W12-5 synthetic ISO9660 image writes to temp directory");

        omega::runtime::LaunchOptions start_opts{};
        start_opts.data_root = iso_path;
        start_opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(start_opts);
        Check(started.has_value(),
            "W12-5 StartContent mounts synthetic .iso directly for MINSK");
        if (started)
        {
            const auto stage = omega::runtime::ClassifyContentStartupState(*started);
            Check(stage.has_value() &&
                      *stage == omega::runtime::ContentStartupStage::LevelContent,
                "W12-5 StartContent reaches ContentStartupStage::LevelContent from .iso");

            auto cfg = omega::runtime::ParseConfigText("");
            Check(cfg.has_value(), "W12-5 ISO sandbox config parses");
            if (cfg)
            {
                auto created = Access::CreateSandbox(std::move(*cfg), settings,
                    std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
                Check(created.has_value(),
                    "W12-5 OmegaApp --3d-sandbox boots live from synthetic ISO9660 image");
                if (created)
                {
                    auto app = std::move(*created);
                    const auto gpu_before = Access::HostGpuSnapshot(app);
                    const auto snap = app.sandbox_3d_snapshot();
                    const auto clip_counts = Access::SandboxAudioClipCounts(app);
                    Check(snap.has_value() &&
                              snap->uses_loaded_level_geometry &&
                              snap->level_mesh_count == 1U &&
                              snap->player_state.grounded &&
                              snap->environment_textured &&
                              snap->uses_loaded_level_texture &&
                              snap->loaded_level_texture_width == 8U &&
                              snap->loaded_level_texture_height == 8U &&
                              snap->uses_loaded_level_audio &&
                              snap->loaded_level_audio_clip_count == 2U &&
                              clip_counts.first == 6U &&
                              clip_counts.second == 9U &&
                              snap->provisional_visual_mesh_count >= 1U &&
                              snap->provisional_pop_npc_spawn_count == 1U &&
                              snap->provisional_pop_nav_node_count == 2U,
                        "W12-5 ISO sandbox loads 8x8 TDX texture, 2 VAG audio clips (zero leaked clip slots), canonical COL floor, and provisional VUM/POP diagnostics");
                    Check(snap && snap->mip_texture_count == 0U &&
                              snap->mip_level_count == 0U &&
                              snap->mip_logical_bytes == 0ULL &&
                              snap->mip_omitted_count == 0U,
                        "W12-5 single-plane mounted TDX reports no supplied lower levels or omissions");

                    auto run2 = app.Run(2, -1,
                        omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                    auto frame = Access::CaptureCurrentFrame(app);
                    Check(run2.has_value() && run2->rendered_frames == 2 &&
                              frame.has_value() && !frame->empty() &&
                              CountNonClearPixels(*frame) > 0U,
                        "W12-5 ISO sandbox renders 2 live frames with non-clear textured geometry");

                    // Drive the actual paused inspector before the first shot.
                    // The selector must never read, move or fire through the player.
                    const auto panel_key = [&](SDL_Scancode key) {
                        Check(PushKey(key, true) && PushKey(key, false), "audio panel key enqueued");
                        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
                        Check(app.Run(1).has_value(), "audio panel frame renders");
                    };
                    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                    const auto before_preview = app.sandbox_3d_snapshot();
                    panel_key(SDL_SCANCODE_F11);
                    panel_key(SDL_SCANCODE_F1);
                    const auto panel_gpu = Access::HostGpuSnapshot(app);
                    panel_key(SDL_SCANCODE_RIGHT);
                    Check(Access::AudioPreview(app).selected == 1U, "next selects the second mounted clip");
                    const auto clips_before_play = Access::SandboxAudioClipCounts(app);
                    Check(Access::AudioIndexSize(app) == 2U && Access::AudioPreview(app).count == 2U &&
                              Access::AudioPreview(app).scratch_ordinal ==
                                  omega::app::LevelAudioPreview::kNone &&
                              clips_before_play.second == clip_counts.second,
                        "listing the mounted clips decodes and loads none of them");
                    panel_key(SDL_SCANCODE_F5);
                    const auto previewed = app.sandbox_3d_snapshot();
                    Check(before_preview && previewed && previewed->level_details_open &&
                              previewed->player_state == before_preview->player_state &&
                              previewed->player_shots_fired == before_preview->player_shots_fired &&
                              previewed->active_magazine_ammo == before_preview->active_magazine_ammo &&
                              previewed->audio_voices_triggered == before_preview->audio_voices_triggered &&
                              previewed->realtime_audio_enqueued == before_preview->realtime_audio_enqueued + 1U &&
                              Access::AudioPreview(app).status == omega::app::LevelAudioStatus::Queued &&
                              Access::HostGpuSnapshot(app).textures.resident_slots ==
                                  panel_gpu.textures.resident_slots,
                        "F5 queues a single source preview and reuses the panel without advancing gameplay");
                    Check(previewed && previewed->realtime_audio_attached &&
                              Access::AudioPreview(app).scratch_ordinal == 1U &&
                              Access::SandboxAudioClipCounts(app).second ==
                                  clips_before_play.second + 1U,
                        "the selected clip alone is decoded into one scratch slot and output is reattached");
                    Check(PushKey(SDL_SCANCODE_F5, true) && PushKey(SDL_SCANCODE_F5, false),
                        "enqueue play together with back");
                    panel_key(SDL_SCANCODE_F1);
                    const auto closed_preview = app.sandbox_3d_snapshot();
                    Check(closed_preview && previewed && !closed_preview->level_details_open &&
                              closed_preview->realtime_audio_enqueued == previewed->realtime_audio_enqueued &&
                              Access::AudioPreview(app).selected == 0U,
                        "back suppresses a simultaneous preview and resets the selection");
                    panel_key(SDL_SCANCODE_F11);
                    panel_key(SDL_SCANCODE_F11);

                    auto fired = app.StepSandbox3D({.fire_held = true}, 1.0F / 60.0F);
                    const auto after_fire = app.sandbox_3d_snapshot();
                    Check(fired.has_value() && after_fire.has_value() &&
                              after_fire->player_shots_fired >= 1U &&
                              after_fire->audio_voices_triggered > 0U &&
                              after_fire->audio_mixed_frames > 0U &&
                              after_fire->audio_nonzero_samples > 0U,
                        "W12-5 firing in ISO sandbox triggers loaded VAG fire cue and mixes nonzero audio");

                    Check(Access::AudioPreview(app).count == 2U,
                        "two eligible mounted clips share the existing gameplay handles");

                    // W17-1 boundary: single-level ISO rejects CycleSandbox3DLevel cleanly.
                    const auto single_cycle = app.CycleSandbox3DLevel(1);
                    Check(!single_cycle.has_value() &&
                              app.sandbox_3d_snapshot()->available_level_count == 1U,
                        "W17-1 single-level ISO rejects CycleSandbox3DLevel cleanly without mutating live scene");

                    Access::ReleaseDiagnosticScene(app);
                    const auto gpu_after = Access::HostGpuSnapshot(app);
                    Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                              gpu_after.textures.resident_slots + 2U ==
                                  gpu_before.textures.resident_slots,
                        "W12-5 ISO sandbox teardown releases all GPU meshes and both level+HUD textures cleanly");
                }
            }
        }
    }

    // Part B: In-memory CookedAssetPackage (omega_assetc cook-level shape:
    //         SpatialMeshIR + Packed24 8x8 TextureStorageIR + MonoPcm16IR)
    //         via LoadCookedSandboxSceneFromPackage + CreateSandbox, plus live reloads
    //         (Packed24 16x16 and Indexed8 16x8 with 256-entry CLUT).
    std::uint64_t measured_startup_texture_bytes = 0ULL;
    std::uint64_t measured_sandbox_hud_texture_bytes = 0ULL;
    {
        omega::asset::CookedAssetPackage cooked_pkg{};
        cooked_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "levels/minsk/cell_0000",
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
        cooked_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "textures/minsk/tex_0000",
            .payload = MakeCookedPacked24Texture(8U, 8U, 180U),
        });
        omega::asset::MonoPcm16IR cooked_clip{};
        cooked_clip.sample_rate_hz = 22050U;
        cooked_clip.samples.assign(224U, static_cast<std::int16_t>(8000));
        cooked_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "audio/minsk/clip_0000",
            .payload = std::move(cooked_clip),
        });

        auto cooked_scene = omega::runtime::LoadCookedSandboxSceneFromPackage(cooked_pkg);
        Check(cooked_scene.has_value(),
            "W12-5 LoadCookedSandboxSceneFromPackage extracts cook-level package");
        if (cooked_scene)
        {
            cooked_scene->staged_package = cooked_pkg;
            const std::filesystem::path reload_path = work_dir / "minsk_cook_level.oocook";
            auto cfg = omega::runtime::ParseConfigText("");
            Check(cfg.has_value(), "W12-5 cooked-level sandbox config parses");
            if (cfg)
            {
                auto created = Access::CreateSandbox(std::move(*cfg), settings,
                    omega::runtime::ContentStartupState{}, false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    false, std::nullopt, std::move(*cooked_scene), reload_path);
                Check(created.has_value(),
                    "W12-5 OmegaApp --3d-sandbox boots from in-memory cook-level package");
                if (created)
                {
                    auto app = std::move(*created);
                    const auto gpu_before = Access::HostGpuSnapshot(app);
                    const auto snap = app.sandbox_3d_snapshot();
                    const auto cooked_clip_counts = Access::SandboxAudioClipCounts(app);
                    Check(snap.has_value() &&
                              snap->uses_cooked_package_geometry &&
                              snap->uses_loaded_level_geometry &&
                              snap->level_mesh_count == 1U &&
                              snap->environment_textured &&
                              snap->uses_loaded_level_texture &&
                              snap->loaded_level_texture_width == 8U &&
                              snap->loaded_level_texture_height == 8U &&
                              snap->uses_cooked_audio_clip &&
                              cooked_clip_counts.first == 6U &&
                              cooked_clip_counts.second == 9U,
                        "W12-5 cooked-level sandbox reports cooked geometry, 8x8 cooked texture, and cooked audio clip (zero leaked clip slots)");

                    auto run2 = app.Run(2, -1,
                        omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                    auto fired = app.StepSandbox3D({.fire_held = true}, 1.0F / 60.0F);
                    const auto after_fire = app.sandbox_3d_snapshot();
                    Check(run2.has_value() && fired.has_value() && after_fire.has_value() &&
                              after_fire->audio_voices_triggered > 0U &&
                              after_fire->audio_mixed_frames > 0U &&
                              after_fire->audio_nonzero_samples > 0U,
                        "W12-5 cooked-level sandbox renders frames and plays cooked fire cue");

                    // Reload 1: 16x16 Packed24 texture.
                    cooked_pkg.chunks[1U].payload = MakeCookedPacked24Texture(16U, 16U, 96U);
                    const auto written =
                        omega::asset::WriteCookedPackageAtomic(reload_path, cooked_pkg);
                    Check(written.has_value(),
                        "W12-5 updated cook-level package writes atomically for reload test");
                    if (written)
                    {
                        const auto reloaded = app.ReloadCookedSandboxPackage();
                        const auto snap_reloaded = app.sandbox_3d_snapshot();
                        Check(reloaded.has_value() && snap_reloaded.has_value() &&
                                  snap_reloaded->cooked_reload_count == 1U &&
                                  snap_reloaded->uses_loaded_level_texture &&
                                  snap_reloaded->loaded_level_texture_width == 16U &&
                                  snap_reloaded->loaded_level_texture_height == 16U &&
                                  snap_reloaded->uses_cooked_package_geometry &&
                                  snap_reloaded->uses_cooked_audio_clip,
                            "W12-5 ReloadCookedSandboxPackage reloads 16x16 cooked level texture cleanly");
                    }

                    // Reload 2: 16x8 Indexed8 + 256-entry CLUT texture.
                    cooked_pkg.chunks[1U].payload = MakeCookedIndexed8Texture(16U, 8U);
                    const auto written_idx8 =
                        omega::asset::WriteCookedPackageAtomic(reload_path, cooked_pkg);
                    Check(written_idx8.has_value(),
                        "W12-5 Indexed8 cook-level package writes atomically for reload test");
                    if (written_idx8)
                    {
                        const auto reloaded_idx8 = app.ReloadCookedSandboxPackage();
                        const auto snap_idx8 = app.sandbox_3d_snapshot();
                        auto run_idx8 = app.Run(1);
                        auto frame_idx8 = Access::CaptureCurrentFrame(app);
                        Check(reloaded_idx8.has_value() && snap_idx8.has_value() &&
                                  snap_idx8->cooked_reload_count == 2U &&
                                  snap_idx8->environment_textured &&
                                  snap_idx8->uses_loaded_level_texture &&
                                  snap_idx8->loaded_level_texture_width == 16U &&
                                  snap_idx8->loaded_level_texture_height == 8U &&
                                  run_idx8.has_value() && frame_idx8.has_value() &&
                                  CountNonClearPixels(*frame_idx8) > 0U,
                            "W12-5 ReloadCookedSandboxPackage expands and renders 16x8 Indexed8 palette texture cleanly");
                    }

                    Access::ReleaseDiagnosticScene(app);
                    const auto gpu_after = Access::HostGpuSnapshot(app);
                    Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                              gpu_after.textures.resident_slots + 2U ==
                                  gpu_before.textures.resident_slots,
                        "W12-5 cooked-level sandbox teardown releases all GPU meshes and textures cleanly");
                    measured_startup_texture_bytes = gpu_after.textures.resident_logical_bytes;
                    constexpr std::uint64_t kInitial8x8Bytes = 8ULL * 8ULL * 4ULL;
                    if (gpu_before.textures.resident_logical_bytes >=
                        measured_startup_texture_bytes + kInitial8x8Bytes)
                    {
                        measured_sandbox_hud_texture_bytes =
                            gpu_before.textures.resident_logical_bytes -
                            measured_startup_texture_bytes - kInitial8x8Bytes;
                    }
                }
            }
        }
    }

    // Part C: Compact Indexed8 binary .TDX (16x16, 256-entry CLUT) mounted from a
    //         synthetic ISO9660 disc through LevelTextureStore -> ExpandTextureStorageToRgba8.
    {
        const std::vector<std::byte> col_floor = MakeIsoWalkableFloorCol(40.0F, 0.0F);
        const std::vector<std::byte> vum_visual = MakeIsoVumWithVisualGeometry("IDX8.TDX");
        const std::array<IsoHogMember, 2U> cell_members{
            IsoHogMember{.name = "CELLA.VUM", .payload = vum_visual},
            IsoHogMember{.name = "FLOOR.COL", .payload = col_floor},
        };
        const std::vector<std::byte> cell_hog = MakeIsoMultiMemberHog(cell_members, 11U);
        const std::array<IsoHogMember, 1U> data_members{
            IsoHogMember{.name = "CELLA.HOG", .payload = cell_hog},
        };
        const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
        const std::vector<std::byte> pop_bytes = MakeIsoPopWithObjects();
        const std::vector<std::byte> tdx_indexed8 = MakeIsoIndexed8Tdx16x16();
        const std::array<IsoHogMember, 1U> tex_members{
            IsoHogMember{.name = "IDX8.TDX", .payload = tdx_indexed8},
        };
        const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
        const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});

        SyntheticIsoDir iso_root{
            .name = "",
            .files = {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = IsoBytes(
                        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = IsoBytes("synthetic boot placeholder"),
                },
            },
            .subdirs = {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs = {
                        SyntheticIsoDir{
                            .name = "MINSK",
                            .files = {
                                SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                                SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                                SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                                SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                            },
                            .subdirs = {},
                        },
                    },
                },
            },
        };

        const std::filesystem::path idx8_iso_path = work_dir / "synthetic_minsk_indexed8.iso";
        Check(WriteFixtureBytes(idx8_iso_path, BuildSyntheticIso9660Image(iso_root)),
            "W12-5 synthetic Indexed8 ISO9660 image writes to temp directory");

        omega::runtime::LaunchOptions start_opts{};
        start_opts.data_root = idx8_iso_path;
        start_opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(start_opts);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(started.has_value() && cfg.has_value(),
            "W12-5 Indexed8 ISO StartContent and config initialize cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(),
                "W12-5 OmegaApp --3d-sandbox boots from Indexed8 .TDX ISO9660 image");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                auto run1 = app.Run(1, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                auto frame = Access::CaptureCurrentFrame(app);
                Check(snap.has_value() &&
                          snap->uses_loaded_level_geometry &&
                          snap->environment_textured &&
                          snap->uses_loaded_level_texture &&
                          snap->loaded_level_texture_width == 16U &&
                          snap->loaded_level_texture_height == 16U &&
                          run1.has_value() && frame.has_value() &&
                          CountNonClearPixels(*frame) > 0U,
                    "W12-5 Indexed8 .TDX ISO sandbox expands 16x16 palette texture and renders non-clear frame");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W12-5 Indexed8 .TDX ISO sandbox teardown releases all GPU meshes and textures cleanly");
            }
        }
    }

    // Part D: Tight RenderTexturePoolConfig fail-soft fallback-to-checker when the
    //         loaded 256x256 texture (262,144 RGBA8 bytes) exceeds the pool byte budget,
    //         while the 16x16 procedural checker (1,024 bytes) and sandbox HUD still fit.
    Check(measured_sandbox_hud_texture_bytes > 0ULL,
        "W12-5 measured sandbox HUD logical texture bytes for tight-pool test");
    if (measured_sandbox_hud_texture_bytes > 0ULL)
    {
        omega::asset::CookedAssetPackage tight_pkg{};
        tight_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "levels/minsk/cell_0000",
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
        tight_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "textures/minsk/tex_large",
            .payload = MakeCookedIndexed8Texture(256U, 256U),
        });

        auto tight_scene = omega::runtime::LoadCookedSandboxSceneFromPackage(tight_pkg);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(tight_scene.has_value() && cfg.has_value(),
            "W12-5 tight-texture-pool cooked scene and config initialize cleanly");
        if (tight_scene && cfg)
        {
            tight_scene->staged_package = tight_pkg;
            omega::runtime::RenderTexturePoolConfig tight_tex_cfg{};
            constexpr std::uint64_t kChecker16x16Bytes = 16ULL * 16ULL * 4ULL;
            tight_tex_cfg.maximum_resident_logical_bytes =
                measured_startup_texture_bytes + measured_sandbox_hud_texture_bytes +
                kChecker16x16Bytes + 1024ULL;

            auto created = Access::CreateSandboxWithTextureConfig(std::move(*cfg), settings,
                omega::runtime::ContentStartupState{}, false, tight_tex_cfg,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                std::move(*tight_scene));
            Check(created.has_value(),
                "W12-5 tight RenderTexturePoolConfig fails soft to procedural checker instead of aborting boot");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                auto run1 = app.Run(1, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                auto frame = Access::CaptureCurrentFrame(app);
                Check(snap.has_value() &&
                          snap->uses_cooked_package_geometry &&
                          !snap->uses_loaded_level_texture &&
                          snap->loaded_level_texture_width == 0U &&
                          snap->loaded_level_texture_height == 0U &&
                          snap->environment_textured &&
                          run1.has_value() && frame.has_value() &&
                          CountNonClearPixels(*frame) > 0U,
                    "W12-5 tight RenderTexturePoolConfig reports uses_loaded_level_texture=false, environment_textured=true, and renders checker fallback");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W12-5 tight RenderTexturePoolConfig teardown releases all GPU meshes and both checker+HUD textures cleanly");
            }
        }
    }

    std::error_code rm_ec;
    std::filesystem::remove_all(work_dir, rm_ec);
}

[[nodiscard]] std::vector<std::byte> MakeIsoVumWithUnsupportedStcycl(
    const std::string_view first_name)
{
    constexpr std::uint32_t kNamesEnd = 132U;
    constexpr std::uint32_t kMaterialsEnd = 316U;
    constexpr std::uint32_t kPayloadA = 368U;
    constexpr std::uint32_t kPayloadB = 384U;
    constexpr std::uint32_t kFirstMaterial = kNamesEnd;
    constexpr std::uint32_t kSecondMaterial = kNamesEnd + 92U;
    constexpr std::uint32_t kMetadataT = kMaterialsEnd;
    constexpr std::uint32_t kMetadataQ = kMaterialsEnd + 16U;
    constexpr std::uint32_t kMetadataP = kMaterialsEnd + 32U;

    if (first_name.size() != 8U)
        return {};

    // Fill-mode STCYCL (CL=1, WL=2 -> WL > CL) returns DecodeErrorCode::UnsupportedVariant
    // from the provisional VUM visual decoder while keeping the container and material
    // catalog structurally valid.
    std::vector<std::byte> vif_bytes(48U, std::byte{0U});
    vif_bytes[0U] = std::byte{0x01U};
    vif_bytes[1U] = std::byte{0x02U};
    vif_bytes[2U] = std::byte{0x00U};
    vif_bytes[3U] = std::byte{0x01U};

    const std::uint32_t primary_end =
        kPayloadB + static_cast<std::uint32_t>(vif_bytes.size());
    std::vector<std::byte> bytes(primary_end + 16U, std::byte{0U});
    WriteIsoText(bytes, 0U, "VUMS");
    WriteFixtureU32(bytes, 4U, 2U);
    WriteFixtureU32(bytes, 12U, 3U);
    WriteFixtureU32(bytes, 16U, 1U);
    WriteFixtureU32(bytes, 20U, 2U);
    WriteFixtureU32(bytes, 24U, 2U);
    WriteFixtureU32(bytes, 28U, 1U);
    WriteFixtureU32(bytes, 80U, kNamesEnd);
    WriteFixtureU32(bytes, 84U, kMaterialsEnd);
    WriteFixtureU32(bytes, 88U, primary_end);
    WriteFixtureU32(bytes, 92U, kPayloadA);
    WriteFixtureU32(bytes, 96U, kPayloadB);
    WriteIsoText(bytes, 112U, first_name);
    WriteIsoText(bytes, 121U, "DETAIL.TDX");

    auto write_mtrl = [&](const std::size_t off,
                          const std::span<const std::uint32_t> name_indices) {
        constexpr std::uint32_t kInactive = 0xFFFFFFFFU;
        WriteIsoText(bytes, off, "MTRL");
        WriteFixtureU32(bytes, off + 68U, kInactive);
        WriteFixtureU32(bytes, off + 84U, kInactive);
        for (std::size_t slot = 0U; slot < 3U; ++slot)
        {
            WriteFixtureU32(bytes, off + 56U + slot * 4U,
                slot < name_indices.size() ? name_indices[slot] : kInactive);
            WriteFixtureU32(bytes, off + 72U + slot * 4U, kInactive);
        }
        if (name_indices.size() == 1U)
        {
            WriteFixtureU32(bytes, off + 72U, 2U);
        }
        else
        {
            WriteFixtureU32(bytes, off + 72U, 2U);
            WriteFixtureU32(bytes, off + 76U, 12U);
            WriteFixtureU32(bytes, off + 80U, 14U);
        }
        WriteFixtureU32(bytes, off + 88U, static_cast<std::uint32_t>(name_indices.size()));
    };
    constexpr std::array<std::uint32_t, 1U> kMtrl0{0U};
    constexpr std::array<std::uint32_t, 3U> kMtrl1{1U, 0U, 1U};
    write_mtrl(kFirstMaterial, kMtrl0);
    write_mtrl(kSecondMaterial, kMtrl1);

    WriteFixtureU32(bytes, kMetadataT + 8U, kMetadataQ);
    WriteFixtureU32(bytes, kMetadataQ + 4U, kPayloadA);
    WriteFixtureU32(bytes, kPayloadA + 4U, kPayloadB + 16U);
    WriteFixtureU32(bytes, kMetadataQ + 12U, primary_end - 16U);
    WriteFixtureU32(bytes, kMetadataP, primary_end - 12U);
    WriteFixtureU32(bytes, kMetadataP + 8U, primary_end - 8U);
    WriteFixtureU32(bytes, kMetadataP + 12U, primary_end - 4U);
    std::copy(vif_bytes.begin(), vif_bytes.end(),
        bytes.begin() + static_cast<std::ptrdiff_t>(kPayloadB));
    std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(primary_end), bytes.end(),
        std::byte{0xA5U});
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeIsoMultiCellPopWithObjects(
    const std::initializer_list<std::string_view> vum_names)
{
    std::vector<std::byte> bytes;
    AppendIsoU32(bytes, 70U);
    AppendIsoText(bytes, "TER:");
    AppendIsoU32(bytes, static_cast<std::uint32_t>(vum_names.size()));
    std::uint32_t observed_index = 10U;
    for (const std::string_view vum_name : vum_names)
    {
        AppendIsoU32(bytes, 4U);
        AppendIsoU32(bytes, observed_index);
        observed_index += 10U;
        AppendIsoText(bytes, vum_name);
        bytes.push_back(std::byte{0U});
        while ((bytes.size() % 4U) != 0U)
            bytes.push_back(std::byte{0U});
    }
    AppendIsoText(bytes, "GOB:");

    AppendIsoText(bytes, "NPC:");
    AppendIsoU32(bytes, 1U);
    {
        const std::size_t record_start = bytes.size();
        AppendIsoU32(bytes, 12U);
        AppendIsoU32(bytes, 0x2001U);
        AppendIsoText(bytes, "guard_b.mdl");
        bytes.push_back(std::byte{0U});
        while (((bytes.size() - record_start) % 4U) != 0U)
            bytes.push_back(std::byte{0U});
        AppendIsoU32(bytes, 0xFFFFFF00U);
        AppendIsoU32(bytes, 200U);
        AppendIsoU32(bytes, 100U);
        AppendIsoF32(bytes, 10.0F);
        AppendIsoF32(bytes, 18.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 1.0F);
    }

    AppendIsoText(bytes, "WPN:");
    AppendIsoU32(bytes, 0U);
    AppendIsoText(bytes, "NOD:");
    AppendIsoU32(bytes, 0U);
    AppendIsoText(bytes, "GEN:");
    AppendIsoU32(bytes, 0U);
    AppendIsoText(bytes, "BOX:");
    AppendIsoU32(bytes, 1U);
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeIsoSwizzledIndexed8Tdx32x32(
    const bool include_lower_planes = false)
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
    WriteFixtureU16(bytes, 0x00U, 5U);
    WriteFixtureU16(bytes, 0x02U, 1U);
    WriteFixtureU16(bytes, 0x04U, kWidth);
    WriteFixtureU16(bytes, 0x06U, kHeight);
    WriteFixtureU16(bytes, 0x08U, 8U);
    WriteFixtureU16(bytes, 0x0AU, 0x13U);
    WriteFixtureU16(bytes, 0x0CU, 2U);
    WriteFixtureU16(bytes, 0x0EU, 4U);
    WriteFixtureU16(bytes, 0x10U, 16U);
    WriteFixtureU16(bytes, 0x12U, 16U);
    WriteFixtureU16(bytes, 0x14U, 32U);
    WriteFixtureU16(bytes, 0x18U, 1U);
    WriteFixtureU16(bytes, 0x1AU, 4U);
    WriteFixtureU16(bytes, 0x22U, 1U);
    WriteFixtureU16(bytes, 0x24U, static_cast<std::uint16_t>(plane_count));
    WriteFixtureU16(bytes, 0x26U, 1U);
    WriteFixtureU16(bytes, 0x34U, static_cast<std::uint16_t>(kDescriptorBytes));
    WriteFixtureU16(bytes, 0x36U, 128U);
    WriteFixtureU32(bytes, 0x38U, kStride);

    std::vector<std::byte> block(kStride, std::byte{0U});
    WriteFixtureU32(block, 0x00U, 0x20U);
    WriteFixtureU32(block, 0x14U, 0x20U);
    WriteFixtureU32(block, 0x18U, kPrimaryBase);
    WriteFixtureU32(block, 0x1CU, kSecondaryBase);

    constexpr std::size_t kPrimaryObj = kPrimaryBase + 0x20U;
    WriteFixtureU32(block, kPrimaryObj + 0x04U, 0x00U << 24U);
    WriteFixtureU32(block, kPrimaryObj + 0x20U, kUploadWidth);
    WriteFixtureU32(block, kPrimaryObj + 0x24U, kUploadHeight);
    WriteFixtureU32(block, kPrimaryObj + 0x40U, kPrimaryBytes / 4U);
    WriteFixtureU32(block, kPrimaryObj + 0x54U, 0U);

    // analysis/formats/TDX.md, "Block storage": source-order primary objects
    // and their unique data targets. Exact halves are a project diagnostic
    // rendering rule, not a claim about retail mip semantics. Zero-filled
    // Packed32 transfers select palette entry zero at both lower levels.
    if (include_lower_planes)
    {
        std::uint32_t data_offset = kPrimaryBytes;
        for (std::uint32_t index = 1U; index < plane_count; ++index)
        {
            const std::uint32_t extent = kUploadWidth >> index;
            const std::uint32_t relative_object = 0x20U + index * 128U;
            const std::size_t object = kPrimaryBase + relative_object;
            WriteFixtureU32(block, index * 4U, relative_object);
            WriteFixtureU32(block, object + 0x04U, 0U);
            WriteFixtureU32(block, object + 0x20U, extent);
            WriteFixtureU32(block, object + 0x24U, extent);
            WriteFixtureU32(block, object + 0x40U, extent * extent);
            WriteFixtureU32(block, object + 0x54U, data_offset);
            data_offset += extent * extent * 4U;
        }
    }

    constexpr std::size_t kPaletteObj = kSecondaryBase + 0x20U;
    WriteFixtureU32(block, kPaletteObj + 0x04U, 0U);
    WriteFixtureU32(block, kPaletteObj + 0x20U, 16U);
    WriteFixtureU32(block, kPaletteObj + 0x24U, 16U);
    WriteFixtureU32(block, kPaletteObj + 0x40U, 256U);
    WriteFixtureU32(block, kPaletteObj + 0x54U, 0U);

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

[[nodiscard]] std::vector<std::byte> MakeIsoSwizzledIndexed4Tdx32x32()
{
    constexpr std::uint16_t kWidth = 32U;
    constexpr std::uint16_t kHeight = 32U;
    constexpr std::uint32_t kUploadWidth = 16U;
    constexpr std::uint32_t kUploadHeight = 8U;
    constexpr std::uint32_t kDescriptorBytes = 128U;
    constexpr std::uint32_t kPrimaryBase = 0xA0U;
    constexpr std::uint32_t kSecondaryBase = 0x20U;
    constexpr std::uint32_t kPaletteTarget = kSecondaryBase + kDescriptorBytes + 128U;
    constexpr std::uint32_t kPrimaryStart = kPrimaryBase + kDescriptorBytes + 0x400U;
    constexpr std::uint32_t kPrimaryBytes = kUploadWidth * kUploadHeight * 4U;
    constexpr std::uint32_t kStride = kPrimaryStart + kPrimaryBytes;

    std::vector<std::byte> bytes(64U, std::byte{0U});
    WriteFixtureU16(bytes, 0x00U, 5U);
    WriteFixtureU16(bytes, 0x02U, 1U);
    WriteFixtureU16(bytes, 0x04U, kWidth);
    WriteFixtureU16(bytes, 0x06U, kHeight);
    WriteFixtureU16(bytes, 0x08U, 4U);
    WriteFixtureU16(bytes, 0x0AU, 0x14U);
    WriteFixtureU16(bytes, 0x0CU, 2U);
    WriteFixtureU16(bytes, 0x0EU, 2U);
    WriteFixtureU16(bytes, 0x10U, 8U);
    WriteFixtureU16(bytes, 0x12U, 2U);
    WriteFixtureU16(bytes, 0x14U, 32U);
    WriteFixtureU16(bytes, 0x18U, 1U);
    WriteFixtureU16(bytes, 0x1AU, 4U);
    WriteFixtureU16(bytes, 0x22U, 1U);
    WriteFixtureU16(bytes, 0x24U, 1U);
    WriteFixtureU16(bytes, 0x26U, 1U);
    WriteFixtureU16(bytes, 0x34U, static_cast<std::uint16_t>(kDescriptorBytes));
    WriteFixtureU16(bytes, 0x36U, 128U);
    WriteFixtureU32(bytes, 0x38U, kStride);

    std::vector<std::byte> block(kStride, std::byte{0U});
    WriteFixtureU32(block, 0x00U, 0x20U);
    WriteFixtureU32(block, 0x14U, 0x20U);
    WriteFixtureU32(block, 0x18U, kPrimaryBase);
    WriteFixtureU32(block, 0x1CU, kSecondaryBase);

    constexpr std::size_t kPrimaryObj = kPrimaryBase + 0x20U;
    WriteFixtureU32(block, kPrimaryObj + 0x04U, 0x00U << 24U);
    WriteFixtureU32(block, kPrimaryObj + 0x20U, kUploadWidth);
    WriteFixtureU32(block, kPrimaryObj + 0x24U, kUploadHeight);
    WriteFixtureU32(block, kPrimaryObj + 0x40U, kPrimaryBytes / 4U);
    WriteFixtureU32(block, kPrimaryObj + 0x54U, 0U);

    constexpr std::size_t kPaletteObj = kSecondaryBase + 0x20U;
    WriteFixtureU32(block, kPaletteObj + 0x04U, 0U);
    WriteFixtureU32(block, kPaletteObj + 0x20U, 8U);
    WriteFixtureU32(block, kPaletteObj + 0x24U, 2U);
    WriteFixtureU32(block, kPaletteObj + 0x40U, 16U);
    WriteFixtureU32(block, kPaletteObj + 0x54U, 0U);

    for (std::uint32_t entry = 0U; entry < 16U; ++entry)
    {
        const std::size_t off = kPaletteTarget + static_cast<std::size_t>(entry) * 4U;
        block[off + 0U] = static_cast<std::byte>(static_cast<std::uint8_t>((40U + entry * 13U) & 0xFFU));
        block[off + 1U] = static_cast<std::byte>(static_cast<std::uint8_t>((220U - entry * 9U) & 0xFFU));
        block[off + 2U] = static_cast<std::byte>(static_cast<std::uint8_t>((72U + entry * 11U) & 0xFFU));
        block[off + 3U] = std::byte{0x80U};
    }

    std::vector<std::byte> gs_mem(8192U, std::byte{0U});
    for (std::uint32_t y = 0U; y < kHeight; ++y)
    {
        for (std::uint32_t x = 0U; x < kWidth; ++x)
        {
            const auto nibble_addr = omega::retail::GsPsmt4NibbleAddress(0U, 2U, x, y);
            const std::size_t byte_addr =
                nibble_addr ? static_cast<std::size_t>(*nibble_addr >> 1U) : gs_mem.size();
            if (nibble_addr && byte_addr < gs_mem.size())
            {
                const std::uint8_t nibble =
                    static_cast<std::uint8_t>((x * 3U + y * 5U) & 0x0FU);
                std::uint8_t current = std::to_integer<std::uint8_t>(gs_mem[byte_addr]);
                if ((*nibble_addr & 1U) == 0U)
                    current = static_cast<std::uint8_t>((current & 0xF0U) | nibble);
                else
                    current = static_cast<std::uint8_t>((current & 0x0FU) | (nibble << 4U));
                gs_mem[byte_addr] = std::byte{current};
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

void TestWave13AllCellBatchingAndPsmct32IsoTextures(
    const omega::runtime::RuntimeSettings& settings)
{
    // 26. Wave 13-3 end-to-end GPU tests:
    //     (1) 45-cell walkable level (> kMaximumSandboxEnvironmentMeshes=40) merges all
    //         45 cells into <= 40 world-space static batches, renders live on D3D12, and
    //         tears down with zero GPU leaks.
    //     (2) Synthetic ISO9660 with PS2 GS PSMCT32-swizzled Indexed8+Packed32 &
    //         Indexed4+Packed32 .TDX textures plus mixed valid/UnsupportedVariant VUM
    //         cells streams both real textures and reports honest diagnostic VUM counts.
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-w13-3-batch-psmct32-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(work_dir, dir_ec);
    Check(!dir_ec, "W13-3 temp directory creates cleanly");
    if (dir_ec)
        return;

    // Test 1: 45-Cell All-Cells World-Space Batching (9x5 walkable tile grid).
    {
        omega::asset::CookedAssetPackage pkg{};
        constexpr std::uint32_t kCols = 9U;
        constexpr std::uint32_t kRows = 5U;
        constexpr float kTileSize = 10.0F;
        for (std::uint32_t r = 0U; r < kRows; ++r)
        {
            for (std::uint32_t c = 0U; c < kCols; ++c)
            {
                const std::uint32_t idx = r * kCols + c;
                const float x0 = (static_cast<float>(c) - 4.5F) * kTileSize;
                const float x1 = x0 + kTileSize;
                const float y0 = (static_cast<float>(r) - 2.5F) * kTileSize;
                const float y1 = y0 + kTileSize;
                pkg.chunks.push_back(omega::asset::CookedAssetChunk{
                    .key = "levels/batch45/cell_" + std::to_string(idx),
                    .payload = omega::asset::SpatialMeshIR{
                        .vertices = {
                            {.x = x0, .y = y0, .z = 0.0F},
                            {.x = x1, .y = y0, .z = 0.0F},
                            {.x = x1, .y = y1, .z = 0.0F},
                            {.x = x0, .y = y1, .z = 0.0F},
                        },
                        .triangles = {
                            {.vertex_indices = {0U, 1U, 2U}},
                            {.vertex_indices = {0U, 2U, 3U}},
                        },
                    },
                });
            }
        }

        auto cooked_scene = omega::runtime::LoadCookedSandboxSceneFromPackage(pkg);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(cooked_scene.has_value() && cfg.has_value(),
            "W13-3 45-cell cooked sandbox scene and config initialize cleanly");
        if (cooked_scene && cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                false, std::nullopt, std::move(*cooked_scene));
            Check(created.has_value(),
                "W13-3 OmegaApp --3d-sandbox boots 45-cell walkable level via static batching");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() &&
                          snap->uses_loaded_level_geometry &&
                          snap->uses_cooked_package_geometry &&
                          snap->loaded_level_cell_count == 45U &&
                          snap->loaded_level_rendered_cell_count == 45U &&
                          snap->level_mesh_count > 0U &&
                          snap->level_mesh_count <= 40U &&
                          snap->collision_triangle_count == 90U &&
                          snap->loaded_level_texture_count == 0U &&
                          snap->player_state.grounded,
                    "W13-3 45-cell level batches all 45 cells into <= 40 GPU meshes with full collision");

                auto run2 = app.Run(2, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                auto stepped = app.StepSandbox3D({.move_forward = 1.0F}, 1.0F / 60.0F);
                auto frame = Access::CaptureCurrentFrame(app);
                Check(run2.has_value() && run2->rendered_frames == 2 &&
                          stepped.has_value() && frame.has_value() && !frame->empty() &&
                          CountNonClearPixels(*frame) > 0U,
                    "W13-3 45-cell batched level renders non-clear D3D12 frame and steps cleanly");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W13-3 45-cell batched level teardown releases all batched GPU meshes and textures cleanly");
            }
        }
    }

    // Test 2: Synthetic ISO9660 with PS2 GS PSMCT32-swizzled Indexed8+Packed32 &
    //         Indexed4+Packed32 .TDX textures + mixed valid/UnsupportedVariant VUM cells.
    {
        const std::vector<std::byte> col0 = MakeIsoWalkableFloorCol(40.0F, 0.0F);
        const std::vector<std::byte> col1 = MakeIsoWalkableFloorCol(30.0F, 0.0F);
        const std::vector<std::byte> vum0_valid = MakeIsoVumWithVisualGeometry("SWZ8.TDX");
        const std::vector<std::byte> vum1_unsp = MakeIsoVumWithUnsupportedStcycl("SWZ4.TDX");

        const std::array<IsoHogMember, 2U> cell0_members{
            IsoHogMember{.name = "CELL0.VUM", .payload = vum0_valid},
            IsoHogMember{.name = "FLOOR0.COL", .payload = col0},
        };
        const std::array<IsoHogMember, 2U> cell1_members{
            IsoHogMember{.name = "CELL1.VUM", .payload = vum1_unsp},
            IsoHogMember{.name = "FLOOR1.COL", .payload = col1},
        };
        const std::vector<std::byte> cell0_hog = MakeIsoMultiMemberHog(cell0_members, 11U);
        const std::vector<std::byte> cell1_hog = MakeIsoMultiMemberHog(cell1_members, 11U);
        const std::array<IsoHogMember, 2U> data_members{
            IsoHogMember{.name = "CELL0.HOG", .payload = cell0_hog},
            IsoHogMember{.name = "CELL1.HOG", .payload = cell1_hog},
        };
        const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
        const std::vector<std::byte> pop_bytes =
            MakeIsoMultiCellPopWithObjects({"CELL0.VUM", "CELL1.VUM"});

        const std::vector<std::byte> tdx_idx8_swz = MakeIsoSwizzledIndexed8Tdx32x32();
        const std::vector<std::byte> tdx_idx4_swz = MakeIsoSwizzledIndexed4Tdx32x32();
        const std::array<IsoHogMember, 2U> tex_members{
            IsoHogMember{.name = "SWZ8.TDX", .payload = tdx_idx8_swz},
            IsoHogMember{.name = "SWZ4.TDX", .payload = tdx_idx4_swz},
        };
        const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
        const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});

        SyntheticIsoDir iso_root{
            .name = "",
            .files = {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = IsoBytes(
                        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = IsoBytes("synthetic boot placeholder"),
                },
            },
            .subdirs = {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs = {
                        SyntheticIsoDir{
                            .name = "MINSK",
                            .files = {
                                SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                                SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                                SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                                SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                            },
                            .subdirs = {},
                        },
                    },
                },
            },
        };

        const std::filesystem::path iso_path = work_dir / "synthetic_minsk_psmct32.iso";
        Check(WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)),
            "W13-3 PSMCT32 synthetic ISO9660 image writes to temp directory");

        omega::runtime::LaunchOptions start_opts{};
        start_opts.data_root = iso_path;
        start_opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(start_opts);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(started.has_value() && cfg.has_value(),
            "W13-3 PSMCT32 ISO StartContent and config initialize cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(),
                "W13-3 OmegaApp --3d-sandbox boots from PSMCT32-swizzled ISO9660 image");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() &&
                          snap->uses_loaded_level_geometry &&
                          snap->loaded_level_cell_count == 2U &&
                          snap->loaded_level_rendered_cell_count == 2U &&
                          snap->loaded_level_shared_cell_count == 2U &&
                          snap->level_mesh_count == 2U &&
                          snap->environment_textured &&
                          snap->uses_loaded_level_texture &&
                          snap->loaded_level_texture_count == 2U &&
                          snap->loaded_level_texture_width == 32U &&
                          snap->loaded_level_texture_height == 32U &&
                          snap->provisional_visual_total_cells == 2U &&
                          snap->provisional_visual_decoded_cells == 1U &&
                          snap->provisional_visual_mesh_count >= 1U,
                    "W13-3 PSMCT32 ISO sandbox streams both 32x32 Indexed8+Indexed4 swizzled textures and decodes 1/2 mixed VUM cells");

                auto run2 = app.Run(2, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                const auto& draw_list = Access::ActiveMeshDrawList(app);
                const auto cmds = draw_list.commands();
                Check(cmds.size() >= 2U &&
                          cmds[0U].texture.valid() &&
                          cmds[1U].texture.valid() &&
                          cmds[0U].texture != cmds[1U].texture,
                    "W13-3 multi-texture sandbox binds distinct uploaded PS2 GS textures across environment cells");

                auto stepped = app.StepSandbox3D({.move_forward = 1.0F}, 1.0F / 60.0F);
                const auto& draw_list_after_step = Access::ActiveMeshDrawList(app);
                const auto cmds_after = draw_list_after_step.commands();
                auto frame = Access::CaptureCurrentFrame(app);
                Check(run2.has_value() && run2->rendered_frames == 2 &&
                          stepped.has_value() &&
                          cmds_after.size() >= 2U &&
                          cmds_after[0U].texture.valid() &&
                          cmds_after[1U].texture.valid() &&
                          cmds_after[0U].texture != cmds_after[1U].texture &&
                          frame.has_value() && !frame->empty() &&
                          CountNonClearPixels(*frame) > 0U,
                    "W13-3 PSMCT32 ISO sandbox preserves multi-texture draw bindings across steps and renders non-clear D3D12 frame");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 3U ==
                              gpu_before.textures.resident_slots,
                    "W13-3 PSMCT32 ISO sandbox teardown releases all GPU meshes, both level textures, and HUD texture cleanly");
            }
        }
    }

    // Test 3: Multi-texture (>= 2 textures) ReloadCookedSandboxPackage zero-leak GPU texture
    //         swap (2 -> 2 and 2 -> 1), plus measuring exact startup + HUD logical bytes for Test 4.
    std::uint64_t w13_startup_texture_bytes = 0ULL;
    std::uint64_t w13_hud_texture_bytes = 0ULL;
    {
        omega::asset::CookedAssetPackage multi_pkg{};
        multi_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "levels/multi/cell_0000",
            .payload = omega::asset::SpatialMeshIR{
                .vertices = {
                    {.x = -40.0F, .y = -40.0F, .z = 0.0F},
                    {.x = 0.0F, .y = -40.0F, .z = 0.0F},
                    {.x = 0.0F, .y = 40.0F, .z = 0.0F},
                    {.x = -40.0F, .y = 40.0F, .z = 0.0F},
                },
                .triangles = {
                    {.vertex_indices = {0U, 1U, 2U}},
                    {.vertex_indices = {0U, 2U, 3U}},
                },
            },
        });
        multi_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "levels/multi/cell_0001",
            .payload = omega::asset::SpatialMeshIR{
                .vertices = {
                    {.x = 0.0F, .y = -40.0F, .z = 0.0F},
                    {.x = 40.0F, .y = -40.0F, .z = 0.0F},
                    {.x = 40.0F, .y = 40.0F, .z = 0.0F},
                    {.x = 0.0F, .y = 40.0F, .z = 0.0F},
                },
                .triangles = {
                    {.vertex_indices = {0U, 1U, 2U}},
                    {.vertex_indices = {0U, 2U, 3U}},
                },
            },
        });
        multi_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "textures/multi/tex_0000",
            .payload = MakeCookedPacked24Texture(8U, 8U, 180U),
        });
        multi_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "textures/multi/tex_0001",
            .payload = MakeCookedIndexed8Texture(16U, 16U),
        });

        auto multi_scene = omega::runtime::LoadCookedSandboxSceneFromPackage(multi_pkg);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(multi_scene.has_value() && cfg.has_value(),
            "W13-3 multi-texture cooked sandbox scene and config initialize cleanly");
        if (multi_scene && cfg)
        {
            multi_scene->staged_package = multi_pkg;
            const std::filesystem::path reload_path = work_dir / "multi_tex_reload.oocook";
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                false, std::nullopt, std::move(*multi_scene), reload_path);
            Check(created.has_value(),
                "W13-3 OmegaApp --3d-sandbox boots from 2-texture cooked package");
            if (created)
            {
                auto app = std::move(*created);
                Access::SetFrontEndMode(app, omega::app::FrontEndMode::DiagnosticPlay);
                const auto gpu_boot = Access::HostGpuSnapshot(app);
                const auto snap_boot = app.sandbox_3d_snapshot();
                const auto& dl_boot = Access::ActiveMeshDrawList(app);
                const auto cmds_boot = dl_boot.commands();
                Check(snap_boot.has_value() &&
                          snap_boot->uses_loaded_level_texture &&
                          snap_boot->loaded_level_texture_count == 2U &&
                          snap_boot->loaded_level_texture_width == 8U &&
                          snap_boot->loaded_level_texture_height == 8U &&
                          snap_boot->hud_active &&
                          cmds_boot.size() >= 2U &&
                          cmds_boot[0U].texture.valid() &&
                          cmds_boot[1U].texture.valid() &&
                          cmds_boot[0U].texture != cmds_boot[1U].texture,
                    "W13-3 2-texture cooked sandbox binds both distinct textures and active HUD");

                // Reload 2 -> 2: update both textures in-place without leaking GPU slots.
                multi_pkg.chunks[2U].payload = MakeCookedPacked24Texture(16U, 16U, 96U);
                multi_pkg.chunks[3U].payload = MakeCookedIndexed8Texture(16U, 8U);
                const auto written_2to2 =
                    omega::asset::WriteCookedPackageAtomic(reload_path, multi_pkg);
                Check(written_2to2.has_value(),
                    "W13-3 2->2 multi-texture cooked package writes atomically");
                if (written_2to2)
                {
                    const auto reloaded = app.ReloadCookedSandboxPackage();
                    const auto gpu_2to2 = Access::HostGpuSnapshot(app);
                    const auto snap_2to2 = app.sandbox_3d_snapshot();
                    const auto& dl_2to2 = Access::ActiveMeshDrawList(app);
                    const auto cmds_2to2 = dl_2to2.commands();
                    Check(reloaded.has_value() && snap_2to2.has_value() &&
                              snap_2to2->cooked_reload_count == 1U &&
                              snap_2to2->loaded_level_texture_count == 2U &&
                              snap_2to2->loaded_level_texture_width == 16U &&
                              snap_2to2->loaded_level_texture_height == 16U &&
                              snap_2to2->hud_active &&
                              gpu_2to2.textures.resident_slots == gpu_boot.textures.resident_slots &&
                              cmds_2to2.size() >= 2U &&
                              cmds_2to2[0U].texture.valid() &&
                              cmds_2to2[1U].texture.valid() &&
                              cmds_2to2[0U].texture != cmds_2to2[1U].texture,
                        "W13-3 ReloadCookedSandboxPackage 2->2 swaps both textures with zero GPU slot leaks");
                }

                // Reload 2 -> 1: drop second texture and verify its GPU slot is cleanly released.
                multi_pkg.chunks.pop_back();
                multi_pkg.chunks[2U].payload = MakeCookedPacked24Texture(8U, 8U, 64U);
                const auto written_2to1 =
                    omega::asset::WriteCookedPackageAtomic(reload_path, multi_pkg);
                Check(written_2to1.has_value(),
                    "W13-3 2->1 multi-texture cooked package writes atomically");
                std::uint64_t resident_bytes_2to1 = 0ULL;
                std::uint32_t resident_slots_2to1 = 0U;
                if (written_2to1)
                {
                    const auto reloaded = app.ReloadCookedSandboxPackage();
                    const auto gpu_2to1 = Access::HostGpuSnapshot(app);
                    const auto snap_2to1 = app.sandbox_3d_snapshot();
                    const auto& dl_2to1 = Access::ActiveMeshDrawList(app);
                    const auto cmds_2to1 = dl_2to1.commands();
                    resident_bytes_2to1 = gpu_2to1.textures.resident_logical_bytes;
                    resident_slots_2to1 =
                        static_cast<std::uint32_t>(gpu_2to1.textures.resident_slots);
                    Check(reloaded.has_value() && snap_2to1.has_value() &&
                              snap_2to1->cooked_reload_count == 2U &&
                              snap_2to1->loaded_level_texture_count == 1U &&
                              snap_2to1->loaded_level_texture_width == 8U &&
                              snap_2to1->loaded_level_texture_height == 8U &&
                              snap_2to1->hud_active &&
                              gpu_2to1.textures.resident_slots + 1U ==
                                  gpu_boot.textures.resident_slots &&
                              cmds_2to1.size() >= 2U &&
                              cmds_2to1[0U].texture.valid() &&
                              cmds_2to1[0U].texture == cmds_2to1[1U].texture,
                        "W13-3 ReloadCookedSandboxPackage 2->1 releases dropped extra texture slot cleanly with zero leaks");
                }

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          resident_slots_2to1 >= 2U &&
                          gpu_after.textures.resident_slots + 2U == resident_slots_2to1,
                    "W13-3 multi-texture reload sandbox teardown releases all remaining GPU meshes and textures cleanly");
                w13_startup_texture_bytes = gpu_after.textures.resident_logical_bytes;
                constexpr std::uint64_t kReloaded8x8Bytes = 8ULL * 8ULL * 4ULL;
                if (resident_bytes_2to1 >= w13_startup_texture_bytes + kReloaded8x8Bytes)
                {
                    w13_hud_texture_bytes =
                        resident_bytes_2to1 - w13_startup_texture_bytes - kReloaded8x8Bytes;
                }
            }
        }
    }

    // Test 4: Tight byte-budget multi-texture HUD preservation (BLOCKING #3 proof).
    //         tex0 (32x32 = 4,096 B) fits alongside the mandatory 448x64 HUD (114,688 B),
    //         while tex1 (128x128 = 65,536 B) would have left < 114,688 B for the HUD if
    //         uploaded before it. Because HUD is pre-allocated first, boot succeeds cleanly
    //         with HUD active and tex1 failing soft!
    Check(w13_hud_texture_bytes == 448ULL * 64ULL * 4ULL,
        "W13-3 measured mandatory HUD logical bytes equal 448x64x4 (114,688 B)");
    if (w13_hud_texture_bytes > 0ULL)
    {
        omega::asset::CookedAssetPackage tight_multi_pkg{};
        tight_multi_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "levels/tight_multi/cell_0000",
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
        tight_multi_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "textures/tight_multi/tex_0000",
            .payload = MakeCookedIndexed8Texture(32U, 32U),
        });
        tight_multi_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "textures/tight_multi/tex_0001",
            .payload = MakeCookedIndexed8Texture(128U, 128U),
        });

        auto tight_multi_scene =
            omega::runtime::LoadCookedSandboxSceneFromPackage(tight_multi_pkg);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(tight_multi_scene.has_value() && cfg.has_value(),
            "W13-3 tight-budget multi-texture cooked scene and config initialize cleanly");
        if (tight_multi_scene && cfg)
        {
            tight_multi_scene->staged_package = tight_multi_pkg;
            omega::runtime::RenderTexturePoolConfig tight_tex_cfg{};
            constexpr std::uint64_t kTex0Bytes = 32ULL * 32ULL * 4ULL;   // 4,096 B
            constexpr std::uint64_t kHeadroomBytes = 32'768ULL;          // < tex1 (65,536 B)
            // Total budget above startup = HUD (114,688) + tex0 (4,096) + 32,768 = 151,552 B:
            // tex0 + tex1 alone (69,632 B) would leave only 81,920 B < 114,688 B for HUD!
            tight_tex_cfg.maximum_resident_logical_bytes =
                w13_startup_texture_bytes + w13_hud_texture_bytes + kTex0Bytes + kHeadroomBytes;

            auto created = Access::CreateSandboxWithTextureConfig(std::move(*cfg), settings,
                omega::runtime::ContentStartupState{}, false, tight_tex_cfg,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                std::move(*tight_multi_scene));
            Check(created.has_value(),
                "W13-3 tight-budget multi-texture boot preserves mandatory HUD and fails soft on extra tex1");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                auto run1 = app.Run(1, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                auto frame = Access::CaptureCurrentFrame(app);
                Check(snap.has_value() &&
                          snap->uses_cooked_package_geometry &&
                          snap->hud_active &&
                          snap->uses_loaded_level_texture &&
                          snap->loaded_level_texture_count == 1U &&
                          snap->loaded_level_texture_width == 32U &&
                          snap->loaded_level_texture_height == 32U &&
                          run1.has_value() && frame.has_value() &&
                          CountNonClearPixels(*frame) > 0U,
                    "W13-3 tight-budget multi-texture sandbox keeps HUD active, retains 32x32 tex0, drops oversized tex1, and renders non-clear frame");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W13-3 tight-budget multi-texture teardown releases all GPU meshes and both tex0+HUD textures cleanly");
            }
        }
    }

    std::error_code rm_ec;
    std::filesystem::remove_all(work_dir, rm_ec);
}

[[nodiscard]] std::vector<std::byte> MakeIsoVumMaterialMatchedUsn1(
    const std::string_view matched_tex_name,
    const float min_x, const float max_x,
    const float min_y, const float max_y)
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

    // Leading 16-byte DMA end-tag sentinel {0x70000000, 0, 0, 0}, followed at +16
    // by a USN=1 V4-32/V3-16/V3-8/V2-16 quad batch terminated by 0x4C43534D (MSCL).
    std::vector<std::byte> final_payload;
    AppendIsoU32(final_payload, 0x70000000U);
    AppendIsoU32(final_payload, 0U);
    AppendIsoU32(final_payload, 0U);
    AppendIsoU32(final_payload, 0U);

    // V4-32 anchors (cmd 0x6C, num=2, imm=0).
    append_vif_code(final_payload, 0x6CU, 2U, 0U);
    AppendIsoF32(final_payload, min_x);
    AppendIsoF32(final_payload, min_y);
    AppendIsoF32(final_payload, 0.0F);
    AppendIsoF32(final_payload, 1.0F);
    AppendIsoF32(final_payload, max_x);
    AppendIsoF32(final_payload, max_y);
    AppendIsoF32(final_payload, 1.0F);
    AppendIsoF32(final_payload, 1.0F);

    // V3-16 positions with USN=1 (cmd 0x69, num=4, imm=0x4000).
    // Reconstructs to a +Z-up quad spanning [min_x, max_x] x [min_y, max_y] at z = 0.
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

    // V3-8 colors with USN=1 (cmd 0x6A, num=4, imm=0x4000).
    append_vif_code(final_payload, 0x6AU, kVertexCount, 0x4000U);
    for (std::uint8_t i = 0U; i < kVertexCount; ++i)
    {
        final_payload.push_back(std::byte{255U});
        final_payload.push_back(std::byte{255U});
        final_payload.push_back(std::byte{255U});
    }
    pad_to(final_payload, 4U);

    // V2-16 UVs with USN=1 (cmd 0x65, num=4, imm=0x4000).
    append_vif_code(final_payload, 0x65U, kVertexCount, 0x4000U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 4096U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 4096U);
    append_u16(final_payload, 4096U);
    append_u16(final_payload, 4096U);

    // Deferred MSCL batch terminator (0x4C43534D).
    AppendIsoU32(final_payload, 0x4C43534DU);
    pad_to(final_payload, 16U);
    final_payload.resize(final_payload.size() + 16U, std::byte{0U});

    const std::uint32_t primary_end =
        payload_b + static_cast<std::uint32_t>(final_payload.size());
    std::vector<std::byte> bytes(primary_end + 16U, std::byte{0U});
    WriteIsoText(bytes, 0U, "VUMS");
    WriteFixtureU32(bytes, 4U, 2U);
    WriteFixtureU32(bytes, 12U, 3U);
    WriteFixtureU32(bytes, 16U, 1U);
    WriteFixtureU32(bytes, 20U, 2U);
    WriteFixtureU32(bytes, 24U, 2U);
    WriteFixtureU32(bytes, 28U, 1U);
    WriteFixtureU32(bytes, 80U, names_end);
    WriteFixtureU32(bytes, 84U, materials_end);
    WriteFixtureU32(bytes, 88U, primary_end);
    WriteFixtureU32(bytes, 92U, payload_a);
    WriteFixtureU32(bytes, 96U, payload_b);
    WriteIsoText(bytes, 112U, kUnusedName);
    WriteIsoText(bytes, 112U + kUnusedName.size() + 1U, matched_tex_name);

    auto write_single_mtrl = [&](const std::size_t off, const std::uint32_t name_idx) {
        constexpr std::uint32_t kInactive = 0xFFFFFFFFU;
        WriteIsoText(bytes, off, "MTRL");
        WriteFixtureU32(bytes, off + 56U, name_idx);
        WriteFixtureU32(bytes, off + 60U, kInactive);
        WriteFixtureU32(bytes, off + 64U, kInactive);
        WriteFixtureU32(bytes, off + 68U, kInactive);
        WriteFixtureU32(bytes, off + 72U, 2U);
        WriteFixtureU32(bytes, off + 76U, kInactive);
        WriteFixtureU32(bytes, off + 80U, kInactive);
        WriteFixtureU32(bytes, off + 84U, kInactive);
        WriteFixtureU32(bytes, off + 88U, 1U);
    };
    // MTRL[0] -> UNUSED.TGA (unmatched); MTRL[1] -> matched_tex_name (TEX_A.TGA / TEX_B.TGA).
    write_single_mtrl(first_material, 0U);
    write_single_mtrl(second_material, 1U);

    // T record targets metadata_q (word 2) and selects MTRL[1] (word 3).
    WriteFixtureU32(bytes, metadata_t + 8U, metadata_q);
    WriteFixtureU32(bytes, metadata_t + 12U, 1U);
    WriteFixtureU32(bytes, metadata_q + 4U, payload_a);
    WriteFixtureU32(bytes, payload_a + 4U, payload_b + 16U);
    WriteFixtureU32(bytes, metadata_q + 12U, primary_end - 16U);
    WriteFixtureU32(bytes, metadata_p, primary_end - 12U);
    WriteFixtureU32(bytes, metadata_p + 8U, primary_end - 8U);
    WriteFixtureU32(bytes, metadata_p + 12U, primary_end - 4U);
    std::copy(final_payload.begin(), final_payload.end(),
        bytes.begin() + static_cast<std::ptrdiff_t>(payload_b));
    std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(primary_end), bytes.end(),
        std::byte{0xA5U});
    return bytes;
}

// Exercise the same mounted inspector and persistence path as a real launch.
// No profile or character is confirmed in this private test database.
void TestMountedInspectionBookmark(const omega::runtime::RuntimeSettings& settings,
    const omega::runtime::LaunchOptions& options, const std::filesystem::path& save_dir)
{
    auto storage = omega::app::NativePersistence::Bootstrap(save_dir);
    auto config = omega::runtime::ParseConfigText("");
    auto content = omega::runtime::StartContent(options);
    Check(storage && config && content, "inspection bookmark fixture starts");
    if (!storage || !config || !content)
        return;
    auto created = Access::CreateSandbox(std::move(*config), settings,
        std::move(*content), false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::nullopt, std::nullopt,
        std::make_unique<omega::app::NativePersistence>(std::move(*storage)));
    Check(created.has_value(), "mounted bookmark application initializes");
    if (!created)
        return;
    auto& app = *created;
    auto* const db = Access::PersistenceDatabase(app);
    Check(db && app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay),
        "mounted bookmark application starts in the sandbox");
    if (!db)
        return;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const auto frame = [&](const int milliseconds = 0) {
        Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(milliseconds));
        Check(app.Run(1).has_value(), "inspection bookmark input frame succeeds");
        return app.sandbox_3d_snapshot();
    };
    const auto tap = [&](const SDL_Scancode key) {
        Check(PushKey(key, true) && PushKey(key, false), "bookmark key tap enqueues");
        return frame();
    };
    const auto info = tap(SDL_SCANCODE_F11);
    const auto initial = db->generation();
    const auto missing = tap(SDL_SCANCODE_F7);
    Check(info && missing && info->hud_text.find("F6 SAVE F7 LOAD") != std::string::npos &&
              missing->hud_text.find("NO VIEW") != std::string::npos &&
              info->active_camera_eye == missing->active_camera_eye && db->generation() == initial,
        "an empty level bookmark leaves the camera and database alone");
    const auto missing_browser = tap(SDL_SCANCODE_RIGHTBRACKET);
    const auto missing_resume = tap(SDL_SCANCODE_F7);
    Check(missing_browser && missing_resume && missing_browser->level_browser_open &&
              missing_resume->level_browser_open && missing_resume->level_details_open &&
              missing_resume->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
              missing_resume->active_camera_eye == missing_browser->active_camera_eye &&
              missing_resume->active_level_code == "MINSK" &&
              missing_resume->level_switch_count == missing_browser->level_switch_count &&
              missing_resume->checkpoint_restore_count == 0U && db->generation() == initial,
        "browser F7 with no saved view keeps MINSK paused and does not deploy or write");
    (void)tap(SDL_SCANCODE_F1);
    const auto saved = tap(SDL_SCANCODE_F6);
    Check(saved && saved->hud_text.find("VIEW SAVED") != std::string::npos &&
              db->generation() == initial + 1U, "F6 stores a private inspection view");
    const auto saved_commands = Access::ActiveMeshDrawList(app).commands();
    const std::vector<omega::runtime::RenderMeshDrawCommand> saved_geometry(
        saved_commands.begin(), saved_commands.end());
    Check(PushKey(SDL_SCANCODE_W, true), "bookmark move starts");
    const auto moved = frame(34);
    Check(PushKey(SDL_SCANCODE_W, false), "bookmark move stops");
    const auto loaded = tap(SDL_SCANCODE_F7);
    Check(saved && moved && loaded && moved->active_camera_eye != saved->active_camera_eye &&
              loaded->active_camera_eye == saved->active_camera_eye &&
              loaded->hud_text.find("VIEW LOADED") != std::string::npos &&
              loaded->checkpoint_capture_count == 0U && loaded->checkpoint_restore_count == 0U &&
              loaded->player_state == saved->player_state && db->generation() == initial + 1U,
        "F7 reapplies the exact view without changing gameplay checkpoints or player state");
    Check(app.StepSandbox3D({.yaw_delta = 0.25F, .pitch_delta = 0.1F}, 1.0F / 60.0F).has_value(),
        "browser resume camera orientation diverges from the saved view");
    Check(PushKey(SDL_SCANCODE_W, true), "browser resume camera divergence starts");
    const auto resume_moved = frame(34);
    Check(PushKey(SDL_SCANCODE_W, false), "browser resume camera divergence stops");
    const auto chord = [&](const SDL_Scancode first, const SDL_Scancode second) {
        Check(PushKey(first, true) && PushKey(second, true) &&
                  PushKey(first, false) && PushKey(second, false),
            "browser competing key chord enqueues");
        return frame();
    };
    const auto both_info = chord(SDL_SCANCODE_F6, SDL_SCANCODE_F7);
    Check(resume_moved && both_info &&
              both_info->active_camera_eye == resume_moved->active_camera_eye &&
              db->generation() == initial + 1U,
        "simultaneous F6 and F7 in inspection neither saves nor loads a view");
    const auto resume_browser = tap(SDL_SCANCODE_RIGHTBRACKET);
    const auto both_browser = chord(SDL_SCANCODE_F6, SDL_SCANCODE_F7);
    const auto competing = chord(SDL_SCANCODE_RIGHTBRACKET, SDL_SCANCODE_F7);
    Check(resume_browser && both_browser && competing && both_browser->level_browser_open &&
              competing->level_browser_open &&
              both_browser->active_camera_eye == resume_browser->active_camera_eye &&
              competing->active_camera_eye == resume_browser->active_camera_eye &&
              competing->level_switch_count == resume_browser->level_switch_count &&
              db->generation() == initial + 1U,
        "browser F6 plus F7 and navigation plus F7 perform no bookmark action or deploy");
    const auto cancelled = chord(SDL_SCANCODE_ESCAPE, SDL_SCANCODE_F7);
    Check(cancelled && resume_moved && !cancelled->level_browser_open &&
              cancelled->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
              cancelled->active_camera_eye == resume_moved->active_camera_eye &&
              cancelled->level_switch_count == resume_moved->level_switch_count &&
              cancelled->checkpoint_restore_count == 0U && db->generation() == initial + 1U,
        "simultaneous browser cancel and F7 cancels without loading or deploying");
    (void)tap(SDL_SCANCODE_RIGHTBRACKET);
    const auto resumed = tap(SDL_SCANCODE_F7);
    const auto resumed_commands = Access::ActiveMeshDrawList(app).commands();
    Check(saved && resume_moved && resumed &&
              resume_moved->active_camera_eye != saved->active_camera_eye &&
              !resumed->level_browser_open && !resumed->level_details_open &&
              resumed->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
              resumed->active_camera_eye == saved->active_camera_eye &&
              resumed->active_level_code == "MINSK" &&
              resumed->level_switch_count == saved->level_switch_count &&
              resumed->player_state == resume_moved->player_state &&
              resumed->active_magazine_ammo == resume_moved->active_magazine_ammo &&
              resumed->hud_text.find("VIEW LOADED") != std::string::npos &&
              !saved_geometry.empty() && saved_geometry.size() == resumed_commands.size() &&
              std::equal(saved_geometry.begin(), saved_geometry.end(), resumed_commands.begin()) &&
              resumed->checkpoint_capture_count == 0U && resumed->checkpoint_restore_count == 0U &&
              db->generation() == initial + 1U,
        "browser F7 resumes the saved pose and orientation on MINSK without switching, rebuilding or writing");
    Check(PushKey(SDL_SCANCODE_F, true), "resumed inspection fire starts");
    const auto still_paused = frame(34);
    Check(PushKey(SDL_SCANCODE_F, false), "resumed inspection fire stops");
    Check(resumed && still_paused &&
              still_paused->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
              still_paused->active_camera_eye == resumed->active_camera_eye &&
              still_paused->player_state == resumed->player_state &&
              still_paused->player_health.hitpoints == resumed->player_health.hitpoints &&
              still_paused->player_anim_time == resumed->player_anim_time &&
              still_paused->active_magazine_ammo == resumed->active_magazine_ammo &&
              still_paused->player_shots_fired == resumed->player_shots_fired &&
              still_paused->npc_shots_fired == resumed->npc_shots_fired &&
              still_paused->checkpoint_restore_count == 0U && db->generation() == initial + 1U,
        "browser view resume leaves gameplay paused and ignores fire on subsequent simulation frames");
    const auto record = db->Read("viewer/bookmarks/minsk");
    Check(record && *record && !(*record)->value.empty(), "saved view record is available for truncation");
    if (record && *record && !(*record)->value.empty())
    {
        const auto corrupt_browser = tap(SDL_SCANCODE_RIGHTBRACKET);
        auto truncated = (*record)->value;
        truncated.pop_back();
        const std::array corrupt{omega::persistence::SaveMutation::Put(
            (*record)->key, (*record)->schema_version, std::move(truncated))};
        Check(db->Commit(corrupt).has_value(), "actual saved view is truncated in private storage");
        const auto corrupt_generation = db->generation();
        const auto corrupt_resume = tap(SDL_SCANCODE_F7);
        Check(corrupt_browser && corrupt_resume && corrupt_resume->level_browser_open &&
                  corrupt_resume->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                  corrupt_resume->active_camera_eye == corrupt_browser->active_camera_eye &&
                  corrupt_resume->level_switch_count == corrupt_browser->level_switch_count &&
                  corrupt_resume->checkpoint_restore_count == 0U &&
                  db->generation() == corrupt_generation,
            "browser F7 rejects a truncated saved view without deploying, moving or writing");
        (void)tap(SDL_SCANCODE_F1);
    }
    const std::array bad{omega::persistence::SaveMutation::Put(
        "viewer/bookmarks/minsk", 2U, {std::byte{1}})};
    Check(db->Commit(bad).has_value(), "a newer bookmark schema is placed in private storage");
    const auto generation = db->generation();
    const auto future_browser = tap(SDL_SCANCODE_RIGHTBRACKET);
    const auto future_resume = tap(SDL_SCANCODE_F7);
    Check(future_browser && future_resume && future_resume->level_browser_open &&
              future_resume->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
              future_resume->active_camera_eye == future_browser->active_camera_eye &&
              future_resume->level_switch_count == future_browser->level_switch_count &&
              future_resume->checkpoint_restore_count == 0U && db->generation() == generation,
        "browser F7 rejects a newer saved view without deploying, moving or writing");
    (void)tap(SDL_SCANCODE_F1);
    const auto invalid = tap(SDL_SCANCODE_F7);
    const auto blocked = tap(SDL_SCANCODE_F6);
    Check(invalid && loaded && blocked && db->generation() == generation &&
              invalid->active_camera_eye == loaded->active_camera_eye &&
              invalid->hud_text.find("VIEW UNAVAILABLE") != std::string::npos &&
              blocked->hud_text.find("VIEW SAVE FAILED") != std::string::npos,
        "a future bookmark cannot change the camera or be overwritten by F6");
    const auto clean = tap(SDL_SCANCODE_F11);
    const auto ignored = tap(SDL_SCANCODE_F6);
    Check(clean && ignored && !ignored->hud_active && db->generation() == generation &&
              ignored->checkpoint_capture_count == 0U,
        "clean scenery ignores save requests and remains free of overlays");
    Access::ReleaseDiagnosticScene(app);
}

// Filter enumeration before SDL starts so this fixture never opens a physical pad.
struct VirtualPadFixture
{
    std::optional<std::string> previous_filter;
    std::optional<std::string> previous_background;
    std::filesystem::path profile_dir;
    bool profile_ready = false;
    SDL_JoystickID id = 0U;
    bool initialized = false;
    VirtualPadFixture()
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        profile_dir = std::filesystem::temp_directory_path() /
            ("omega-pad-controls-" + std::to_string(stamp));
        std::error_code ec;
        profile_ready = std::filesystem::create_directory(profile_dir, ec) && !ec;
        if (const char* value = SDL_GetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT))
            previous_filter = value;
        if (const char* value = SDL_GetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS))
            previous_background = value;
        SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,
            "0xF00D/0x0001", SDL_HINT_OVERRIDE);
        SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1", SDL_HINT_OVERRIDE);
        initialized = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        if (!initialized)
            return;
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = static_cast<Uint16>(SDL_JOYSTICK_TYPE_GAMEPAD);
        desc.vendor_id = static_cast<Uint16>(0xF00DU);
        desc.product_id = static_cast<Uint16>(0x0001U);
        desc.naxes = static_cast<Uint16>(SDL_GAMEPAD_AXIS_COUNT);
        desc.nbuttons = static_cast<Uint16>(SDL_GAMEPAD_BUTTON_COUNT);
        desc.name = "OpenOmega application axis fixture";
        id = SDL_AttachVirtualJoystick(&desc);
    }
    ~VirtualPadFixture()
    {
        // OmegaApp ends SDL's global lifetime before this outer fixture.
        if (SDL_WasInit(SDL_INIT_GAMEPAD) != 0U)
        {
            if (id != 0U && SDL_IsJoystickVirtual(id))
                SDL_DetachVirtualJoystick(id);
            if (initialized)
                SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
        }
        if (previous_filter)
            SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,
                previous_filter->c_str(), SDL_HINT_OVERRIDE);
        else
            SDL_ResetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT);
        if (previous_background)
            SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,
                previous_background->c_str(), SDL_HINT_OVERRIDE);
        else
            SDL_ResetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);
        if (profile_ready)
        {
            std::error_code ec;
            std::filesystem::remove_all(profile_dir, ec);
        }
    }
};

void TestMountedControllerCheckpointPrompt(const omega::runtime::RuntimeSettings& base_settings,
    const omega::runtime::LaunchOptions& options)
{
    VirtualPadFixture pad;
    Check(pad.profile_ready && pad.initialized && pad.id != 0U,
        "W48 isolated virtual pad and private checkpoint directory initialize");
    if (!pad.profile_ready || !pad.initialized || pad.id == 0U)
        return;
    auto storage = omega::app::NativePersistence::Bootstrap(pad.profile_dir / "save");
    auto config = omega::runtime::ParseConfigText("input.gamepad_enabled=true\n");
    auto content = omega::runtime::StartContent(options);
    Check(storage && config && content, "W48 mounted controller checkpoint services initialize");
    if (!storage || !config || !content)
        return;
    auto settings = base_settings;
    settings.gamepad_enabled = true;
    auto created = Access::CreateSandbox(std::move(*config), settings, std::move(*content),
        false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::nullopt, std::nullopt,
        std::make_unique<omega::app::NativePersistence>(std::move(*storage)),
        std::nullopt, std::nullopt, pad.profile_dir / "bindings.cfg");
    Check(created.has_value(), "W48 mounted controller checkpoint application starts");
    if (!created)
        return;
    auto& app = *created;
    auto* db = Access::PersistenceDatabase(app);
    Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
    Check(db && SDL_GetGamepadFromID(pad.id) &&
              app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay),
        "W48 mounted diagnostic gameplay owns the primary virtual controller");
    if (!db)
        return;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const auto frame = [&](const bool advance = false) {
        Access::SetNextRunElapsedOverride(app, advance ? std::chrono::milliseconds(34) :
            std::chrono::milliseconds::zero());
        Check(app.Run(1).has_value(), "W48 controller checkpoint frame runs");
        return app.sandbox_3d_snapshot();
    };
    const auto button = [&](const SDL_GamepadButton control, const bool down,
                            const SDL_JoystickID device) {
        SDL_Event event{};
        event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
        event.gbutton.which = device;
        event.gbutton.button = static_cast<Uint8>(control);
        event.gbutton.down = down;
        Check(SDL_PushEvent(&event), "W48 controller checkpoint button enqueues");
    };
    const auto axis = [&](const SDL_GamepadAxis control, const Sint16 value) {
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        event.gaxis.which = pad.id;
        event.gaxis.axis = static_cast<Uint8>(control);
        event.gaxis.value = value;
        Check(SDL_PushEvent(&event), "W48 controller checkpoint axis enqueues");
    };
    const auto tap = [&](const SDL_Scancode key) {
        Check(PushKey(key, true) && PushKey(key, false), "W48 checkpoint keyboard tap enqueues");
        return frame();
    };
    const auto prompt = [](const auto& snap) {
        return snap && snap->hud_active &&
            snap->hud_text.find("CHECKPOINT") != std::string::npos &&
            snap->hud_text.find("SOUTH SAVE") != std::string::npos &&
            snap->hud_text.find("WEST LOAD") != std::string::npos &&
            snap->hud_text.find("EAST CANCEL") != std::string::npos;
    };
    const auto same_dynamic = [](const auto& lhs, const auto& rhs) {
        return lhs.player_state == rhs.player_state &&
            lhs.player_health.hitpoints == rhs.player_health.hitpoints &&
            lhs.player_health.alive == rhs.player_health.alive &&
            lhs.player_yaw == rhs.player_yaw && lhs.player_anim_time == rhs.player_anim_time &&
            lhs.player_walk_blend == rhs.player_walk_blend &&
            lhs.active_magazine_ammo == rhs.active_magazine_ammo &&
            lhs.player_shots_fired == rhs.player_shots_fired &&
            lhs.camera_mode == rhs.camera_mode &&
            lhs.objective_states == rhs.objective_states &&
            lhs.mission_graph_checkpoint_mask == rhs.mission_graph_checkpoint_mask;
    };
    Access::SetMountedCheckpointDynamicValues(app, false);
    auto snap = app.sandbox_3d_snapshot();
    Check(snap && snap->uses_loaded_level_geometry && !snap->mp_session_active,
        "W48 checkpoint prompt fixture is mounted offline gameplay");
    if (!snap)
        return;
    // Keep retained snapshots on the heap rather than expanding MSVC Debug's frame.
    auto baseline = std::make_unique<omega::app::Sandbox3DSnapshot>(*snap);
    const auto generation = db->generation();
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true, pad.id + 1U);
    snap = frame();
    Check(!prompt(snap), "W48 a nonprimary right-stick click cannot open the prompt");
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false, pad.id + 1U);
    // An opening-frame action must not also choose Save.
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true, pad.id);
    button(SDL_GAMEPAD_BUTTON_SOUTH, true, pad.id);
    snap = frame(true);
    Check(prompt(snap) && same_dynamic(*baseline, *snap) &&
              snap->completed_steps == baseline->completed_steps &&
              snap->checkpoint_capture_count == 0U && snap->checkpoint_restore_count == 0U &&
              db->generation() == generation,
        "W48 right-stick click opens a paused prompt without consuming same-frame South");
    snap = frame(true);
    Check(prompt(snap) && same_dynamic(*baseline, *snap) &&
              snap->completed_steps == baseline->completed_steps && db->generation() == generation,
        "W48 held opening South cannot save on a later frame without a fresh press");
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false, pad.id);
    button(SDL_GAMEPAD_BUTTON_SOUTH, false, pad.id);
    (void)frame();
    axis(SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(-32767));
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, static_cast<Sint16>(32767));
    Check(PushKey(SDL_SCANCODE_F2, true) && PushKey(SDL_SCANCODE_F2, false) &&
              PushKey(SDL_SCANCODE_TAB, true) && PushKey(SDL_SCANCODE_TAB, false),
        "W48 gameplay and editor actions enqueue while the prompt is open");
    snap = frame(true);
    Check(prompt(snap) && same_dynamic(*baseline, *snap) &&
              snap->completed_steps == baseline->completed_steps &&
              !Access::ActiveMeshDrawList(app).empty() && db->generation() == generation,
        "W48 checkpoint modal blocks movement, firing, camera toggle, and F2 editor entry");
    axis(SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(0));
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, static_cast<Sint16>(0));
    (void)frame();
    button(SDL_GAMEPAD_BUTTON_SOUTH, true, pad.id);
    snap = frame();
    const auto record = db->Read("viewer/checkpoints/guest/minsk");
    Check(snap && !prompt(snap) && snap->checkpoint_saved &&
              snap->checkpoint_capture_count == 1U && snap->checkpoint_restore_count == 0U &&
              same_dynamic(*baseline, *snap) && record && *record &&
              db->generation() == generation + 1U &&
              snap->hud_text.find("PC CHECKPOINT SAVED") != std::string::npos,
        "W48 fresh South closes the prompt and saves exactly one native PC checkpoint");
    if (!snap)
        return;
    auto saved = std::make_unique<omega::app::Sandbox3DSnapshot>(*snap);
    button(SDL_GAMEPAD_BUTTON_SOUTH, false, pad.id);
    (void)frame();
    Access::SetMountedCheckpointDynamicValues(app, true);
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true, pad.id);
    (void)frame();
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false, pad.id);
    (void)frame();
    button(SDL_GAMEPAD_BUTTON_WEST, true, pad.id);
    snap = frame();
    Check(snap && !prompt(snap) && same_dynamic(*saved, *snap) &&
              snap->checkpoint_capture_count == 1U && snap->checkpoint_restore_count == 1U &&
              db->generation() == generation + 1U &&
              snap->hud_text.find("SESSION CHECKPOINT LOADED") != std::string::npos,
        "W48 fresh West restores session dynamic state without another PC write");
    button(SDL_GAMEPAD_BUTTON_WEST, false, pad.id);
    (void)frame();

    // Both cancel routes preserve dynamic state and checkpoint counters.
    for (const bool keyboard_cancel : {false, true})
    {
        button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true, pad.id);
        snap = frame();
        Check(prompt(snap), "W48 cancellation starts with an open checkpoint prompt");
        button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false, pad.id);
        (void)frame();
        if (keyboard_cancel)
            snap = tap(SDL_SCANCODE_ESCAPE);
        else
        {
            button(SDL_GAMEPAD_BUTTON_EAST, true, pad.id);
            snap = frame();
        }
        Check(snap && !prompt(snap) && same_dynamic(*saved, *snap) &&
                  snap->checkpoint_capture_count == 1U && snap->checkpoint_restore_count == 1U &&
                  snap->completed_steps == saved->completed_steps &&
                  db->generation() == generation + 1U,
            "W48 East and Escape cancel without simulation, checkpoint, or database changes");
        button(SDL_GAMEPAD_BUTTON_EAST, false, pad.id);
        (void)frame();
    }
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true, pad.id);
    (void)frame();
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false, pad.id);
    (void)frame();
    snap = tap(SDL_SCANCODE_F6);
    // Saving the same state updates the session but preserves the existing
    // record revision and database generation.
    const auto repeated = db->Read("viewer/checkpoints/guest/minsk");
    Check(snap && !prompt(snap) && snap->checkpoint_capture_count == 2U &&
              snap->hud_text.find("PC CHECKPOINT SAVED") != std::string::npos &&
              repeated && *repeated && record && *record &&
              (**repeated).revision == (**record).revision && (**repeated).value == (**record).value &&
              db->generation() == generation + 1U,
        "W48 keyboard F6 saves identical state without replacing the record");
    Access::SetMountedCheckpointDynamicValues(app, true);
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true, pad.id);
    (void)frame();
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false, pad.id);
    (void)frame();
    snap = tap(SDL_SCANCODE_F7);
    Check(snap && !prompt(snap) && same_dynamic(*saved, *snap) &&
              snap->checkpoint_capture_count == 2U && snap->checkpoint_restore_count == 2U &&
              snap->hud_text.find("SESSION CHECKPOINT LOADED") != std::string::npos &&
              db->generation() == generation + 1U,
        "W48 keyboard F7 remains available inside the controller prompt");

    snap = tap(SDL_SCANCODE_F11);
    Check(snap && snap->view_mode == omega::app::Sandbox3DViewMode::LevelInfo,
        "W48 F11 enters mounted level inspection");
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true, pad.id);
    snap = frame(true);
    Check(snap && !prompt(snap) && same_dynamic(*saved, *snap),
        "W48 inspection ignores right-stick checkpoint prompt activation");
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false, pad.id);
    (void)frame();
    snap = tap(SDL_SCANCODE_F6);
    const auto bookmark = db->Read("viewer/bookmarks/minsk");
    const auto checkpoint = db->Read("viewer/checkpoints/guest/minsk");
    Check(snap && snap->hud_text.find("VIEW SAVED") != std::string::npos &&
              snap->checkpoint_capture_count == 2U && snap->checkpoint_restore_count == 2U &&
              bookmark && *bookmark && checkpoint && *checkpoint && record && *record &&
              (**checkpoint).value == (**record).value &&
              db->generation() == generation + 2U,
        "W48 inspection F6 saves a separate bookmark without replacing the gameplay checkpoint");

    (void)tap(SDL_SCANCODE_F11); // Scenery
    (void)tap(SDL_SCANCODE_F11); // Play
    const auto open_prompt = [&]() {
        button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true, pad.id);
        button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false, pad.id);
        Check(prompt(frame()), "W48 a new prompt starts in mounted gameplay");
    };
    open_prompt();
    using Command = omega::app::FrontEndCommandType;
    const bool confirmed =
        Access::ApplyCommand(app, {.type = Command::CreateFirstProfile}).has_value() &&
        Access::ApplyCommand(app, {.type = Command::SetActiveProfile,
            .profile_slot = omega::app::FrontEndProfileSlot::First}).has_value() &&
        Access::ApplyCommand(app, {.type = Command::CreateFirstCharacter}).has_value() &&
        Access::ApplyCommand(app, {.type = Command::SetActiveCharacter,
            .character_slot = omega::app::FrontEndCharacterSlot::First}).has_value();
    const auto confirmed_generation = db->generation();
    snap = frame();
    Check(confirmed && app.active_character_id() && snap && !prompt(snap) &&
              !snap->checkpoint_saved && db->generation() == confirmed_generation,
        "W48 changing the save owner dismisses the guest prompt and discards its session slot");

    // Remove the actual primary device with a pending save in this pump.
    // The queued command must not create a record for the newly selected owner.
    open_prompt();
    button(SDL_GAMEPAD_BUTTON_SOUTH, true, pad.id);
    Check(SDL_DetachVirtualJoystick(pad.id), "W48 detach primary virtual controller");
    SDL_UpdateJoysticks();
    snap = frame();
    const auto guest = db->Read("viewer/checkpoints/guest/minsk");
    Check(snap && !prompt(snap) && !snap->checkpoint_saved &&
              snap->checkpoint_capture_count == 2U && snap->checkpoint_restore_count == 2U &&
              db->generation() == confirmed_generation &&
              guest && *guest && record && *record && (**guest).revision == (**record).revision &&
              (**guest).value == (**record).value,
        "W48 primary disconnect cancels pending confirmation and preserves the guest checkpoint");
    Access::ReleaseDiagnosticScene(app);
}

void TestMountedPcCheckpoint(const omega::runtime::RuntimeSettings& settings,
    const omega::runtime::LaunchOptions& options, const std::filesystem::path& save_dir)
{
    constexpr std::string_view key = "viewer/checkpoints/guest/minsk";
    std::optional<omega::persistence::SaveRecord> saved_record;
    std::optional<omega::persistence::SaveRecord> bookmark_record;
    std::optional<omega::app::Sandbox3DSnapshot> saved;
    const auto create = [&]() -> std::expected<omega::app::OmegaApp, std::string> {
        auto storage = omega::app::NativePersistence::Bootstrap(save_dir);
        auto config = omega::runtime::ParseConfigText("");
        auto content = omega::runtime::StartContent(options);
        if (!storage || !config || !content)
            return std::unexpected("mounted checkpoint fixture startup failed");
        return Access::CreateSandbox(std::move(*config), settings, std::move(*content),
            false, omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            false, std::nullopt, std::nullopt, std::nullopt,
            std::make_unique<omega::app::NativePersistence>(std::move(*storage)));
    };
    const auto same_dynamic = [](const auto& lhs, const auto& rhs) {
        return lhs.player_state == rhs.player_state &&
            lhs.player_health.hitpoints == rhs.player_health.hitpoints &&
            lhs.player_health.alive == rhs.player_health.alive &&
            lhs.player_yaw == rhs.player_yaw && lhs.player_anim_time == rhs.player_anim_time &&
            lhs.player_walk_blend == rhs.player_walk_blend &&
            lhs.active_magazine_ammo == rhs.active_magazine_ammo &&
            lhs.objective_states == rhs.objective_states &&
            lhs.mission_graph_checkpoint_mask == rhs.mission_graph_checkpoint_mask;
    };
    {
        auto created = create();
        Check(created.has_value(), "mounted PC checkpoint application initializes");
        if (!created)
            return;
        auto& app = *created;
        auto* db = Access::PersistenceDatabase(app);
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
        Check(db && app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay),
            "mounted PC checkpoint application enters offline diagnostic play");
        if (!db)
            return;
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        const auto frame = [&]() {
            Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
            Check(app.Run(1).has_value(), "mounted checkpoint input frame succeeds");
            return app.sandbox_3d_snapshot();
        };
        const auto tap = [&](const SDL_Scancode code) {
            Check(PushKey(code, true) && PushKey(code, false), "mounted checkpoint key tap enqueues");
            return frame();
        };
        const auto initial = app.sandbox_3d_snapshot();
        const auto generation = db->generation();
        const auto missing = tap(SDL_SCANCODE_F7);
        Check(initial && missing && missing->uses_loaded_level_geometry &&
                  missing->active_level_code == "MINSK" && !missing->mp_session_active &&
                  same_dynamic(*initial, *missing) && !missing->checkpoint_saved &&
                  missing->checkpoint_restore_count == 0U && db->generation() == generation &&
                  missing->hud_text.find("NO PC CHECKPOINT") != std::string::npos,
            "mounted F7 with no PC checkpoint preserves the live scene without writing");

        // Inspection bookmarks share the database, but never the checkpoint slot.
        (void)tap(SDL_SCANCODE_F11);
        (void)tap(SDL_SCANCODE_F1);
        const auto details = tap(SDL_SCANCODE_F6);
        Check(details && details->level_details_open && db->generation() == generation,
            "F6 does not write a bookmark or a checkpoint on the details panel");
        (void)tap(SDL_SCANCODE_F1);
        const auto view = tap(SDL_SCANCODE_F6);
        const auto bookmark = db->Read("viewer/bookmarks/minsk");
        const auto no_checkpoint = db->Read(key);
        Check(view && bookmark && *bookmark && no_checkpoint && !*no_checkpoint &&
                  view->hud_text.find("VIEW SAVED") != std::string::npos &&
                  view->checkpoint_capture_count == 0U,
            "inspection F6 writes only a view bookmark, leaving the guest checkpoint absent");
        if (bookmark && *bookmark)
            bookmark_record = **bookmark;
        (void)tap(SDL_SCANCODE_F11); // Clean scenery.
        (void)tap(SDL_SCANCODE_F11); // Diagnostics.

        Access::SetMountedCheckpointDynamicValues(app, false);
        const auto before_save = db->generation();
        saved = tap(SDL_SCANCODE_F6);
        const auto record = db->Read(key);
        Check(saved && saved->checkpoint_saved && saved->checkpoint_capture_count == 1U &&
                  saved->hud_text.find("PC CHECKPOINT SAVED") != std::string::npos &&
                  db->generation() == before_save + 1U && record && *record &&
                  !(*record)->value.empty(),
            "ordinary mounted F6 persists the offline guest slot and displays PC CHECKPOINT SAVED");
        if (!record || !*record || !saved)
            return;
        saved_record = **record;

        // This is a real F6 record with a future outer schema, not fabricated bytes.
        const std::array future{omega::persistence::SaveMutation::Put(
            saved_record->key, saved_record->schema_version + 1U, saved_record->value)};
        Check(db->Commit(future).has_value(), "actual mounted checkpoint receives a future schema");
        const auto future_generation = db->generation();
        Access::SetMountedCheckpointDynamicValues(app, true);
        const auto changed = app.sandbox_3d_snapshot();
        const auto session = tap(SDL_SCANCODE_F7);
        Check(changed && session && !same_dynamic(*changed, *saved) &&
                  same_dynamic(*session, *saved) && session->checkpoint_restore_count == 1U &&
                  session->hud_text.find("SESSION CHECKPOINT LOADED") != std::string::npos &&
                  db->generation() == future_generation,
            "ordinary F7 prioritizes the session checkpoint over a future disk record without writing");

        Access::SetMountedCheckpointDynamicValues(app, true);
        const auto before_both = app.sandbox_3d_snapshot();
        Check(PushKey(SDL_SCANCODE_F6, true) && PushKey(SDL_SCANCODE_F7, true) &&
                  PushKey(SDL_SCANCODE_F6, false) && PushKey(SDL_SCANCODE_F7, false),
            "mounted competing checkpoint keys enqueue in the same pump");
        const auto both = frame();
        Check(before_both && both && same_dynamic(*before_both, *both) &&
                  both->checkpoint_capture_count == before_both->checkpoint_capture_count &&
                  both->checkpoint_restore_count == before_both->checkpoint_restore_count &&
                  db->generation() == future_generation,
            "same-pump mounted F6 plus F7 neither captures nor restores nor writes");
        const auto session_only = tap(SDL_SCANCODE_F6);
        const auto protected_record = db->Read(key);
        Check(session_only && session_only->hud_text.find("SAVED IN SESSION ONLY") != std::string::npos &&
                  session_only->checkpoint_saved && db->generation() == future_generation &&
                  protected_record && *protected_record &&
                  (**protected_record).schema_version == saved_record->schema_version + 1U &&
                  (**protected_record).value == saved_record->value,
            "mounted F6 preserves the future slot and identifies its session-only fallback");
        Access::ReleaseDiagnosticScene(app);
    }

    // Destruction closes the first app/database; bootstrap the same directory again.
    auto restarted = create();
    Check(restarted.has_value(), "mounted PC checkpoint app restarts on the same private database");
    if (!restarted || !saved_record || !saved)
        return;
    auto& app = *restarted;
    auto* db = Access::PersistenceDatabase(app);
    Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
    Check(db && app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay),
        "restarted mounted checkpoint app enters diagnostic play");
    if (!db)
        return;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const auto tap = [&](const SDL_Scancode code) {
        Check(PushKey(code, true) && PushKey(code, false), "restarted checkpoint key enqueues");
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds::zero());
        Check(app.Run(1).has_value(), "restarted mounted checkpoint frame succeeds");
        return app.sandbox_3d_snapshot();
    };
    Access::SetMountedCheckpointDynamicValues(app, true);
    const auto live = app.sandbox_3d_snapshot();
    const auto future_generation = db->generation();
    const auto unavailable = tap(SDL_SCANCODE_F7);
    Check(live && unavailable && !live->checkpoint_saved &&
              same_dynamic(*live, *unavailable) && !unavailable->checkpoint_saved &&
              unavailable->checkpoint_restore_count == 0U &&
              unavailable->hud_text.find("CHECKPOINT UNAVAILABLE") != std::string::npos &&
              db->generation() == future_generation,
        "restart F7 rejects a future schema without a session fallback, mutation or database write");

    const std::array valid{omega::persistence::SaveMutation::Put(
        saved_record->key, saved_record->schema_version, saved_record->value)};
    Check(db->Commit(valid).has_value(), "original F6 checkpoint record is restored for disk load");
    const auto before_load = db->generation();
    const auto loaded = tap(SDL_SCANCODE_F7);
    Check(live && loaded && !same_dynamic(*live, *saved) && same_dynamic(*loaded, *saved) &&
              loaded->checkpoint_saved && loaded->checkpoint_capture_count == 0U &&
              loaded->checkpoint_restore_count == 1U &&
              loaded->hud_text.find("PC CHECKPOINT LOADED") != std::string::npos &&
              loaded->active_level_code == "MINSK" &&
              loaded->level_switch_count == live->level_switch_count &&
              db->generation() == before_load,
        "fresh-app F7 loads disk dynamic state onto MINSK and displays PC CHECKPOINT LOADED without writing");
    const auto bookmark = db->Read("viewer/bookmarks/minsk");
    Check(bookmark_record && bookmark && *bookmark &&
              (*bookmark)->value == bookmark_record->value &&
              (*bookmark)->schema_version == bookmark_record->schema_version &&
              (*bookmark)->revision == bookmark_record->revision,
        "gameplay checkpoint save and restore leave the inspection bookmark record untouched");

    // Changing owner must not silently pick up the guest's in-memory CHK
    // or on-disk state. Use the real front-end commands and durable pointers.
    using Command = omega::app::FrontEndCommandType;
    const bool confirmed =
        Access::ApplyCommand(app, {.type = Command::CreateFirstProfile}).has_value() &&
        Access::ApplyCommand(app, {.type = Command::SetActiveProfile,
            .profile_slot = omega::app::FrontEndProfileSlot::First}).has_value() &&
        Access::ApplyCommand(app, {.type = Command::CreateFirstCharacter}).has_value() &&
        Access::ApplyCommand(app, {.type = Command::SetActiveCharacter,
            .character_slot = omega::app::FrontEndCharacterSlot::First}).has_value();
    Check(confirmed && app.active_profile_id() && app.active_character_id(),
        "a confirmed character can own a mounted checkpoint");
    if (confirmed && app.active_profile_id() && app.active_character_id())
    {
        const auto owner_key = "viewer/checkpoints/" + app.active_profile_id()->ToString() +
            "/" + app.active_character_id()->ToString() + "/minsk";
        const auto prior_guest = db->Read(key);
        const auto prior_generation = db->generation();
        Check(!Access::PreviewAgentSave(app, "MINSK") && db->generation() == prior_generation,
            "Continue cannot offer the guest slot to a newly confirmed character");
        const auto empty_owner = tap(SDL_SCANCODE_F7);
        Check(empty_owner && !empty_owner->checkpoint_saved &&
                  empty_owner->hud_text.find("NO PC CHECKPOINT") != std::string::npos &&
                  db->generation() == prior_generation,
            "active character has no access to guest memory or guest disk slot");
        Access::SetMountedCheckpointDynamicValues(app, true);
        const auto owned = tap(SDL_SCANCODE_F6);
        const auto owned_record = db->Read(owner_key);
        const auto guest_after = db->Read(key);
        Check(owned && owned->hud_text.find("PC CHECKPOINT SAVED") != std::string::npos &&
                  db->generation() == prior_generation + 1U && owned_record && *owned_record &&
                  prior_guest && *prior_guest && guest_after && *guest_after &&
                  (**guest_after).value == (**prior_guest).value &&
                  (**guest_after).revision == (**prior_guest).revision,
            "F6 writes the selected profile and character slot, preserving guest data");
        const auto before_host = db->generation();
        Check(!Access::PreviewAgentSave(app, "TORONTO1") &&
                  !Access::PreviewAgentSave(app, "MINSK", false),
            "Continue rejects another level and an unrequested PC menu");
        Access::SetCheckpointHostMode(app, true);
        Check(!Access::PreviewAgentSave(app, "MINSK"),
            "Continue cannot select offline saves for a multiplayer host");
        Access::SetMountedCheckpointDynamicValues(app, false);
        const auto host = tap(SDL_SCANCODE_F6);
        Access::SetCheckpointHostMode(app, false);
        Check(host && owned && host->checkpoint_capture_count == owned->checkpoint_capture_count + 1U &&
                  db->generation() == before_host,
            "a configured multiplayer host still captures session state without a disk write");
        const auto preview = Access::PreviewAgentSave(app, "MINSK");
        const auto after_preview = app.sandbox_3d_snapshot();
        Check(preview && preview->player_health.hitpoints == 50.0F &&
                  preview->player_state.position.x == 5.0F && host && after_preview &&
                  after_preview->checkpoint_restore_count == host->checkpoint_restore_count &&
                  same_dynamic(*after_preview, *host) &&
                  db->generation() == before_host,
            "Continue reads the character disk snapshot without applying it or using session state");
    }
    Access::ReleaseDiagnosticScene(app);
}

// Outlined from the W14 test, whose Debug frame is already large.
void CheckAudioPreviewAcrossLevelSwitch(const omega::runtime::RuntimeSettings& settings,
    const SyntheticIsoDir& iso_root, const std::filesystem::path& work_dir,
    const std::uint32_t long_vag_frames)
{
    const std::array<IsoHogMember, 3U> italy_members{
        IsoHogMember{.name = "I_A_SHORT.VAG",
            .payload = MakeIsoSyntheticVag(0x02U, 0x52U, 4U)},
        IsoHogMember{.name = "I_B_LONG.VAG",
            .payload = MakeIsoSyntheticVag(0x00U, 0x31U, long_vag_frames)},
        IsoHogMember{.name = "I_C_SHORT.VAG",
            .payload = MakeIsoSyntheticVag(0x02U, 0x42U, 5U)},
    };
    // This fixture's base level holds only long clips: give each level its own list.
    const std::array<IsoHogMember, 2U> minsk_members{
        IsoHogMember{.name = "M_A_SHORT.VAG",
            .payload = MakeIsoSyntheticVag(0x02U, 0x52U, 4U)},
        IsoHogMember{.name = "M_B_SHORT.VAG",
            .payload = MakeIsoSyntheticVag(0x00U, 0x31U, 5U)},
    };
    SyntheticIsoDir two_level_root = iso_root;
    two_level_root.subdirs[0U].subdirs[0U].files[4U].payload =
        MakeIsoMultiMemberHog(minsk_members);
    SyntheticIsoDir italy_level = two_level_root.subdirs[0U].subdirs[0U];
    italy_level.name = "ITALY";
    italy_level.files[4U].payload = MakeIsoMultiMemberHog(italy_members);
    two_level_root.subdirs[0U].subdirs.push_back(std::move(italy_level));
    const auto two_level_path = work_dir / "synthetic_w25_two_level_audio.iso";
    Check(WriteFixtureBytes(two_level_path, BuildSyntheticIso9660Image(two_level_root)),
        "audio level-switch ISO writes cleanly");
    omega::runtime::LaunchOptions two_level_opts{};
    two_level_opts.data_root = two_level_path;
    two_level_opts.level_code = "MINSK";
    auto two_level_started = omega::runtime::StartContent(two_level_opts);
    auto two_level_cfg = omega::runtime::ParseConfigText("");
    Check(two_level_started.has_value() && two_level_cfg.has_value(),
        "audio level-switch content initializes");
    if (two_level_started && two_level_cfg)
    {
        auto two_level_created = Access::CreateSandbox(std::move(*two_level_cfg), settings,
            std::move(*two_level_started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
        Check(two_level_created.has_value(), "audio level-switch sandbox boots cleanly");
        if (two_level_created)
        {
            auto app = std::move(*two_level_created);
            using omega::app::LevelAudioAction;
            using omega::app::LevelAudioStatus;
            Access::SelectPreview(app, 1U);
            Check(Access::AudioPreview(app).count == 2U &&
                      Access::PreviewAction(app, LevelAudioAction::Play) &&
                      Access::AudioPreview(app).scratch_ordinal == 1U,
                "the first level previews its own second clip");
            const auto switched = app.SwitchSandbox3DLevel("ITALY");
            const auto clips_after_switch = Access::SandboxAudioClipCounts(app);
            Check(switched.has_value() && Access::AudioPreview(app).count == 3U &&
                      Access::AudioIndexSize(app) == 3U &&
                      Access::AudioPreview(app).selected == 0U &&
                      Access::AudioPreview(app).scratch_ordinal ==
                          omega::app::LevelAudioPreview::kNone &&
                      Access::AudioPreview(app).status == LevelAudioStatus::Ready,
                "a level switch replaces the list and clears the selection and scratch clip");
            // A queued preview keeps the stream busy until the callback drains it, so
            // refuse the long clip first and play a short one last.
            Access::SelectPreview(app, 1U);
            Check(!Access::PreviewAction(app, LevelAudioAction::Play) &&
                      Access::AudioPreview(app).status == LevelAudioStatus::TooLong &&
                      Access::SandboxAudioClipCounts(app).second == clips_after_switch.second,
                "the new level's long clip is refused and loads nothing");
            Access::SelectPreview(app, 0U);
            Check(Access::PreviewAction(app, LevelAudioAction::Play) &&
                      Access::AudioPreview(app).scratch_ordinal == 0U &&
                      Access::SandboxAudioClipCounts(app).second ==
                          clips_after_switch.second + 1U &&
                      app.sandbox_3d_snapshot()->realtime_audio_attached &&
                      Access::AudioSnapshot(app).realtime_mix_attached,
                "the new level's first clip plays from the new scene's stream");
            const auto returned = app.SwitchSandbox3DLevel("MINSK");
            Check(returned.has_value() && Access::AudioPreview(app).count == 2U &&
                      Access::AudioPreview(app).selected == 0U &&
                      Access::AudioPreview(app).scratch_ordinal ==
                          omega::app::LevelAudioPreview::kNone,
                "returning to the first level rebuilds a fresh list");
            Access::ReleaseDiagnosticScene(app);
        }
    }
}

void TestWave14RawIsoDialogueAudioGuardAndVumMaterialRendering(
    const omega::runtime::RuntimeSettings& settings)
{
    // 27. Wave 14-2 end-to-end tests:
    //     (W14-A) Raw-ISO multi-second .VAG clips (> 0.45s) are rejected for trigger cue
    //             binding so gunfire stays on crisp procedural SFX with zero clip leaks.
    //     (W14-B) Material-matched VUM visual meshes (leading 0x70000000 sentinel, T->Q/P
    //             MTRL binding, USN=1 V4-32/V3-16/V3-8/V2-16 + MSCL) render directly with
    //             distinct matched .TDX textures and tear down with zero GPU leaks.
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-w14-2-audio-vum-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(work_dir, dir_ec);
    Check(!dir_ec, "W14-2 temp directory creates cleanly");
    if (dir_ec)
        return;

    // Test W14-A: Multi-second raw-ISO dialogue .VAG rejection (> 1.5s at 22050 Hz).
    {
        const std::vector<std::byte> col_floor = MakeIsoWalkableFloorCol(40.0F, 0.0F);
        const std::vector<std::byte> vum_visual = MakeIsoVumWithVisualGeometry("WALL.TDX");
        const std::array<IsoHogMember, 2U> cell_members{
            IsoHogMember{.name = "CELLA.VUM", .payload = vum_visual},
            IsoHogMember{.name = "FLOOR.COL", .payload = col_floor},
        };
        const std::vector<std::byte> cell_hog = MakeIsoMultiMemberHog(cell_members, 11U);
        const std::array<IsoHogMember, 1U> data_members{
            IsoHogMember{.name = "CELLA.HOG", .payload = cell_hog},
        };
        const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
        const std::vector<std::byte> pop_bytes = MakeIsoPopWithObjects();

        const std::vector<std::byte> tdx_8x8 = MakeIsoDirect24Tdx8x8();
        const std::array<IsoHogMember, 1U> tex_members{
            IsoHogMember{.name = "WALL.TDX", .payload = tdx_8x8},
        };
        const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
        const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});

        // 1,200 ADPCM frames * 28 samples = 33,600 samples at 22,050 Hz (~1.524 s > 0.45 s).
        constexpr std::uint32_t kLongVagFrames = 1200U;
        const std::array<IsoHogMember, 2U> sfx_members{
            IsoHogMember{
                .name = "VOICE_LINE_01.VAG",
                .payload = MakeIsoSyntheticVag(0x00U, 0x31U, kLongVagFrames),
            },
            IsoHogMember{
                .name = "VOICE_LINE_02.VAG",
                .payload = MakeIsoSyntheticVag(0x02U, 0x52U, kLongVagFrames),
            },
        };
        const std::vector<std::byte> sfx_hog = MakeIsoMultiMemberHog(sfx_members);

        SyntheticIsoDir iso_root{
            .name = "",
            .files = {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = IsoBytes(
                        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = IsoBytes("synthetic boot placeholder"),
                },
            },
            .subdirs = {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs = {
                        SyntheticIsoDir{
                            .name = "MINSK",
                            .files = {
                                SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                                SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                                SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                                SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                                SyntheticIsoFile{.name = "SFX.HOG", .payload = sfx_hog},
                            },
                            .subdirs = {},
                        },
                    },
                },
            },
        };

        const std::filesystem::path iso_path = work_dir / "synthetic_w14a_long_vag.iso";
        Check(WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)),
            "W14-A synthetic long-VAG ISO9660 image writes cleanly");

        omega::runtime::LaunchOptions start_opts{};
        start_opts.data_root = iso_path;
        start_opts.level_code = "MINSK";
        TestMountedInspectionBookmark(settings, start_opts, work_dir / "inspection-save");
        TestMountedPcCheckpoint(settings, start_opts, work_dir / "checkpoint-save");
        TestMountedControllerCheckpointPrompt(settings, start_opts);
        auto started = omega::runtime::StartContent(start_opts);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(started.has_value() && cfg.has_value(),
            "W14-A long-VAG ISO StartContent and config initialize cleanly");
        if (started && cfg)
        {
            // Verify both > 1.5 s VAG clips actually decode from the ISO before sandbox boot
            // so the test proves active rejection by the 0.45 s guard (not decode failure).
            const auto decoded_audio = started->game_data->LoadLevelAudioClips("MINSK", 8U);
            Check(decoded_audio.has_value() &&
                      decoded_audio->clips.size() == 2U &&
                      decoded_audio->clips[0U].pcm.sample_rate_hz == 22050U &&
                      decoded_audio->clips[0U].pcm.samples.size() ==
                          static_cast<std::size_t>(kLongVagFrames) * 28U &&
                      decoded_audio->clips[1U].pcm.samples.size() ==
                          static_cast<std::size_t>(kLongVagFrames) * 28U,
                "W14-A synthetic ISO decodes both multi-second (> 1.5s) VAG clips cleanly");

            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(),
                "W14-A OmegaApp --3d-sandbox boots from multi-second VAG ISO");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                const auto clip_counts = Access::SandboxAudioClipCounts(app);
                Check(snap.has_value() &&
                          !snap->uses_loaded_level_audio &&
                          snap->loaded_level_audio_clip_count == 0U &&
                          clip_counts.first == 6U &&
                          clip_counts.second == 9U,
                    "W14-A raw-ISO multi-second dialogue VAG clips are rejected for cue binding with procedural fallbacks and zero leaked clip slots");
                Check(snap.has_value() && snap->mounted_audio_examined == 2U &&
                          snap->mounted_audio_eligible == 0U &&
                          !snap->mounted_audio_truncated && !snap->mounted_audio_read_failed,
                    "W14-A long-only archive reports successful coverage without eligible cues");

                auto fired = app.StepSandbox3D({.fire_held = true}, 1.0F / 60.0F);
                const auto after_fire = app.sandbox_3d_snapshot();
                Check(fired.has_value() && after_fire.has_value() &&
                          after_fire->player_shots_fired >= 1U &&
                          after_fire->audio_voices_triggered > 0U &&
                          after_fire->audio_nonzero_samples > 0U,
                    "W14-A firing plays procedural gunshot SFX and mixes nonzero audio");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W14-A teardown releases all GPU meshes and level+HUD textures cleanly");
            }
        }

        // Mixed long (>1.5s) + short (~0.005s) raw-ISO .VAG archive: skips the long voice clip
        // and binds only the eligible short SFX clip (count == 1).
        const std::array<IsoHogMember, 2U> mixed_sfx_members{
            IsoHogMember{
                .name = "A_VOICE_LONG.VAG",
                .payload = MakeIsoSyntheticVag(0x00U, 0x31U, kLongVagFrames),
            },
            IsoHogMember{
                .name = "B_SHORT_SFX.VAG",
                .payload = MakeIsoSyntheticVag(0x02U, 0x52U, 4U),
            },
        };
        const std::vector<std::byte> mixed_sfx_hog = MakeIsoMultiMemberHog(mixed_sfx_members);
        SyntheticIsoDir mixed_root = iso_root;
        mixed_root.subdirs[0U].subdirs[0U].files[4U].payload = mixed_sfx_hog;
        const std::filesystem::path mixed_iso_path = work_dir / "synthetic_w14a_mixed_vag.iso";
        Check(WriteFixtureBytes(mixed_iso_path, BuildSyntheticIso9660Image(mixed_root)),
            "W14-A mixed long+short VAG ISO writes cleanly");
        omega::runtime::LaunchOptions mixed_opts{};
        mixed_opts.data_root = mixed_iso_path;
        mixed_opts.level_code = "MINSK";
        auto mixed_started = omega::runtime::StartContent(mixed_opts);
        auto mixed_cfg = omega::runtime::ParseConfigText("");
        Check(mixed_started.has_value() && mixed_cfg.has_value(),
            "W14-A mixed long+short VAG ISO startup and config parse succeed");
        if (mixed_started && mixed_cfg)
        {
            auto mixed_created = Access::CreateSandbox(std::move(*mixed_cfg), settings,
                std::move(*mixed_started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(mixed_created.has_value(),
                "W14-A mixed long+short VAG ISO boots cleanly");
            if (mixed_created)
            {
                auto app = std::move(*mixed_created);
                const auto snap = app.sandbox_3d_snapshot();
                const auto clip_counts = Access::SandboxAudioClipCounts(app);
                Check(snap.has_value() &&
                          snap->uses_loaded_level_audio &&
                          snap->loaded_level_audio_clip_count == 1U &&
                          clip_counts.first == 6U &&
                          clip_counts.second == 9U,
                    "W14-A mixed archive skips long dialogue VAG and binds only the short <=0.45s SFX clip");
                Check(snap.has_value() && snap->mounted_audio_examined == 2U &&
                          snap->mounted_audio_eligible == 1U &&
                          !snap->mounted_audio_truncated && !snap->mounted_audio_read_failed,
                    "W14-A mixed archive reports one eligible cue in its complete catalog");
                // The inspector lists every clip but only plays short ones, decoding on demand.
                const auto mixed_before = Access::SandboxAudioClipCounts(app);
                Check(Access::AudioIndexSize(app) == 2U && Access::AudioPreview(app).count == 2U,
                    "W14-A the inspector lists the long and the short clip");
                Check(!Access::PreviewAction(app, omega::app::LevelAudioAction::Play) &&
                          Access::AudioPreview(app).status == omega::app::LevelAudioStatus::TooLong &&
                          Access::SandboxAudioClipCounts(app).second == mixed_before.second,
                    "W14-A a long clip is refused after its on-demand decode and nothing is kept");
                Access::SelectPreview(app, 1U);
                Check(Access::PreviewAction(app, omega::app::LevelAudioAction::Play) &&
                          Access::AudioPreview(app).status == omega::app::LevelAudioStatus::Queued &&
                          Access::AudioPreview(app).scratch_ordinal == 1U &&
                          Access::SandboxAudioClipCounts(app).second == mixed_before.second + 1U &&
                          app.sandbox_3d_snapshot()->realtime_audio_attached,
                    "W14-A the short clip plays from one scratch slot with output reattached");
                Access::ReleaseDiagnosticScene(app);
            }
        }

        // Independent bounded-discovery regressions: ten spoken clips sort before
        // either one or two short cues, beyond the initial eight-clip window.
        for (const std::uint32_t short_count : {1U, 2U})
        {
            constexpr std::array<std::string_view, 10U> voice_names{
                "A_VOICE_00.VAG", "A_VOICE_01.VAG", "A_VOICE_02.VAG",
                "A_VOICE_03.VAG", "A_VOICE_04.VAG", "A_VOICE_05.VAG",
                "A_VOICE_06.VAG", "A_VOICE_07.VAG", "A_VOICE_08.VAG",
                "A_VOICE_09.VAG"};
            std::vector<IsoHogMember> late_sfx_members;
            for (const std::string_view name : voice_names)
            {
                late_sfx_members.push_back(IsoHogMember{
                    .name = name,
                    .payload = MakeIsoSyntheticVag(0x00U, 0x31U, kLongVagFrames)});
            }
            late_sfx_members.push_back(IsoHogMember{
                .name = "B_SHORT_01.VAG",
                .payload = MakeIsoSyntheticVag(0x02U, 0x52U, 4U)});
            if (short_count == 2U)
            {
                late_sfx_members.push_back(IsoHogMember{
                    .name = "B_SHORT_02.VAG",
                    .payload = MakeIsoSyntheticVag(0x02U, 0x42U, 5U)});
            }
            SyntheticIsoDir late_root = iso_root;
            late_root.subdirs[0U].subdirs[0U].files[4U].payload =
                MakeIsoMultiMemberHog(late_sfx_members);
            const std::filesystem::path late_iso_path = work_dir /
                (short_count == 1U ? "synthetic_w14a_late_one_vag.iso"
                                   : "synthetic_w14a_late_two_vag.iso");
            Check(WriteFixtureBytes(late_iso_path, BuildSyntheticIso9660Image(late_root)),
                "W14-A late short-cue ISO writes cleanly");
            omega::runtime::LaunchOptions late_opts{};
            late_opts.data_root = late_iso_path;
            late_opts.level_code = "MINSK";
            auto late_started = omega::runtime::StartContent(late_opts);
            auto late_cfg = omega::runtime::ParseConfigText("");
            Check(late_started.has_value() && late_cfg.has_value(),
                "W14-A late short-cue ISO content initializes");
            if (!late_started || !late_cfg)
                continue;
            const auto initial_audio = late_started->game_data->LoadLevelAudioClips("MINSK", 8U);
            Check(initial_audio.has_value() && initial_audio->clips.size() == 8U &&
                      initial_audio->truncated_by_max_clips &&
                      std::all_of(initial_audio->clips.begin(), initial_audio->clips.end(),
                          [](const omega::content::LevelAudioClipEntry& entry) {
                              return entry.pcm.samples.size() ==
                                  static_cast<std::size_t>(kLongVagFrames) * 28U;
                          }),
                "W14-A initial eight-clip window contains only long spoken clips and is truncated");
            auto late_created = Access::CreateSandbox(std::move(*late_cfg), settings,
                std::move(*late_started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(late_created.has_value(), "W14-A late short-cue ISO boots cleanly");
            if (late_created)
            {
                auto app = std::move(*late_created);
                const auto snap = app.sandbox_3d_snapshot();
                const auto clip_counts = Access::SandboxAudioClipCounts(app);
                Check(snap.has_value() && snap->uses_loaded_level_audio &&
                          snap->mounted_audio_examined == 10U + short_count &&
                          snap->mounted_audio_eligible == short_count &&
                          snap->loaded_level_audio_clip_count == short_count &&
                          !snap->mounted_audio_truncated && !snap->mounted_audio_read_failed &&
                          clip_counts.first == 6U && clip_counts.second == 9U,
                    short_count == 1U
                        ? "W14-A discovery binds one late short cue and preserves procedural fallback"
                        : "W14-A discovery binds two late short cues without leaked mixer slots");
                Access::ReleaseDiagnosticScene(app);
            }
        }

        // W25: Discovery widens 8 -> 32 -> 128 only while fewer than two
        // usable short cues have been found. Reuse the single-cell scene so
        // these catalog regressions do not require a large rendered level.
        // W47: Decoded counts all successful calls once across every window,
        // including discarded long PCM and successes before a rejected late
        // call. Failed windows preserve the prior examined/eligible snapshot.
        struct AudioWindowCase
        {
            const char* label;
            std::uint32_t total;
            std::uint32_t first_short;
            std::uint32_t second_short;
            std::uint32_t malformed;
            std::uint32_t examined;
            std::uint32_t decoded;
            std::uint32_t eligible;
            bool truncated;
            bool read_failed;
        };
        constexpr std::uint32_t kNoMember = 999U;
        constexpr std::array<AudioWindowCase, 7U> window_cases{{
            {"W25 discovers two short cues beyond the 32-clip window",
                40U, 34U, 35U, kNoMember, 40U, 40U, 2U, false, false},
            {"W25 widens with one short cue in the first 32 and finds the second later",
                40U, 10U, 35U, kNoMember, 40U, 40U, 2U, false, false},
            {"W25 stops at 32 with two short cues without decoding malformed clip 33",
                40U, 10U, 20U, 32U, 32U, 32U, 2U, true, false},
            {"W25 caps discovery at 128 before two later short cues",
                130U, 128U, 129U, kNoMember, 128U, 128U, 0U, true, false},
            {"W25 caps discovery at 128 preserving one earlier short cue",
                130U, 10U, 128U, kNoMember, 128U, 128U, 1U, true, false},
            {"W25 failed 128-clip read preserves the successful 32-clip catalog and cue",
                40U, 10U, kNoMember, 35U, 32U, 35U, 1U, true, true},
            {"W47 counts an unpublished short decode before a late failure without binding it",
                40U, 10U, 34U, 35U, 32U, 35U, 1U, true, true},
        }};
        for (std::size_t case_index = 0U; case_index < window_cases.size(); ++case_index)
        {
            const auto& test_case = window_cases[case_index];
            // Own the names before creating string_views, including across
            // vector growth. Zero padding keeps lexical and archive order equal.
            std::vector<std::string> member_names;
            member_names.reserve(test_case.total);
            for (std::uint32_t i = 0U; i < test_case.total; ++i)
            {
                const std::string ordinal = std::to_string(1000U + i).substr(1U);
                member_names.push_back("CUE_" + ordinal + ".VAG");
            }
            std::vector<IsoHogMember> window_members;
            window_members.reserve(test_case.total);
            for (std::uint32_t i = 0U; i < test_case.total; ++i)
            {
                const bool short_clip = i == test_case.first_short || i == test_case.second_short;
                auto payload = MakeIsoSyntheticVag(0x02U, 0x52U,
                    short_clip ? 4U : kLongVagFrames);
                if (i == test_case.malformed)
                    payload[0U] = std::byte{0U}; // Corrupt a valid fixture's VAG magic.
                window_members.push_back(IsoHogMember{
                    .name = member_names[i], .payload = std::move(payload)});
            }
            SyntheticIsoDir window_root = iso_root;
            window_root.subdirs[0U].subdirs[0U].files[4U].payload =
                MakeIsoMultiMemberHog(window_members);
            const auto window_path = work_dir /
                ("synthetic_w25_window_" + std::to_string(case_index) + ".iso");
            Check(WriteFixtureBytes(window_path, BuildSyntheticIso9660Image(window_root)),
                "W25 bounded audio search ISO writes cleanly");
            omega::runtime::LaunchOptions window_opts{};
            window_opts.data_root = window_path;
            window_opts.level_code = "MINSK";
            auto window_started = omega::runtime::StartContent(window_opts);
            auto window_cfg = omega::runtime::ParseConfigText("");
            Check(window_started.has_value() && window_cfg.has_value(),
                "W25 bounded audio search content initializes");
            if (!window_started || !window_cfg)
                continue;
            const auto first_window = window_started->game_data->LoadLevelAudioClips("MINSK", 8U);
            Check(first_window.has_value() && first_window->clips.size() == 8U &&
                      first_window->truncated_by_max_clips,
                "W25 initial audio window is successful and truncated");
            const auto middle_window = window_started->game_data->LoadLevelAudioClips("MINSK", 32U);
            Check(middle_window.has_value() && middle_window->clips.size() == 32U &&
                      middle_window->truncated_by_max_clips,
                "W25 middle audio window is successful and truncated");
            if (test_case.malformed != kNoMember)
            {
                Check(!window_started->game_data->LoadLevelAudioClips("MINSK", 128U),
                    "W25 malformed later VAG makes the wider catalog fail");
            }
            auto window_created = Access::CreateSandbox(std::move(*window_cfg), settings,
                std::move(*window_started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(window_created.has_value(), "W25 bounded audio search sandbox boots cleanly");
            if (!window_created)
                continue;
            auto app = std::move(*window_created);
            const auto snap = app.sandbox_3d_snapshot();
            const auto clip_counts = Access::SandboxAudioClipCounts(app);
            Check(snap.has_value() &&
                      snap->mounted_audio_examined == test_case.examined &&
                      snap->mounted_audio_decoded == test_case.decoded &&
                      snap->mounted_audio_eligible == test_case.eligible &&
                      snap->mounted_audio_truncated == test_case.truncated &&
                      snap->mounted_audio_read_failed == test_case.read_failed &&
                      snap->uses_loaded_level_audio == (test_case.eligible != 0U) &&
                      snap->loaded_level_audio_clip_count == test_case.eligible &&
                      clip_counts.first == 6U && clip_counts.second == 9U,
                test_case.label);
            Check(Access::AudioPreview(app).count == test_case.total &&
                      Access::AudioIndexSize(app) == test_case.total &&
                      clip_counts.second == 9U,
                "the inspector lists every clip, past the eager window and any eager failure, without loading any");
            if (test_case.malformed != kNoMember)
            {
                Access::SelectPreview(app, test_case.malformed);
                Check(!Access::PreviewAction(app, omega::app::LevelAudioAction::Play) &&
                          Access::AudioPreview(app).status == omega::app::LevelAudioStatus::BadClip &&
                          Access::SandboxAudioClipCounts(app).second == clip_counts.second,
                    "a malformed listed clip fails only when selected and loads nothing");
            }
            Access::SelectPreview(app, test_case.second_short);
            Check(test_case.second_short >= test_case.total ||
                      (Access::PreviewAction(app, omega::app::LevelAudioAction::Play) &&
                          Access::AudioPreview(app).scratch_ordinal == test_case.second_short &&
                          Access::SandboxAudioClipCounts(app).second == clip_counts.second + 1U),
                "a late short clip beyond the eager window decodes on demand into one slot");
            Access::ReleaseDiagnosticScene(app);
        }

        // The list, selection and scratch clip belong to one mounted scene.
        CheckAudioPreviewAcrossLevelSwitch(settings, iso_root, work_dir, kLongVagFrames);
    }

    // Test W14-B: Material-matched VUM visual mesh multi-texture rendering.
    {
        const std::vector<std::byte> col0 = MakeIsoWalkableFloorCol(40.0F, 0.0F);
        const std::vector<std::byte> col1 = MakeIsoWalkableFloorCol(30.0F, 0.0F);
        const std::vector<std::byte> vum0 =
            MakeIsoVumMaterialMatchedUsn1("TEX_A.TGA", -40.0F, 0.0F, -40.0F, 40.0F);
        const std::vector<std::byte> vum1 =
            MakeIsoVumMaterialMatchedUsn1("TEX_B.TGA", 0.0F, 40.0F, -40.0F, 40.0F);
        const std::vector<std::byte> vum2 = MakeIsoVumWithUnsupportedStcycl("SKIP.TGA");
        Check(!vum2.empty(), "W14-B unsupported visual fixture has a valid eight-character name");

        const std::array<IsoHogMember, 2U> cell0_members{
            IsoHogMember{.name = "CELL0.VUM", .payload = vum0},
            IsoHogMember{.name = "FLOOR0.COL", .payload = col0},
        };
        const std::array<IsoHogMember, 2U> cell1_members{
            IsoHogMember{.name = "CELL1.VUM", .payload = vum1},
            IsoHogMember{.name = "FLOOR1.COL", .payload = col1},
        };
        const std::vector<std::byte> cell0_hog = MakeIsoMultiMemberHog(cell0_members, 11U);
        const std::vector<std::byte> cell1_hog = MakeIsoMultiMemberHog(cell1_members, 11U);
        const std::array<IsoHogMember, 2U> cell2_members{
            IsoHogMember{.name = "CELL2.VUM", .payload = vum2},
            IsoHogMember{.name = "FLOOR2.COL", .payload = col1},
        };
        const std::vector<std::byte> cell2_hog = MakeIsoMultiMemberHog(cell2_members, 11U);
        const std::array<IsoHogMember, 3U> data_members{
            IsoHogMember{.name = "CELL0.HOG", .payload = cell0_hog},
            IsoHogMember{.name = "CELL1.HOG", .payload = cell1_hog},
            IsoHogMember{.name = "CELL2.HOG", .payload = cell2_hog},
        };
        const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
        const std::vector<std::byte> pop_bytes =
            MakeIsoMultiCellPopWithObjects({"CELL0.VUM", "CELL1.VUM", "CELL2.VUM"});

        const std::vector<std::byte> tdx_a = MakeIsoSwizzledIndexed8Tdx32x32(true);
        const std::vector<std::byte> tdx_b = MakeIsoSwizzledIndexed4Tdx32x32();
        const std::array<IsoHogMember, 2U> tex_members{
            IsoHogMember{.name = "TEX_A.TDX", .payload = tdx_a},
            IsoHogMember{.name = "TEX_B.TDX", .payload = tdx_b},
        };
        const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
        const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});

        SyntheticIsoDir iso_root{
            .name = "",
            .files = {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = IsoBytes(
                        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = IsoBytes("synthetic boot placeholder"),
                },
            },
            .subdirs = {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs = {
                        SyntheticIsoDir{
                            .name = "MINSK",
                            .files = {
                                SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                                SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                                SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                                SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                            },
                            .subdirs = {},
                        },
                    },
                },
            },
        };

        const std::filesystem::path iso_path = work_dir / "synthetic_w14b_vum_matched.iso";
        Check(WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)),
            "W14-B synthetic material-matched VUM ISO9660 image writes cleanly");

        omega::runtime::LaunchOptions start_opts{};
        start_opts.data_root = iso_path;
        start_opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(start_opts);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(started.has_value() && cfg.has_value(),
            "W14-B material-matched VUM ISO StartContent and config initialize cleanly");
        std::uint64_t single_vum_texture_budget = 0ULL;
        if (started && cfg)
        {
            // Visual source ordinals {0,1}, spatial nonempty ordinals {1,2}.
            // Equal cardinalities must not imply that both cells are shared.
            Check(started->level_content &&
                      started->level_content->spatial.terrain_cells.size() == 3U,
                "W14-B coverage fixture preserves three manifest source ordinals");
            if (started->level_content &&
                started->level_content->spatial.terrain_cells.size() == 3U)
                started->level_content->spatial.terrain_cells[0U] = {};
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(),
                "W14-B OmegaApp --3d-sandbox boots with material-matched VUM visual world");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                // Measure startup + mandatory HUD + both 32x32 RGBA bases and
                // TEX_A's lower levels, then remove TEX_B's single-level bytes.
                constexpr std::uint64_t kVumTextureBytes = 32ULL * 32ULL * 4ULL;
                if (gpu_before.textures.resident_logical_bytes > kVumTextureBytes)
                    single_vum_texture_budget =
                        gpu_before.textures.resident_logical_bytes - kVumTextureBytes;
                Check(snap && snap->requested_texture_count == 2U &&
                          snap->fallback_visual_mesh_count == 0U,
                    "W14-B fully resident VUM world requests two unique textures with no source mesh fallback");
                Check(snap.has_value() &&
                          snap->uses_loaded_level_geometry &&
                          snap->uses_provisional_vum_visual_meshes &&
                          snap->provisional_visual_mesh_count >= 2U &&
                          snap->loaded_level_texture_count == 2U &&
                          snap->level_mesh_count >= 2U &&
                          snap->player_state.grounded,
                    "W14-B sandbox activates material-matched VUM visual meshes with 2 distinct matched TDX textures and COL collision");
                Check(snap && snap->mip_texture_count == 1U &&
                          snap->mip_level_count == 2U &&
                          snap->mip_logical_bytes == (16ULL * 16ULL + 8ULL * 8ULL) * 4ULL &&
                          snap->mip_omitted_count == 0U,
                    "W14-B active mounted VUM texture retains both supplied lower levels and excludes base bytes from mip accounting");
                Check(snap && snap->loaded_level_rendered_cell_count == 2U &&
                          snap->loaded_level_cell_count == 2U &&
                          snap->loaded_level_shared_cell_count == 1U,
                    "W14-B published visual and spatial cell counts use exact source ordinal intersection");

                auto run2 = app.Run(2, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                const auto& draw_list = Access::ActiveMeshDrawList(app);
                const auto cmds = draw_list.commands();
                auto frame = Access::CaptureCurrentFrame(app);
                Check(run2.has_value() && run2->rendered_frames == 2 &&
                          cmds.size() >= 2U &&
                          cmds[0U].texture.valid() &&
                          cmds[1U].texture.valid() &&
                          cmds[0U].texture != cmds[1U].texture &&
                          frame.has_value() && !frame->empty() &&
                          CountNonClearPixels(*frame) > 0U,
                    "W14-B ActiveMeshDrawList binds distinct GPU texture handles across VUM batches and 2-frame D3D12 render produces non-clear pixels");

                // Mounted visual geometry uses world +X as screen-right at yaw zero.
                // Reuse this flat-floor app so collision and GPU startup cannot mask input signs.
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                const auto mounted_frame = [&](const int milliseconds) {
                    Access::SetNextRunElapsedOverride(app,
                        std::chrono::milliseconds(milliseconds));
                    Check(app.Run(1).has_value(), "W14-B mounted camera event frame runs");
                    return app.sandbox_3d_snapshot();
                };
                const auto mounted_tap = [&](const SDL_Scancode key) {
                    Check(PushKey(key, true) && PushKey(key, false),
                        "W14-B mounted camera key tap enqueues");
                    return mounted_frame(0);
                };
                const auto initial_view = Access::ActiveCameraWorldToView(app);
                Check(snap && std::fabs(snap->player_yaw) < 1e-5F &&
                          initial_view && initial_view->row_major[0U] > 0.99F,
                    "W14-B mounted initial view projects world +X to screen-right at yaw zero");
                Check(app.StepSandbox3D({}, 1.0F / 60.0F).has_value(),
                    "W14-B mounted idle camera refresh succeeds");
                const auto refreshed_view = Access::ActiveCameraWorldToView(app);
                Check(refreshed_view && refreshed_view->row_major[0U] > 0.99F,
                    "W14-B mounted refreshed view keeps world +X on screen-right");

                const auto before_d = app.sandbox_3d_snapshot();
                Check(PushKey(SDL_SCANCODE_D, true), "W14-B mounted D press enqueues");
                const auto after_d = mounted_frame(17);
                Check(PushKey(SDL_SCANCODE_D, false), "W14-B mounted D release enqueues");
                (void)mounted_frame(0);
                Check(before_d && after_d &&
                          after_d->player_state.position.x > before_d->player_state.position.x,
                    "W14-B mounted D moves the follow player toward world +X and screen-right");

                for (int i = 0; i < 30; ++i)
                    Check(app.StepSandbox3D({.aim_held = true}, 1.0F / 60.0F).has_value(),
                        "W14-B mounted shoulder aim step succeeds");
                const auto aimed = app.sandbox_3d_snapshot();
                const auto aim_view = Access::ActiveCameraWorldToView(app);
                Check(aimed && aim_view && aimed->camera_aim_blend > 0.9F &&
                          aimed->active_camera_eye.x > aimed->player_state.position.x + 1.0F &&
                          aim_view->row_major[0U] > 0.99F,
                    "W14-B mounted aiming places the shoulder camera on screen-right (+X)");
                // Let aim fully decay before testing a zero-time Tab transition.
                for (int i = 0; i < 45; ++i)
                    Check(app.StepSandbox3D({}, 1.0F / 60.0F).has_value(),
                        "W14-B mounted aim release step succeeds");

                const auto before_l = app.sandbox_3d_snapshot();
                Check(PushKey(SDL_SCANCODE_L, true), "W14-B mounted follow L press enqueues");
                const auto after_l = mounted_frame(17);
                Check(PushKey(SDL_SCANCODE_L, false), "W14-B mounted follow L release enqueues");
                (void)mounted_frame(0);
                const auto turned_view = Access::ActiveCameraWorldToView(app);
                Check(before_l && after_l && turned_view &&
                          after_l->player_yaw > before_l->player_yaw &&
                          turned_view->row_major[8U] > 0.0F,
                    "W14-B mounted L increases follow yaw and turns view toward screen-right");
                Check(app.StepSandbox3D({.mouse_delta_x = 40.0F}, 1.0F / 60.0F).has_value(),
                    "W14-B mounted follow mouse-right step succeeds");
                const auto after_mouse = app.sandbox_3d_snapshot();
                Check(after_l && after_mouse && after_mouse->player_yaw > after_l->player_yaw,
                    "W14-B mounted positive mouse dx turns follow camera toward screen-right");
                Check(app.StepSandbox3D({.release_mouse_look_capture = true},
                          1.0F / 60.0F).has_value(),
                    "W14-B mounted mouse smoothing resets before Tab");

                const auto before_tab_view = Access::ActiveCameraWorldToView(app);
                const auto free_start = mounted_tap(SDL_SCANCODE_TAB);
                const auto after_tab_view = Access::ActiveCameraWorldToView(app);
                bool mounted_tab_continuous = before_tab_view && after_tab_view;
                if (mounted_tab_continuous)
                {
                    for (std::size_t m = 0U; m < 16U; ++m)
                        mounted_tab_continuous = mounted_tab_continuous &&
                            std::fabs(before_tab_view->row_major[m] -
                                after_tab_view->row_major[m]) < 1e-4F;
                }
                Check(free_start &&
                          free_start->camera_mode == omega::app::Sandbox3DCameraMode::FreeFly &&
                          mounted_tab_continuous,
                    "W14-B mounted SDL Tab Follow->FreeFly preserves all view matrix entries");
                Check(PushKey(SDL_SCANCODE_D, true), "W14-B mounted free D press enqueues");
                const auto free_right = mounted_frame(17);
                Check(PushKey(SDL_SCANCODE_D, false), "W14-B mounted free D release enqueues");
                (void)mounted_frame(0);
                Check(free_start && free_right &&
                          free_right->active_camera_eye.x > free_start->active_camera_eye.x,
                    "W14-B mounted free D strafes toward screen-right (+X)");
                Check(PushKey(SDL_SCANCODE_L, true), "W14-B mounted free L press enqueues");
                const auto free_turn = mounted_frame(17);
                Check(PushKey(SDL_SCANCODE_L, false), "W14-B mounted free L release enqueues");
                (void)mounted_frame(0);
                Check(free_right && free_turn &&
                          free_turn->free_fly_pose.yaw < free_right->free_fly_pose.yaw,
                    "W14-B mounted L decreases free yaw to turn toward screen-right");
                Check(app.StepSandbox3D({.mouse_delta_x = 40.0F}, 1.0F / 60.0F).has_value(),
                    "W14-B mounted free mouse-right step succeeds");
                const auto free_mouse = app.sandbox_3d_snapshot();
                Check(free_turn && free_mouse &&
                          free_mouse->free_fly_pose.yaw < free_turn->free_fly_pose.yaw,
                    "W14-B mounted positive mouse dx turns free camera toward screen-right");

                const auto inspected = mounted_tap(SDL_SCANCODE_F11);
                Check(PushKey(SDL_SCANCODE_D, true), "W14-B mounted inspection D press enqueues");
                const auto inspection_right = mounted_frame(17);
                Check(PushKey(SDL_SCANCODE_D, false), "W14-B mounted inspection D release enqueues");
                (void)mounted_frame(0);
                Check(inspected && inspection_right &&
                          inspected->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                          inspection_right->active_camera_eye.x > inspected->active_camera_eye.x &&
                          inspection_right->player_state == inspected->player_state,
                    "W14-B mounted F11 inspector D moves screen-right while preserving player state");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 3U ==
                              gpu_before.textures.resident_slots,
                    "W14-B teardown releases 100% of VUM GPU meshes and both matched TDX + HUD textures with zero leaks");
            }
        }

        const auto check_vum_material_fallback = [&](const bool constrain_residency) {
            auto fallback_content = omega::runtime::StartContent(start_opts);
            auto fallback_config = omega::runtime::ParseConfigText("");
            Check(fallback_content.has_value() && fallback_config.has_value(),
                "W14-B fallback fixture StartContent and config initialize cleanly");
            if (!fallback_content || !fallback_config)
                return;
            omega::runtime::RenderTexturePoolConfig texture_config{};
            if (constrain_residency)
                texture_config.maximum_resident_logical_bytes = single_vum_texture_budget;
            auto fallback_created = Access::CreateSandboxWithTextureConfig(
                std::move(*fallback_config), settings, std::move(*fallback_content),
                false, texture_config,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(fallback_created.has_value(), constrain_residency
                    ? "W14-B constrained secondary VUM texture upload fails soft at boot"
                    : "W14-B missing catalog material fails soft at boot");
            if (!fallback_created)
                return;
            auto app = std::move(*fallback_created);
            const auto gpu_before = Access::HostGpuSnapshot(app);
            const auto snap = app.sandbox_3d_snapshot();
            Check(snap && snap->uses_provisional_vum_visual_meshes &&
                      snap->provisional_visual_mesh_count == 2U &&
                      snap->loaded_level_rendered_cell_count == 2U &&
                      snap->loaded_level_texture_count == 1U &&
                      snap->fallback_visual_mesh_count == 1U && snap->hud_active,
                constrain_residency
                    ? "W14-B partial residency retains both visual source meshes and counts one material fallback"
                    : "W14-B missing catalog material retains both visual source meshes and counts one material fallback");
            Check(snap && snap->mip_texture_count == (constrain_residency ? 0U : 1U) &&
                      snap->mip_level_count == (constrain_residency ? 0U : 2U) &&
                      snap->mip_logical_bytes == (constrain_residency ? 0ULL :
                          (16ULL * 16ULL + 8ULL * 8ULL) * 4ULL) &&
                      snap->mip_omitted_count == (constrain_residency ? 2U : 0U),
                constrain_residency
                    ? "W14-B constrained residency prioritizes both requested bases and reports both omitted lower levels"
                    : "W14-B missing material preserves the remaining resident texture's supplied lower levels");
            if (constrain_residency)
                Check(snap && snap->requested_texture_count == 2U,
                    "W14-B failed secondary GPU upload remains in unique requested texture count");
            const auto run = app.Run(2, -1,
                omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
            const auto commands = Access::ActiveMeshDrawList(app).commands();
            const auto hud = Access::SandboxHudTexture(app);
            Check(run && run->rendered_frames == 2 && commands.size() >= 2U &&
                      commands[0U].mesh.valid() && commands[1U].mesh.valid() &&
                      commands[0U].mesh != commands[1U].mesh &&
                      commands[0U].texture.valid() && commands[1U].texture.valid() &&
                      commands[0U].texture != commands[1U].texture && hud.valid() &&
                      ((commands[0U].texture == hud) != (commands[1U].texture == hud)),
                constrain_residency
                    ? "W14-B nonresident VUM batch binds shared HUD palette without aliasing the remaining resident texture"
                    : "W14-B missing material VUM batch binds shared HUD palette without aliasing the mapped batch");
            Access::ReleaseDiagnosticScene(app);
            const auto gpu_after = Access::HostGpuSnapshot(app);
            Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                      gpu_after.textures.resident_slots + 2U ==
                          gpu_before.textures.resident_slots,
                "W14-B fallback teardown releases both visual batches, resident material, and shared HUD exactly once");
        };

        Check(single_vum_texture_budget > 0ULL,
            "W14-B baseline measures startup plus HUD plus one material texture budget");
        if (single_vum_texture_budget > 0ULL)
            check_vum_material_fallback(true);

        // Keep both VUM material references, but remove TEX_B from the synthetic
        // catalog. This exercises an unmapped source independently of GPU limits.
        const std::array<IsoHogMember, 1U> missing_material_tex_members{
            IsoHogMember{.name = "TEX_A.TDX", .payload = tdx_a},
        };
        iso_root.subdirs[0U].subdirs[0U].files[2U].payload =
            MakeIsoMultiMemberHog(missing_material_tex_members);
        const bool missing_material_written =
            WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root));
        Check(missing_material_written,
            "W14-B synthetic missing material catalog writes cleanly");
        if (missing_material_written)
            check_vum_material_fallback(false);
    }

    std::error_code rm_ec;
    std::filesystem::remove_all(work_dir, rm_ec);
}

[[nodiscard]] double AverageNonClearLuminance(
    const std::span<const omega::runtime::RenderClearColorRgba8> pixels,
    const omega::runtime::RenderClearColorRgba8 clear_color =
        kExpectedTactical3DClearColor) noexcept
{
    double sum = 0.0;
    std::size_t count = 0U;
    for (const auto& pixel : pixels)
    {
        if (pixel != clear_color)
        {
            sum += (static_cast<double>(pixel.red) +
                    static_cast<double>(pixel.green) +
                    static_cast<double>(pixel.blue)) /
                   3.0;
            ++count;
        }
    }
    return count > 0U ? (sum / static_cast<double>(count)) : 0.0;
}

[[nodiscard]] std::vector<std::byte> MakeIsoMultiCellPopWithObjectsSpan(
    const std::span<const std::string> vum_names)
{
    std::vector<std::byte> bytes;
    AppendIsoU32(bytes, 70U);
    AppendIsoText(bytes, "TER:");
    AppendIsoU32(bytes, static_cast<std::uint32_t>(vum_names.size()));
    std::uint32_t observed_index = 10U;
    for (const std::string& vum_name : vum_names)
    {
        AppendIsoU32(bytes, 4U);
        AppendIsoU32(bytes, observed_index);
        observed_index += 10U;
        AppendIsoText(bytes, vum_name);
        bytes.push_back(std::byte{0U});
        while ((bytes.size() % 4U) != 0U)
            bytes.push_back(std::byte{0U});
    }
    AppendIsoText(bytes, "GOB:");

    AppendIsoText(bytes, "NPC:");
    AppendIsoU32(bytes, 1U);
    {
        const std::size_t record_start = bytes.size();
        AppendIsoU32(bytes, 12U);
        AppendIsoU32(bytes, 0x2001U);
        AppendIsoText(bytes, "guard_b.mdl");
        bytes.push_back(std::byte{0U});
        while (((bytes.size() - record_start) % 4U) != 0U)
            bytes.push_back(std::byte{0U});
        AppendIsoU32(bytes, 0xFFFFFF00U);
        AppendIsoU32(bytes, 200U);
        AppendIsoU32(bytes, 100U);
        AppendIsoF32(bytes, 10.0F);
        AppendIsoF32(bytes, 18.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 1.0F);
    }

    AppendIsoText(bytes, "WPN:");
    AppendIsoU32(bytes, 0U);
    AppendIsoText(bytes, "NOD:");
    AppendIsoU32(bytes, 0U);
    AppendIsoText(bytes, "GEN:");
    AppendIsoU32(bytes, 0U);
    AppendIsoText(bytes, "BOX:");
    AppendIsoU32(bytes, 1U);
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeIsoVumMaterialMatchedUsn1Ps2GsColored(
    const std::string_view matched_tex_name,
    const float min_x, const float max_x,
    const float min_y, const float max_y,
    const std::array<std::uint8_t, 3> gs_rgb)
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
    AppendIsoU32(final_payload, 0x70000000U);
    AppendIsoU32(final_payload, 0U);
    AppendIsoU32(final_payload, 0U);
    AppendIsoU32(final_payload, 0U);

    // V4-32 anchors (cmd 0x6C, num=2, imm=0).
    append_vif_code(final_payload, 0x6CU, 2U, 0U);
    AppendIsoF32(final_payload, min_x);
    AppendIsoF32(final_payload, min_y);
    AppendIsoF32(final_payload, 0.0F);
    AppendIsoF32(final_payload, 1.0F);
    AppendIsoF32(final_payload, max_x);
    AppendIsoF32(final_payload, max_y);
    AppendIsoF32(final_payload, 1.0F);
    AppendIsoF32(final_payload, 1.0F);

    // V3-16 positions with USN=1 (cmd 0x69, num=4, imm=0x4000).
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

    // Block-1 V3-8 non-GS stream (strow[3] == 0), superseded by Block-2 below.
    append_vif_code(final_payload, 0x6AU, kVertexCount, 0x4000U);
    for (std::uint8_t i = 0U; i < kVertexCount; ++i)
    {
        final_payload.push_back(std::byte{0x40U});
        final_payload.push_back(std::byte{0x40U});
        final_payload.push_back(std::byte{0x40U});
    }
    pad_to(final_payload, 4U);

    // STMOD=0 + STROW{0, 0, 0, 0x80} marking Block-2 PS2 GS vertex color block.
    append_vif_code(final_payload, 0x05U, 0U, 0U);
    append_vif_code(final_payload, 0x30U, 0U, 0U);
    AppendIsoU32(final_payload, 0U);
    AppendIsoU32(final_payload, 0U);
    AppendIsoU32(final_payload, 0U);
    AppendIsoU32(final_payload, 0x80U);

    // Block-2 V3-8 PS2 GS vertex colors (0..128 domain).
    append_vif_code(final_payload, 0x6AU, kVertexCount, 0x4000U);
    for (std::uint8_t i = 0U; i < kVertexCount; ++i)
    {
        final_payload.push_back(static_cast<std::byte>(gs_rgb[0U]));
        final_payload.push_back(static_cast<std::byte>(gs_rgb[1U]));
        final_payload.push_back(static_cast<std::byte>(gs_rgb[2U]));
    }
    pad_to(final_payload, 4U);

    // V2-16 UVs with USN=1 (cmd 0x65, num=4, imm=0x4000).
    append_vif_code(final_payload, 0x65U, kVertexCount, 0x4000U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 4096U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 0U);
    append_u16(final_payload, 4096U);
    append_u16(final_payload, 4096U);
    append_u16(final_payload, 4096U);

    AppendIsoU32(final_payload, 0x4C43534DU);
    pad_to(final_payload, 16U);
    final_payload.resize(final_payload.size() + 16U, std::byte{0U});

    const std::uint32_t primary_end =
        payload_b + static_cast<std::uint32_t>(final_payload.size());
    std::vector<std::byte> bytes(primary_end + 16U, std::byte{0U});
    WriteIsoText(bytes, 0U, "VUMS");
    WriteFixtureU32(bytes, 4U, 2U);
    WriteFixtureU32(bytes, 12U, 3U);
    WriteFixtureU32(bytes, 16U, 1U);
    WriteFixtureU32(bytes, 20U, 2U);
    WriteFixtureU32(bytes, 24U, 2U);
    WriteFixtureU32(bytes, 28U, 1U);
    WriteFixtureU32(bytes, 80U, names_end);
    WriteFixtureU32(bytes, 84U, materials_end);
    WriteFixtureU32(bytes, 88U, primary_end);
    WriteFixtureU32(bytes, 92U, payload_a);
    WriteFixtureU32(bytes, 96U, payload_b);
    WriteIsoText(bytes, 112U, kUnusedName);
    WriteIsoText(bytes, 112U + kUnusedName.size() + 1U, matched_tex_name);

    auto write_single_mtrl = [&](const std::size_t off, const std::uint32_t name_idx) {
        constexpr std::uint32_t kInactive = 0xFFFFFFFFU;
        WriteIsoText(bytes, off, "MTRL");
        WriteFixtureU32(bytes, off + 56U, name_idx);
        WriteFixtureU32(bytes, off + 60U, kInactive);
        WriteFixtureU32(bytes, off + 64U, kInactive);
        WriteFixtureU32(bytes, off + 68U, kInactive);
        WriteFixtureU32(bytes, off + 72U, 2U);
        WriteFixtureU32(bytes, off + 76U, kInactive);
        WriteFixtureU32(bytes, off + 80U, kInactive);
        WriteFixtureU32(bytes, off + 84U, kInactive);
        WriteFixtureU32(bytes, off + 88U, 1U);
    };
    write_single_mtrl(first_material, 0U);
    write_single_mtrl(second_material, 1U);

    WriteFixtureU32(bytes, metadata_t + 8U, metadata_q);
    WriteFixtureU32(bytes, metadata_t + 12U, 1U);
    WriteFixtureU32(bytes, metadata_q + 4U, payload_a);
    WriteFixtureU32(bytes, payload_a + 4U, payload_b + 16U);
    WriteFixtureU32(bytes, metadata_q + 12U, primary_end - 16U);
    WriteFixtureU32(bytes, metadata_p, primary_end - 12U);
    WriteFixtureU32(bytes, metadata_p + 8U, primary_end - 8U);
    WriteFixtureU32(bytes, metadata_p + 12U, primary_end - 4U);
    std::copy(final_payload.begin(), final_payload.end(),
        bytes.begin() + static_cast<std::ptrdiff_t>(payload_b));
    std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(primary_end), bytes.end(),
        std::byte{0xA5U});
    return bytes;
}

[[nodiscard]] SyntheticIsoDir MakeMaterialCatalogIso(const std::size_t texture_count)
{
    constexpr std::size_t kGridCols = 11U;
    constexpr float kTileSize = 8.0F;

    const std::vector<std::byte> base_tdx = MakeIsoSwizzledIndexed4Tdx32x32();
    const std::vector<std::byte> col_full = MakeIsoWalkableFloorCol(48.0F, 0.0F);
    const std::vector<std::byte> col_tile = MakeIsoWalkableFloorCol(12.0F, 0.0F);

    std::vector<std::string> vum_names;
    std::vector<std::string> cell_hog_names;
    std::vector<std::vector<std::byte>> cell_hog_payloads;
    std::vector<std::string> tex_names;
    vum_names.reserve(texture_count);
    cell_hog_names.reserve(texture_count);
    cell_hog_payloads.reserve(texture_count);
    tex_names.reserve(texture_count);

    for (std::size_t idx = 0U; idx < texture_count; ++idx)
    {
        const std::string suffix =
            (idx < 10U ? "0" : "") + std::to_string(idx);
        const std::string vum_name = "CELL" + suffix + ".VUM";
        const std::string col_name = "FLR" + suffix + ".COL";
        const std::string hog_name = "CELL" + suffix + ".HOG";
        const std::string tga_name = "TEX_" + suffix + ".TGA";
        const std::string tdx_name = "TEX_" + suffix + ".TDX";
        // Member and material names stay unique after the catalog's
        // uppercase, extension-normalized matching (including 100+).
        if (texture_count > 512U)
            Check(vum_name.size() <= 12U && tdx_name.size() <= 12U &&
                      std::find(vum_names.begin(), vum_names.end(), vum_name) ==
                          vum_names.end() &&
                      std::find(tex_names.begin(), tex_names.end(), tdx_name) ==
                          tex_names.end(),
                "W15-B2 generated large-fixture material and VUM names are unique 8.3 members");

        const std::size_t col_i = idx % kGridCols;
        const std::size_t row_i = idx / kGridCols;
        const float x0 = (static_cast<float>(col_i) - 5.5F) * kTileSize;
        const float x1 = x0 + kTileSize;
        const float y0 = (static_cast<float>(row_i) - 2.0F) * kTileSize;
        const float y1 = y0 + kTileSize;

        const std::vector<std::byte> vum_bytes =
            MakeIsoVumMaterialMatchedUsn1Ps2GsColored(
                tga_name, x0, x1, y0, y1,
                std::array<std::uint8_t, 3>{112U, 112U, 112U});
        const std::array<IsoHogMember, 2U> cell_members{
            IsoHogMember{.name = vum_name, .payload = vum_bytes},
            IsoHogMember{
                .name = col_name,
                .payload = (idx == 0U) ? col_full : col_tile,
            },
        };
        cell_hog_payloads.push_back(MakeIsoMultiMemberHog(cell_members, 11U));
        vum_names.push_back(vum_name);
        cell_hog_names.push_back(hog_name);
        tex_names.push_back(tdx_name);
    }

    std::vector<IsoHogMember> data_members;
    std::vector<IsoHogMember> tex_members;
    data_members.reserve(texture_count);
    tex_members.reserve(texture_count);
    for (std::size_t idx = 0U; idx < texture_count; ++idx)
    {
        data_members.push_back(IsoHogMember{
            .name = cell_hog_names[idx],
            .payload = cell_hog_payloads[idx],
        });
        tex_members.push_back(IsoHogMember{
            .name = tex_names[idx],
            .payload = base_tdx,
        });
    }
    const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
    const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
    const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});
    const std::vector<std::byte> pop_bytes =
        MakeIsoMultiCellPopWithObjectsSpan(vum_names);

    SyntheticIsoDir iso_root{
        .name = "",
        .files = {
            SyntheticIsoFile{
                .name = "SYSTEM.CNF",
                .payload = IsoBytes(
                    "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
            },
            SyntheticIsoFile{
                .name = "SCUS_972.64",
                .payload = IsoBytes("synthetic boot placeholder"),
            },
        },
        .subdirs = {
            SyntheticIsoDir{
                .name = "GAMEDATA",
                .files = {},
                .subdirs = {
                    SyntheticIsoDir{
                        .name = "MINSK",
                        .files = {
                            SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                            SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                            SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                            SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                        },
                        .subdirs = {},
                    },
                },
            },
        },
    };

    return iso_root;
}

// Use an independent CTest process for the large dual-resident scene swap.
// This keeps the original GPU test timeout useful on shared workstations.
void TestMaterialResidencyLimits(const omega::runtime::RuntimeSettings& settings)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto work_dir = std::filesystem::temp_directory_path() /
        ("omega-material-limits-" + std::to_string(stamp));
    std::error_code error;
    if (!std::filesystem::create_directory(work_dir, error))
    {
        Check(false, "material residency fixture creates a private directory");
        return;
    }
    // Reuse the exact same project-owned material encoding above to cross
    // the previous 512-draw boundary without weakening the 44-material case.
    constexpr std::size_t kLargeTextureCount = 720U;
    SyntheticIsoDir large_iso_root = MakeMaterialCatalogIso(kLargeTextureCount);
    auto overflow_source = MakeMaterialCatalogIso(kLargeTextureCount + 1U);
    auto& overflow_level = overflow_source.subdirs[0U].subdirs[0U];
    overflow_level.name = "ITALY";
    large_iso_root.subdirs[0U].subdirs.push_back(std::move(overflow_level));
    const auto& large_files = large_iso_root.subdirs[0U].subdirs[0U].files;
    Check(large_files[0U].payload.size() > 0U &&
              large_files[1U].payload.size() > 0U &&
              large_files[2U].payload.size() > 0U &&
              large_files[0U].payload.size() <
                  std::numeric_limits<std::uint32_t>::max() &&
              large_files[1U].payload.size() <
                  std::numeric_limits<std::uint32_t>::max() &&
              large_files[2U].payload.size() <
                  std::numeric_limits<std::uint32_t>::max(),
        "W15-B2 720-material POP and HOG fixtures fit their encoded 32-bit sizes");
    const std::filesystem::path large_iso_path =
        work_dir / "synthetic_w15b_720tex_vum.iso";
    const bool large_written = WriteFixtureBytes(
        large_iso_path, BuildSyntheticIso9660Image(large_iso_root));
    Check(large_written, "W15-B2 720-texture VUM ISO9660 image writes cleanly");
    if (large_written)
    {
        omega::runtime::LaunchOptions large_opts{};
        large_opts.data_root = large_iso_path;
        large_opts.level_code = "MINSK";
        auto large_started = omega::runtime::StartContent(large_opts);
        auto large_config = omega::runtime::ParseConfigText("");
        Check(large_started.has_value() && large_config.has_value(),
            "W15-B2 720-texture synthetic catalog and config initialize cleanly");
        if (large_started && large_config)
        {
            auto large_created = Access::CreateSandbox(std::move(*large_config),
                settings, std::move(*large_started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(large_created.has_value(),
                "W15-B2 sandbox boots 720 distinct material bindings with default budgets");
            if (large_created)
            {
                auto app = std::move(*large_created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                Check(snap && snap->uses_provisional_vum_visual_meshes &&
                          snap->uses_vum_vertex_lighting &&
                          snap->requested_texture_count == kLargeTextureCount &&
                          snap->loaded_level_texture_count == kLargeTextureCount &&
                          snap->level_mesh_count == kLargeTextureCount &&
                          snap->fallback_visual_mesh_count == 0U,
                    "W15-B2 all 720 unique requested materials are resident in 720 visual batches without fallback");
                const auto run = app.Run(2, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                const auto cmds = Access::ActiveMeshDrawList(app).commands();
                std::vector<omega::runtime::RenderTextureHandle> unique_textures;
                unique_textures.reserve(kLargeTextureCount);
                bool all_valid = cmds.size() >= kLargeTextureCount;
                const auto hud = Access::SandboxHudTexture(app);
                for (std::size_t i = 0U; all_valid && i < kLargeTextureCount; ++i)
                {
                    all_valid = cmds[i].mesh.valid() && cmds[i].texture.valid() &&
                        cmds[i].texture != hud;
                    if (std::find(unique_textures.begin(), unique_textures.end(),
                            cmds[i].texture) == unique_textures.end())
                        unique_textures.push_back(cmds[i].texture);
                }
                const auto frame = Access::CaptureCurrentFrame(app);
                Check(run && run->rendered_frames == 2 && all_valid &&
                          unique_textures.size() == kLargeTextureCount &&
                          frame && !frame->empty() && CountNonClearPixels(*frame) > 0U,
                    "W15-B2 live frame publishes more than 512 distinct material handles and captures non-clear pixels");
                const auto switched = app.SwitchSandbox3DLevel("ITALY");
                const auto overflow = app.sandbox_3d_snapshot();
                const auto overflow_draws = Access::ActiveMeshDrawList(app).commands();
                Check(switched && overflow && overflow->active_level_code == "ITALY" &&
                          overflow->requested_texture_count == kLargeTextureCount + 1U &&
                          overflow->loaded_level_texture_count == kLargeTextureCount &&
                          overflow->fallback_visual_mesh_count == 1U &&
                          overflow->level_mesh_count == kLargeTextureCount + 1U &&
                          overflow_draws.size() > kLargeTextureCount &&
                          overflow_draws[kLargeTextureCount].texture == Access::SandboxHudTexture(app) &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              gpu_before.textures.resident_slots,
                    "W15-B2 a full replacement scene can stage alongside the prior one and keep the overflow material neutral");
                const auto restored = app.SwitchSandbox3DLevel("MINSK");
                const auto after_restore = app.sandbox_3d_snapshot();
                Check(restored && after_restore && after_restore->active_level_code == "MINSK" &&
                          after_restore->fallback_visual_mesh_count == 0U &&
                          after_restore->loaded_level_texture_count == kLargeTextureCount &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              gpu_before.textures.resident_slots,
                    "W15-B2 returning to the full catalog restores all mappings without growing the texture pool");
                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + (kLargeTextureCount + 1U) ==
                              gpu_before.textures.resident_slots,
                    "W15-B2 teardown releases all 720 VUM batches and 720 material plus HUD textures without leaks");
            }
        }
    }
    std::filesystem::remove_all(work_dir, error);
    Check(!error, "material residency fixture releases temporary data");
}

void TestWave15JumpVertexLightingAndHighCapacityVum(
    const omega::runtime::RuntimeSettings& settings)
{
    // 28. Wave 15-2 end-to-end tests:
    //     (W15-A) Dedicated Spacebar jump in --3d-sandbox (Space -> Jump, never Fire;
    //             LMB/F -> Fire), grounded upward impulse, mid-air double-jump rejection,
    //             clean landing, cover disengagement on jump, and zero-shot isolation.
    //     (W15-B) PS2 GS V3-8 Block-2 per-vertex lighting modulation on live D3D12
    //             (bright > shadowed non-clear luminance) and 44-texture 1:1 VUM
    //             residency exceeding the old 36-texture / 40-mesh caps with zero leaks.

    // Test W15-A: Spacebar Jump + Grounded Physics + Zero-Shot Isolation.
    {
        auto cfg = omega::runtime::ParseConfigText("");
        Check(cfg.has_value(), "W15-A empty config parses cleanly");
        if (cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(), "W15-A OmegaApp --3d-sandbox creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);

                Check(!Access::HasInputBinding(app, omega::runtime::InputDevice::Keyboard,
                          static_cast<std::uint16_t>(SDL_SCANCODE_SPACE),
                          omega::app::kDebugFireAction) &&
                          Access::HasInputBinding(app, omega::runtime::InputDevice::Keyboard,
                              static_cast<std::uint16_t>(SDL_SCANCODE_SPACE),
                              Access::SandboxJumpAction()) &&
                          Access::HasInputBinding(app, omega::runtime::InputDevice::MouseButton,
                              static_cast<std::uint16_t>(SDL_BUTTON_LEFT),
                              omega::app::kDebugFireAction) &&
                          Access::HasInputBinding(app, omega::runtime::InputDevice::Keyboard,
                              static_cast<std::uint16_t>(SDL_SCANCODE_F),
                              omega::app::kDebugFireAction),
                    "W15-A --3d-sandbox binds Space to Jump (not Fire) while keeping LMB and F bound to Fire");

                const auto initial = app.sandbox_3d_snapshot();
                Check(initial.has_value() && initial->player_state.grounded,
                    "W15-A player starts grounded before jump");
                if (initial)
                {
                    const float spawn_z = initial->player_state.position.z;
                    constexpr float kDt = 1.0F / 60.0F;

                    auto jump_step = app.StepSandbox3D({.jump_pressed = true}, kDt);
                    const auto after_jump = app.sandbox_3d_snapshot();
                    Check(jump_step.has_value() && after_jump.has_value() &&
                              after_jump->player_shots_fired == 0U &&
                              !after_jump->player_state.grounded &&
                              after_jump->player_state.velocity.z > 10.0F &&
                              after_jump->player_state.position.z > spawn_z + 0.1F,
                        "W15-A grounded jump launches player upward with zero shots fired");

                    float peak_z = after_jump ? after_jump->player_state.position.z : spawn_z;
                    bool steps_ok = true;
                    for (int s = 0; s < 10; ++s)
                    {
                        if (!app.StepSandbox3D({}, kDt))
                        {
                            steps_ok = false;
                            break;
                        }
                        if (const auto mid = app.sandbox_3d_snapshot())
                            peak_z = std::max(peak_z, mid->player_state.position.z);
                    }
                    const auto before_midair_jump = app.sandbox_3d_snapshot();
                    const auto midair_step = app.StepSandbox3D({.jump_pressed = true}, kDt);
                    const auto after_midair_jump = app.sandbox_3d_snapshot();
                    Check(steps_ok && midair_step.has_value() &&
                              before_midair_jump.has_value() && after_midair_jump.has_value() &&
                              !before_midair_jump->player_state.grounded &&
                              !after_midair_jump->player_state.grounded &&
                              after_midair_jump->player_state.velocity.z <
                                  before_midair_jump->player_state.velocity.z &&
                              after_midair_jump->player_shots_fired == 0U,
                        "W15-A mid-air jump_pressed does not double-jump or fire");

                    if (after_midair_jump)
                        peak_z = std::max(peak_z, after_midair_jump->player_state.position.z);
                    for (int s = 0; s < 90; ++s)
                    {
                        if (!app.StepSandbox3D({}, kDt))
                        {
                            steps_ok = false;
                            break;
                        }
                        if (const auto cur = app.sandbox_3d_snapshot())
                            peak_z = std::max(peak_z, cur->player_state.position.z);
                    }
                    const auto landed = app.sandbox_3d_snapshot();
                    Check(steps_ok && landed.has_value() &&
                              peak_z >= spawn_z + 3.0F &&
                              landed->player_state.grounded &&
                              std::fabs(landed->player_state.position.z - spawn_z) < 0.05F &&
                              landed->player_shots_fired == 0U,
                        "W15-A jump arc reaches >= +3.0 peak height and lands cleanly back on floor with zero shots");

                    // Verify jump also exits tactical cover cleanly before launching.
                    Access::SetSandboxPlayerPosition(app,
                        omega::asset::Float3IR{.x = -18.0F, .y = 6.0F, .z = spawn_z});
                    const auto snap_cover =
                        app.StepSandbox3D({.toggle_cover_pressed = true}, kDt);
                    const auto in_cover = app.sandbox_3d_snapshot();
                    const auto cover_jump =
                        app.StepSandbox3D({.jump_pressed = true}, kDt);
                    const auto after_cover_jump = app.sandbox_3d_snapshot();
                    Check(snap_cover.has_value() && in_cover.has_value() &&
                              in_cover->player_in_cover &&
                              cover_jump.has_value() && after_cover_jump.has_value() &&
                              !after_cover_jump->player_in_cover &&
                              !after_cover_jump->player_state.grounded &&
                              after_cover_jump->player_state.velocity.z > 10.0F &&
                              after_cover_jump->player_shots_fired == 0U,
                        "W15-A jumping while in cover disengages cover cleanly and launches upward");
                }

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W15-A teardown releases 100% of GPU meshes and textures cleanly");
            }
        }
    }

    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-w15-2-vum-lit-44tex-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(work_dir, dir_ec);
    Check(!dir_ec, "W15-B temp directory creates cleanly");
    if (dir_ec)
        return;

    // Test W15-B1: PS2 GS V3-8 Block-2 vertex lighting modulation (bright vs shadowed).
    {
        auto render_vum_lit_iso = [&](const std::string_view tag,
                                      const std::array<std::uint8_t, 3> gs_rgb,
                                      double& out_avg_luma,
                                      std::size_t& out_non_clear) -> bool {
            const std::vector<std::byte> col0 = MakeIsoWalkableFloorCol(40.0F, 0.0F);
            const std::vector<std::byte> col1 = MakeIsoWalkableFloorCol(30.0F, 0.0F);
            const std::vector<std::byte> vum0 = MakeIsoVumMaterialMatchedUsn1Ps2GsColored(
                "TEX_A.TGA", -40.0F, 0.0F, -40.0F, 40.0F, gs_rgb);
            const std::vector<std::byte> vum1 = MakeIsoVumMaterialMatchedUsn1Ps2GsColored(
                "TEX_B.TGA", 0.0F, 40.0F, -40.0F, 40.0F, gs_rgb);

            const std::array<IsoHogMember, 2U> cell0_members{
                IsoHogMember{.name = "CELL0.VUM", .payload = vum0},
                IsoHogMember{.name = "FLOOR0.COL", .payload = col0},
            };
            const std::array<IsoHogMember, 2U> cell1_members{
                IsoHogMember{.name = "CELL1.VUM", .payload = vum1},
                IsoHogMember{.name = "FLOOR1.COL", .payload = col1},
            };
            const std::vector<std::byte> cell0_hog = MakeIsoMultiMemberHog(cell0_members, 11U);
            const std::vector<std::byte> cell1_hog = MakeIsoMultiMemberHog(cell1_members, 11U);
            const std::array<IsoHogMember, 2U> data_members{
                IsoHogMember{.name = "CELL0.HOG", .payload = cell0_hog},
                IsoHogMember{.name = "CELL1.HOG", .payload = cell1_hog},
            };
            const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
            const std::vector<std::byte> pop_bytes =
                MakeIsoMultiCellPopWithObjects({"CELL0.VUM", "CELL1.VUM"});

            const std::vector<std::byte> tdx_a = MakeIsoSwizzledIndexed8Tdx32x32();
            const std::vector<std::byte> tdx_b = MakeIsoSwizzledIndexed4Tdx32x32();
            const std::array<IsoHogMember, 2U> tex_members{
                IsoHogMember{.name = "TEX_A.TDX", .payload = tdx_a},
                IsoHogMember{.name = "TEX_B.TDX", .payload = tdx_b},
            };
            const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
            const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});

            SyntheticIsoDir iso_root{
                .name = "",
                .files = {
                    SyntheticIsoFile{
                        .name = "SYSTEM.CNF",
                        .payload = IsoBytes(
                            "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                    },
                    SyntheticIsoFile{
                        .name = "SCUS_972.64",
                        .payload = IsoBytes("synthetic boot placeholder"),
                    },
                },
                .subdirs = {
                    SyntheticIsoDir{
                        .name = "GAMEDATA",
                        .files = {},
                        .subdirs = {
                            SyntheticIsoDir{
                                .name = "MINSK",
                                .files = {
                                    SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                                    SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                                    SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                                    SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                                },
                                .subdirs = {},
                            },
                        },
                    },
                },
            };

            const std::filesystem::path iso_path =
                work_dir / ("synthetic_w15b_" + std::string(tag) + ".iso");
            if (!WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)))
                return false;

            omega::runtime::LaunchOptions start_opts{};
            start_opts.data_root = iso_path;
            start_opts.level_code = "MINSK";
            auto started = omega::runtime::StartContent(start_opts);
            auto cfg = omega::runtime::ParseConfigText("");
            if (!started || !cfg)
                return false;

            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            if (!created)
                return false;

            auto app = std::move(*created);
            const auto gpu_before = Access::HostGpuSnapshot(app);
            const auto snap = app.sandbox_3d_snapshot();
            const bool snap_ok = snap.has_value() &&
                                 snap->uses_loaded_level_geometry &&
                                 snap->uses_provisional_vum_visual_meshes &&
                                 snap->uses_vum_vertex_lighting &&
                                 snap->loaded_level_texture_count == 2U &&
                                 snap->player_state.grounded;

            auto run2 = app.Run(2, -1,
                omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
            auto frame = Access::CaptureCurrentFrame(app);
            bool frame_ok = run2.has_value() && run2->rendered_frames == 2 &&
                            frame.has_value() && !frame->empty();
            if (frame_ok)
            {
                out_non_clear = CountNonClearPixels(*frame);
                out_avg_luma = AverageNonClearLuminance(*frame);
            }

            Access::ReleaseDiagnosticScene(app);
            const auto gpu_after = Access::HostGpuSnapshot(app);
            const bool leak_free =
                Access::HostMeshSnapshot(app).resident_slots == 0U &&
                gpu_after.textures.resident_slots + 3U ==
                    gpu_before.textures.resident_slots;
            return snap_ok && frame_ok && leak_free;
        };

        double bright_luma = 0.0;
        double dim_luma = 0.0;
        std::size_t bright_non_clear = 0U;
        std::size_t dim_non_clear = 0U;
        const bool bright_ok = render_vum_lit_iso(
            "bright", std::array<std::uint8_t, 3>{128U, 128U, 128U},
            bright_luma, bright_non_clear);
        const bool dim_ok = render_vum_lit_iso(
            "shadowed", std::array<std::uint8_t, 3>{12U, 12U, 12U},
            dim_luma, dim_non_clear);
        Check(bright_ok && dim_ok &&
                  bright_non_clear > 0U && dim_non_clear > 0U &&
                  bright_luma > dim_luma + 10.0,
            "W15-B1 PS2 GS Block-2 VUM vertex colors modulate live D3D12 luminance (bright > shadowed) with zero GPU leaks");
    }

    // Test W15-B2: 44-Texture 1:1 High-Capacity VUM ISO (exceeds old 36-texture / 40-mesh caps).
    {
        constexpr std::size_t kTextureCount = 44U;
        SyntheticIsoDir iso_root = MakeMaterialCatalogIso(kTextureCount);

        const std::filesystem::path iso_path = work_dir / "synthetic_w15b_44tex_vum.iso";
        Check(WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)),
            "W15-B2 44-texture high-capacity VUM ISO9660 image writes cleanly");

        omega::runtime::LaunchOptions start_opts{};
        start_opts.data_root = iso_path;
        start_opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(start_opts);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(started.has_value() && cfg.has_value(),
            "W15-B2 44-texture VUM ISO StartContent and config initialize cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(),
                "W15-B2 OmegaApp --3d-sandbox boots 44-texture 1:1 VUM world with default pool configs");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() &&
                          snap->uses_loaded_level_geometry &&
                          snap->uses_provisional_vum_visual_meshes &&
                          snap->uses_vum_vertex_lighting &&
                          snap->loaded_level_texture_count == kTextureCount &&
                          snap->level_mesh_count == kTextureCount &&
                          snap->player_state.grounded,
                    "W15-B2 sandbox loads all 44 distinct TDX textures into 44 1:1 VUM batches (> old 36/40 cap)");

                auto run2 = app.Run(2, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                const auto& draw_list = Access::ActiveMeshDrawList(app);
                const auto cmds = draw_list.commands();
                std::vector<omega::runtime::RenderTextureHandle> unique_textures;
                unique_textures.reserve(kTextureCount);
                bool all_valid = cmds.size() >= kTextureCount;
                for (std::size_t i = 0U; all_valid && i < kTextureCount; ++i)
                {
                    if (!cmds[i].texture.valid())
                    {
                        all_valid = false;
                        break;
                    }
                    if (std::find(unique_textures.begin(), unique_textures.end(),
                            cmds[i].texture) == unique_textures.end())
                    {
                        unique_textures.push_back(cmds[i].texture);
                    }
                }
                auto frame = Access::CaptureCurrentFrame(app);
                Check(run2.has_value() && run2->rendered_frames == 2 &&
                          all_valid && unique_textures.size() == kTextureCount &&
                          frame.has_value() && !frame->empty() &&
                          CountNonClearPixels(*frame) > 0U,
                    "W15-B2 ActiveMeshDrawList binds 44 distinct GPU texture handles and live D3D12 frame is non-clear");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + (kTextureCount + 1U) ==
                              gpu_before.textures.resident_slots,
                    "W15-B2 teardown releases all 44 VUM GPU meshes and 44 TDX + 1 HUD textures with zero leaks");
            }
        }
    }

    std::error_code rm_ec;
    std::filesystem::remove_all(work_dir, rm_ec);
}

[[nodiscard]] std::vector<std::byte> MakeIsoPopMultiNpcAndNav()
{
    std::vector<std::byte> bytes;
    AppendIsoU32(bytes, 70U);
    AppendIsoText(bytes, "TER:");
    AppendIsoU32(bytes, 1U);
    AppendIsoU32(bytes, 4U);
    AppendIsoU32(bytes, 10U);
    AppendIsoText(bytes, "CELLA.VUM");
    bytes.push_back(std::byte{0U});
    while ((bytes.size() % 4U) != 0U)
        bytes.push_back(std::byte{0U});
    AppendIsoText(bytes, "GOB:");

    // 9 NPC records: 6 valid distinct walkable spawns + 1 too close to player
    // (< 5 units) + 1 duplicate overlap (< 2 units from NPC 1) + 1 out-of-bounds outlier.
    AppendIsoText(bytes, "NPC:");
    AppendIsoU32(bytes, 9U);
    auto append_npc = [&](const std::uint32_t id, const std::string_view model,
                          const float x, const float y, const float z) {
        const std::size_t record_start = bytes.size();
        AppendIsoU32(bytes, 12U);
        AppendIsoU32(bytes, id);
        AppendIsoText(bytes, model);
        bytes.push_back(std::byte{0U});
        while (((bytes.size() - record_start) % 4U) != 0U)
            bytes.push_back(std::byte{0U});
        AppendIsoU32(bytes, 0xFFFFFF00U);
        AppendIsoU32(bytes, 200U);
        AppendIsoU32(bytes, 100U);
        AppendIsoF32(bytes, x);
        AppendIsoF32(bytes, y);
        AppendIsoF32(bytes, z);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 0.0F);
        AppendIsoF32(bytes, 1.0F);
    };
    append_npc(0x2001U, "guard_1.mdl", 12.0F, 12.0F, 0.0F);
    append_npc(0x2002U, "guard_2.mdl", -14.0F, 16.0F, 0.0F);
    append_npc(0x2003U, "guard_3.mdl", 20.0F, -14.0F, 0.0F);
    append_npc(0x2004U, "guard_4.mdl", -20.0F, -14.0F, 0.0F);
    append_npc(0x2005U, "guard_5.mdl", 0.0F, 26.0F, 0.0F);
    append_npc(0x2006U, "guard_6.mdl", 0.0F, -24.0F, 0.0F);
    append_npc(0x2007U, "guard_close.mdl", 1.5F, 1.5F, 0.0F);
    append_npc(0x2008U, "guard_dup.mdl", 12.5F, 12.5F, 0.0F);
    append_npc(0x2009U, "guard_oob.mdl", 250.0F, 250.0F, 0.0F);

    AppendIsoText(bytes, "WPN:");
    AppendIsoU32(bytes, 0U);

    // 8 NOD: nav nodes: nodes 0..4 have explicit adjacency links; nodes 5..7 have
    // zero links so unlinked greedy proximity fallback is also exercised end-to-end.
    AppendIsoText(bytes, "NOD:");
    AppendIsoU32(bytes, 8U);
    auto append_nod = [&](const std::uint32_t id, const float x, const float y,
                          const std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> links) {
        AppendIsoU32(bytes, 12U);
        AppendIsoU32(bytes, id);
        AppendIsoU32(bytes, 0U);
        AppendIsoU32(bytes, 0U);
        AppendIsoF32(bytes, x);
        AppendIsoF32(bytes, y);
        AppendIsoF32(bytes, 0.0F);
        for (int i = 0; i < 6; ++i)
            AppendIsoF32(bytes, 0.0F);
        AppendIsoU32(bytes, static_cast<std::uint32_t>(links.size()));
        for (const auto& [neighbor, weight] : links)
        {
            AppendIsoU32(bytes, neighbor);
            AppendIsoU32(bytes, weight);
        }
    };
    append_nod(300U, 14.0F, 12.0F, {{1U, 10U}});
    append_nod(301U, 22.0F, 12.0F, {{2U, 10U}, {0U, 10U}});
    append_nod(302U, 22.0F, 22.0F, {{0U, 10U}, {1U, 10U}});
    append_nod(303U, -16.0F, 16.0F, {{4U, 10U}});
    append_nod(304U, -24.0F, 24.0F, {{3U, 10U}});
    append_nod(305U, 22.0F, -18.0F, {});
    append_nod(306U, 14.0F, -24.0F, {});
    append_nod(307U, -10.0F, -20.0F, {});

    AppendIsoText(bytes, "GEN:");
    AppendIsoU32(bytes, 0U);
    AppendIsoText(bytes, "BOX:");
    AppendIsoU32(bytes, 1U);
    return bytes;
}

[[nodiscard]] std::vector<std::byte> MakeIsoIndexed8CutoutOrZeroAlphaTdx16x16(
    const bool all_zero_alpha, const bool solid_black = false)
{
    constexpr std::uint16_t kWidth = 16U;
    constexpr std::uint16_t kHeight = 16U;
    constexpr std::uint32_t kDescriptorBytes = 128U;
    constexpr std::uint32_t kPrimaryBase = 0xA0U;
    constexpr std::uint32_t kSecondaryBase = 0x20U;
    constexpr std::uint32_t kPaletteTarget = kSecondaryBase + kDescriptorBytes + 128U;
    constexpr std::uint32_t kPrimaryStart = kPrimaryBase + kDescriptorBytes + 0x400U;
    constexpr std::uint32_t kPrimaryBytes = static_cast<std::uint32_t>(kWidth) * kHeight;
    constexpr std::uint32_t kStride = kPrimaryStart + kPrimaryBytes;

    std::vector<std::byte> bytes(64U, std::byte{0U});
    WriteFixtureU16(bytes, 0x00U, 5U);
    WriteFixtureU16(bytes, 0x02U, 1U);
    WriteFixtureU16(bytes, 0x04U, kWidth);
    WriteFixtureU16(bytes, 0x06U, kHeight);
    WriteFixtureU16(bytes, 0x08U, 8U);
    WriteFixtureU16(bytes, 0x0AU, 0x13U);
    WriteFixtureU16(bytes, 0x0CU, 2U);
    WriteFixtureU16(bytes, 0x0EU, 1U);
    WriteFixtureU16(bytes, 0x10U, 16U);
    WriteFixtureU16(bytes, 0x12U, 16U);
    WriteFixtureU16(bytes, 0x14U, 32U);
    WriteFixtureU16(bytes, 0x18U, 1U);
    WriteFixtureU16(bytes, 0x1AU, 4U);
    WriteFixtureU16(bytes, 0x22U, 1U);
    WriteFixtureU16(bytes, 0x24U, 1U);
    WriteFixtureU16(bytes, 0x26U, 1U);
    WriteFixtureU16(bytes, 0x34U, static_cast<std::uint16_t>(kDescriptorBytes));
    WriteFixtureU16(bytes, 0x36U, 128U);
    WriteFixtureU32(bytes, 0x38U, kStride);

    std::vector<std::byte> block(kStride, std::byte{0U});
    WriteFixtureU32(block, 0x00U, 0x20U);
    WriteFixtureU32(block, 0x14U, 0x20U);
    WriteFixtureU32(block, 0x18U, kPrimaryBase);
    WriteFixtureU32(block, 0x1CU, kSecondaryBase);

    constexpr std::size_t kPrimaryObj = kPrimaryBase + 0x20U;
    WriteFixtureU32(block, kPrimaryObj + 0x04U, 0x13U << 24U);
    WriteFixtureU32(block, kPrimaryObj + 0x20U, kWidth);
    WriteFixtureU32(block, kPrimaryObj + 0x24U, kHeight);
    WriteFixtureU32(block, kPrimaryObj + 0x40U, kPrimaryBytes / 4U);
    WriteFixtureU32(block, kPrimaryObj + 0x54U, 0U);

    constexpr std::size_t kPaletteObj = kSecondaryBase + 0x20U;
    WriteFixtureU32(block, kPaletteObj + 0x04U, 0U);
    WriteFixtureU32(block, kPaletteObj + 0x20U, 16U);
    WriteFixtureU32(block, kPaletteObj + 0x24U, 16U);
    WriteFixtureU32(block, kPaletteObj + 0x40U, 256U);
    WriteFixtureU32(block, kPaletteObj + 0x54U, 0U);

    for (std::uint32_t entry = 0U; entry < 256U; ++entry)
    {
        const std::size_t off = kPaletteTarget + static_cast<std::size_t>(entry) * 4U;
        if (solid_black)
        {
            // Reuse the established Indexed8/GS layout for both a blank layer
            // (RGBA all zero) and its opaque-black control (GS alpha 0x80).
            block[off + 0U] = std::byte{0U};
            block[off + 1U] = std::byte{0U};
            block[off + 2U] = std::byte{0U};
            block[off + 3U] = all_zero_alpha ? std::byte{0U} : std::byte{0x80U};
        }
        else if (all_zero_alpha)
        {
            // All-zero alpha palette with distinct magenta hues so safety net
            // must lift alpha -> 255 for the surface to survive clip(a - 0.25).
            block[off + 0U] = std::byte{entry == 0U ? static_cast<std::uint8_t>(220U)
                                                    : static_cast<std::uint8_t>(185U)};
            block[off + 1U] = std::byte{20U};
            block[off + 2U] = std::byte{entry == 0U ? static_cast<std::uint8_t>(220U)
                                                    : static_cast<std::uint8_t>(205U)};
            block[off + 3U] = std::byte{0x00U};
        }
        else if (entry == 0U)
        {
            // Transparent cutout entry (alpha == 0x00).
            block[off + 0U] = std::byte{0U};
            block[off + 1U] = std::byte{0U};
            block[off + 2U] = std::byte{0U};
            block[off + 3U] = std::byte{0x00U};
        }
        else
        {
            // PS2 GS opaque red entry (0x80 -> Ps2GsDoubleClamped -> 255).
            block[off + 0U] = std::byte{240U};
            block[off + 1U] = std::byte{20U};
            block[off + 2U] = std::byte{20U};
            block[off + 3U] = std::byte{0x80U};
        }
    }
    for (std::uint32_t y = 0U; y < kHeight; ++y)
    {
        for (std::uint32_t x = 0U; x < kWidth; ++x)
        {
            // Two large horizontal bands (top half = index 0, bottom half = index 1)
            // so linear filtering keeps crisp cutout and opaque regions.
            block[kPrimaryStart + y * kWidth + x] =
                std::byte{y < (kHeight / 2U) ? static_cast<std::uint8_t>(0U)
                                             : static_cast<std::uint8_t>(1U)};
        }
    }

    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

void TestWave16MouseLookPopNpcsAndGsAlpha(
    const omega::runtime::RuntimeSettings& settings)
{
    // 29. Wave 16:
    //     (1) Smooth third-person mouse-look yaw & pitch, clamp bounds, NaN/Inf
    //         rejection, capture toggle/release, Tab Follow->FreeFly continuity
    //         with nonzero follow_pitch_offset, F6/F7 checkpoint save/restore,
    //         and M-key / focus-loss handling.
    //     (2) Real POP multi-NPC placement (filtering out-of-bounds, overlap,
    //         and too-close spawns), .COL floor snapping, explicit NOD: link
    //         chains + unlinked proximity fallback patrolling, and full draw list.
    //     (3) PS2 GS alpha scaling (Ps2GsDoubleClamped) + all-zero-alpha safety
    //         net rendering cleanly under live D3D12 with zero GPU leaks.
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-w16-mouselook-pop-alpha-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(work_dir, dir_ec);
    Check(!dir_ec, "W16 temp directory creates cleanly");
    if (dir_ec)
        return;

    // Part 1: Smooth third-person mouse-look, pitch clamp, Tab continuity, F6/F7.
    {
        auto cfg = omega::runtime::ParseConfigText("");
        Check(cfg.has_value(), "W16-1 sandbox config parses");
        if (cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(), "W16-1 synthetic sandbox boots cleanly");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                Check(Access::HasInputBinding(app,
                          omega::runtime::InputDevice::Keyboard,
                          static_cast<std::uint16_t>(SDL_SCANCODE_M),
                          Access::SandboxMouseLookToggleAction()),
                    "W16-1 sandbox binds 'M' strictly to kSandboxMouseLookToggleAction");

                const auto snap0 = app.sandbox_3d_snapshot();
                Check(snap0.has_value() &&
                          !snap0->mouse_look_captured &&
                          std::fabs(snap0->follow_pitch_offset) < 1e-6F &&
                          !Access::HostRelativeMouseMode(app),
                    "W16-1 mouse_look_captured defaults false and follow_pitch_offset defaults 0");

                auto enter_play = app.Run(1, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                Check(enter_play.has_value() &&
                          !app.sandbox_3d_snapshot()->mouse_look_captured &&
                          !Access::HostRelativeMouseMode(app),
                    "W16-1 entering DiagnosticPlay keeps relative mouse mode disengaged by default");

                constexpr float kDt = 1.0F / 60.0F;
                Check(app.StepSandbox3D({.toggle_mouse_look_capture = true}, kDt).has_value() &&
                          app.sandbox_3d_snapshot()->mouse_look_captured,
                    "W16-1 toggle_mouse_look_capture engages mouse_look_captured");
                Check(app.StepSandbox3D({.release_mouse_look_capture = true}, kDt).has_value() &&
                          !app.sandbox_3d_snapshot()->mouse_look_captured,
                    "W16-1 release_mouse_look_capture disengages mouse_look_captured");

                const auto before_nan = app.sandbox_3d_snapshot();
                Check(app.StepSandbox3D(
                          {.mouse_delta_x = std::numeric_limits<float>::quiet_NaN(),
                              .mouse_delta_y = std::numeric_limits<float>::infinity()},
                          kDt)
                          .has_value(),
                    "W16-1 StepSandbox3D ignores non-finite mouse deltas safely");
                const auto after_nan = app.sandbox_3d_snapshot();
                Check(before_nan && after_nan &&
                          std::fabs(after_nan->player_yaw - before_nan->player_yaw) < 1e-6F &&
                          std::fabs(after_nan->follow_pitch_offset -
                                    before_nan->follow_pitch_offset) < 1e-6F,
                    "W16-1 NaN/Inf mouse deltas leave yaw and follow_pitch_offset unchanged");

                // Smooth yaw & pitch response in ThirdPersonFollow: +dx turns right, -dy looks up.
                const float base_elev = std::atan2(8.0F, 16.0F);
                const float expected_pitch_max = base_elev - 0.08F;
                const float expected_pitch_min = base_elev - 1.25F;
                const float yaw_start = after_nan->player_yaw;
                const float eye_z_start = after_nan->active_camera_eye.z;
                for (int i = 0; i < 6; ++i)
                {
                    Check(app.StepSandbox3D(
                              {.mouse_delta_x = 30.0F, .mouse_delta_y = -25.0F}, kDt)
                              .has_value(),
                        "W16-1 mouse-look step succeeds");
                }
                const auto after_look = app.sandbox_3d_snapshot();
                Check(after_look.has_value() &&
                          after_look->player_yaw < yaw_start - 0.10F &&
                          after_look->follow_pitch_offset > 0.10F &&
                          after_look->follow_pitch_offset <= expected_pitch_max + 1e-5F &&
                          after_look->active_camera_eye.z < eye_z_start - 0.5F,
                    "W16-1 mouse +dx/-dy smoothly turns right and tilts follow camera upward");

                // Pitch clamps cleanly to zero-deadzone elevation-matched bounds
                // [atan2(8,16)-1.25, atan2(8,16)-0.08] with immediate downward reversal response.
                for (int i = 0; i < 25; ++i)
                    static_cast<void>(app.StepSandbox3D({.mouse_delta_y = -400.0F}, kDt));
                const auto at_max_pitch = app.sandbox_3d_snapshot();
                Check(at_max_pitch.has_value() &&
                          std::fabs(at_max_pitch->follow_pitch_offset - expected_pitch_max) < 1e-4F,
                    "W16-1 upward mouse pitch clamps cleanly at zero-deadzone max elevation offset");

                // Reset smoothing velocity and prove the VERY FIRST downward step moves eye.z
                // immediately with zero reversal deadzone/backlash.
                static_cast<void>(
                    app.StepSandbox3D({.release_mouse_look_capture = true}, kDt));
                Check(app.StepSandbox3D({.mouse_delta_y = 25.0F}, kDt).has_value(),
                    "W16-1 single downward step from max pitch succeeds");
                const auto after_first_down = app.sandbox_3d_snapshot();
                Check(after_first_down.has_value() &&
                          after_first_down->follow_pitch_offset <
                              at_max_pitch->follow_pitch_offset - 0.01F &&
                          after_first_down->active_camera_eye.z >
                              at_max_pitch->active_camera_eye.z + 0.15F,
                    "W16-1 first downward mouse step from max upward pitch immediately raises camera eye with zero deadzone");

                static_cast<void>(
                    app.StepSandbox3D({.release_mouse_look_capture = true}, kDt));
                for (int i = 0; i < 40; ++i)
                    static_cast<void>(app.StepSandbox3D({.mouse_delta_y = 400.0F}, kDt));
                const auto at_min_pitch = app.sandbox_3d_snapshot();
                Check(at_min_pitch.has_value() &&
                          std::fabs(at_min_pitch->follow_pitch_offset - expected_pitch_min) < 1e-4F,
                    "W16-1 downward mouse pitch clamps cleanly at zero-deadzone min elevation offset");

                // Move to an interior nonzero follow_pitch_offset, save F6 checkpoint,
                // then verify Tab Follow->FreeFly view matrix continuity (<= 1e-4F).
                static_cast<void>(
                    app.StepSandbox3D({.release_mouse_look_capture = true}, kDt));
                for (int i = 0; i < 4; ++i)
                    static_cast<void>(app.StepSandbox3D({.mouse_delta_y = -30.0F}, kDt));
                const auto before_tab = app.sandbox_3d_snapshot();
                const auto view_before_tab = Access::ActiveCameraWorldToView(app);
                Check(before_tab.has_value() &&
                          std::fabs(before_tab->follow_pitch_offset) > 0.05F &&
                          app.CaptureSandbox3DCheckpoint().has_value(),
                    "W16-1 F6 checkpoint captures nonzero follow_pitch_offset cleanly");

                const float saved_pitch = before_tab->follow_pitch_offset;
                const float saved_yaw = before_tab->player_yaw;
                auto toggled_ff = app.ToggleSandbox3DCameraMode();
                const auto view_after_tab = Access::ActiveCameraWorldToView(app);
                bool tab_continuous = view_before_tab.has_value() && view_after_tab.has_value();
                if (tab_continuous)
                {
                    for (std::size_t m = 0U; m < 16U; ++m)
                    {
                        if (std::fabs(view_before_tab->row_major[m] -
                                      view_after_tab->row_major[m]) > 1e-4F)
                        {
                            tab_continuous = false;
                            break;
                        }
                    }
                }
                Check(toggled_ff.has_value() &&
                          *toggled_ff == omega::app::Sandbox3DCameraMode::FreeFly &&
                          tab_continuous,
                    "W16-1 Tab Follow->FreeFly preserves world_to_view within 1e-4F with nonzero follow_pitch_offset");

                // FreeFly mouse-look updates FreeFlyPose without moving player.
                const auto ff_before = app.sandbox_3d_snapshot();
                static_cast<void>(
                    app.StepSandbox3D({.release_mouse_look_capture = true}, kDt));
                for (int i = 0; i < 5; ++i)
                {
                    static_cast<void>(app.StepSandbox3D(
                        {.mouse_delta_x = 30.0F, .mouse_delta_y = -20.0F}, kDt));
                }
                const auto ff_after = app.sandbox_3d_snapshot();
                Check(ff_before && ff_after &&
                          ff_after->free_fly_pose.yaw > ff_before->free_fly_pose.yaw + 0.05F &&
                          ff_after->free_fly_pose.pitch > ff_before->free_fly_pose.pitch + 0.03F &&
                          std::fabs(ff_after->player_state.position.x -
                                    ff_before->player_state.position.x) < 1e-4F &&
                          std::fabs(ff_after->player_state.position.y -
                                    ff_before->player_state.position.y) < 1e-4F,
                    "W16-1 FreeFly mouse-look updates yaw and pitch without moving player");

                // Mutate follow camera and verify F7 checkpoint restores follow_pitch_offset & yaw.
                Check(app.ToggleSandbox3DCameraMode().has_value(),
                    "W16-1 returns to ThirdPersonFollow before F7 restore");
                for (int i = 0; i < 6; ++i)
                {
                    static_cast<void>(app.StepSandbox3D(
                        {.mouse_delta_x = -80.0F, .mouse_delta_y = 80.0F}, kDt));
                }
                Check(app.RestoreSandbox3DCheckpoint().has_value(),
                    "W16-1 F7 checkpoint restore succeeds");
                const auto after_f7 = app.sandbox_3d_snapshot();
                Check(after_f7.has_value() &&
                          after_f7->camera_mode ==
                              omega::app::Sandbox3DCameraMode::ThirdPersonFollow &&
                          std::fabs(after_f7->follow_pitch_offset - saved_pitch) < 1e-5F &&
                          std::fabs(after_f7->player_yaw - saved_yaw) < 1e-5F,
                    "W16-1 F7 checkpoint restores exact follow_pitch_offset and player_yaw");

                // Live Run() M-key toggle & window focus-loss release.
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                Check(PushKey(SDL_SCANCODE_M, true) && PushKey(SDL_SCANCODE_M, false),
                    "W16-1 M keydown+keyup enqueues");
                Check(app.Run(1).has_value(), "W16-1 Run(1) consumes M toggle");
                Check(app.sandbox_3d_snapshot()->mouse_look_captured &&
                          !Access::HostRelativeMouseMode(app),
                    "W16-1 M key toggles mouse_look_captured on while RunLoop exit releases OS relative mouse mode");

                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                SDL_Event focus_lost{};
                focus_lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
                Check(SDL_PushEvent(&focus_lost), "W16-1 focus loss enqueues");
                Check(app.Run(1).has_value() &&
                          !app.sandbox_3d_snapshot()->mouse_look_captured &&
                          !Access::HostRelativeMouseMode(app),
                    "W16-1 window focus loss releases mouse_look_captured cleanly");

                // Re-engage capture via M and verify Escape releases mouse_look_captured cleanly.
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                Check(PushKey(SDL_SCANCODE_M, true) && PushKey(SDL_SCANCODE_M, false),
                    "W16-1 second M toggle enqueues");
                Check(app.Run(1).has_value() &&
                          app.sandbox_3d_snapshot()->mouse_look_captured,
                    "W16-1 second M toggle re-engages mouse_look_captured");
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                Check(PushKey(SDL_SCANCODE_ESCAPE, true) &&
                          PushKey(SDL_SCANCODE_ESCAPE, false),
                    "W16-1 Escape keydown+keyup enqueues");
                Check(app.Run(1).has_value() &&
                          !app.sandbox_3d_snapshot()->mouse_look_captured &&
                          !Access::HostRelativeMouseMode(app),
                    "W16-1 Escape releases mouse_look_captured cleanly");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W16-1 mouse-look test tears down with zero GPU leaks");
            }
        }
    }

    // Part 1b: BVH wall-clipping with nonzero follow_pitch_offset keeps camera eye in front of wall.
    {
        omega::asset::SpatialMeshIR pitched_wall_mesh{};
        // Floor [-40, 40]^2 at z=0 plus solid rear wall at y=-6 spanning z=[-2, 24].
        pitched_wall_mesh.vertices = {
            {.x = -40.0F, .y = -40.0F, .z = 0.0F},
            {.x = 40.0F, .y = -40.0F, .z = 0.0F},
            {.x = 40.0F, .y = 40.0F, .z = 0.0F},
            {.x = -40.0F, .y = 40.0F, .z = 0.0F},
            {.x = -40.0F, .y = -6.0F, .z = -2.0F},
            {.x = 40.0F, .y = -6.0F, .z = -2.0F},
            {.x = 40.0F, .y = -6.0F, .z = 24.0F},
            {.x = -40.0F, .y = -6.0F, .z = 24.0F},
        };
        pitched_wall_mesh.triangles = {
            {.vertex_indices = {0U, 1U, 2U}},
            {.vertex_indices = {0U, 2U, 3U}},
            {.vertex_indices = {4U, 5U, 6U}},
            {.vertex_indices = {4U, 6U, 7U}},
        };
        omega::asset::CookedAssetPackage wall_pkg{};
        wall_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "meshes/pitched_wall/arena",
            .payload = std::move(pitched_wall_mesh),
        });
        auto wall_scene = omega::runtime::LoadCookedSandboxSceneFromPackage(wall_pkg);
        auto wall_cfg = omega::runtime::ParseConfigText("");
        Check(wall_scene.has_value() && wall_cfg.has_value(),
            "W16-1b pitched wall-clip cooked scene initializes");
        if (wall_scene && wall_cfg)
        {
            auto created = Access::CreateSandbox(std::move(*wall_cfg), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                false, std::nullopt, std::move(*wall_scene));
            Check(created.has_value(), "W16-1b pitched wall-clip sandbox creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                constexpr float kDt = 1.0F / 60.0F;
                for (int i = 0; i < 6; ++i)
                    static_cast<void>(app.StepSandbox3D({.mouse_delta_y = -40.0F}, kDt));
                const auto pitched_snap = app.sandbox_3d_snapshot();
                Check(pitched_snap.has_value() &&
                          pitched_snap->follow_pitch_offset > 0.15F &&
                          pitched_snap->follow_camera_clipped &&
                          pitched_snap->active_camera_eye.y > -6.0F,
                    "W16-1b BVH wall-clip keeps pitched ThirdPersonFollow eye strictly in front of rear wall");
                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W16-1b pitched wall-clip sandbox releases GPU slots cleanly");
            }
        }
    }

    // Part 2: Multi-NPC POP placement & patrol routes (explicit links + unlinked fallback).
    {
        const std::vector<std::byte> col_floor = MakeIsoWalkableFloorCol(40.0F, 0.0F);
        const std::vector<std::byte> vum_visual = MakeIsoVumWithVisualGeometry("WALL.TDX");
        const std::array<IsoHogMember, 2U> cell_members{
            IsoHogMember{.name = "CELLA.VUM", .payload = vum_visual},
            IsoHogMember{.name = "FLOOR.COL", .payload = col_floor},
        };
        const std::vector<std::byte> cell_hog = MakeIsoMultiMemberHog(cell_members, 11U);
        const std::array<IsoHogMember, 1U> data_members{
            IsoHogMember{.name = "CELLA.HOG", .payload = cell_hog},
        };
        const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
        const std::vector<std::byte> pop_bytes = MakeIsoPopMultiNpcAndNav();
        const std::array<IsoHogMember, 1U> tex_members{
            IsoHogMember{.name = "WALL.TDX", .payload = MakeIsoDirect24Tdx8x8()},
        };
        const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
        const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});

        SyntheticIsoDir iso_root{
            .name = "",
            .files = {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = IsoBytes(
                        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = IsoBytes("synthetic boot placeholder"),
                },
            },
            .subdirs = {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs = {
                        SyntheticIsoDir{
                            .name = "MINSK",
                            .files = {
                                SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                                SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                                SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                                SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                            },
                            .subdirs = {},
                        },
                    },
                },
            },
        };

        const std::filesystem::path iso_path = work_dir / "synthetic_w16_pop_multi_npc.iso";
        Check(WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)),
            "W16-2 multi-NPC POP synthetic ISO writes cleanly");

        omega::runtime::LaunchOptions start_opts{};
        start_opts.data_root = iso_path;
        start_opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(start_opts);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(started.has_value() && cfg.has_value(),
            "W16-2 multi-NPC POP ISO StartContent and config initialize cleanly");
        if (started && cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(),
                "W16-2 OmegaApp --3d-sandbox boots live with 6 valid POP NPCs");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() &&
                          snap->provisional_pop_npc_spawn_count == 9U &&
                          snap->provisional_pop_nav_node_count == 8U &&
                          snap->active_pop_npc_count == 6U &&
                          snap->npc_count == 6U &&
                          snap->alive_npc_count == 6U &&
                          snap->active_pop_patrol_waypoint_count >= 12U,
                    "W16-2 POP placement spawns 6 valid NPCs (filtering out-of-bounds, overlap, and too-close) with >= 12 nav patrol waypoints");

                std::array<omega::asset::Float3IR, 6U> initial_npc_positions{};
                bool all_grounded_with_patrols = (Access::SandboxNpcCount(app) == 6U);
                for (std::size_t i = 0U; all_grounded_with_patrols && i < 6U; ++i)
                {
                    const auto state = Access::SandboxNpcState(app, i);
                    const std::uint32_t wp_count =
                        Access::SandboxNpcPatrolWaypointCount(app, i);
                    if (!state.has_value() || !state->grounded ||
                        std::fabs(state->position.z - 2.0F) > 0.25F ||
                        wp_count < 2U)
                    {
                        all_grounded_with_patrols = false;
                        break;
                    }
                    initial_npc_positions[i] = state->position;
                }
                Check(all_grounded_with_patrols,
                    "W16-2 all 6 POP NPCs settle grounded on the .COL floor with >= 2 patrol waypoints (both explicit links and unlinked fallback)");

                auto run2 = app.Run(2, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                const auto& draw_list = Access::ActiveMeshDrawList(app);
                const auto npc_mesh = Access::SandboxNpcMeshHandle(app);
                std::uint32_t rendered_npc_draws = 0U;
                for (const auto& cmd : draw_list.commands())
                {
                    if (cmd.mesh == npc_mesh)
                        ++rendered_npc_draws;
                }
                Check(run2.has_value() && run2->rendered_frames == 2 &&
                          rendered_npc_draws == 6U,
                    "W16-2 ActiveMeshDrawList renders all 6 POP NPCs cleanly");

                constexpr float kDt = 1.0F / 60.0F;
                for (int tick = 0; tick < 20; ++tick)
                {
                    Check(app.StepSandbox3D({}, kDt).has_value(),
                        "W16-2 multi-NPC patrol step succeeds");
                }
                std::uint32_t moved_npcs = 0U;
                bool all_still_grounded = true;
                for (std::size_t i = 0U; i < 6U; ++i)
                {
                    const auto state = Access::SandboxNpcState(app, i);
                    if (!state.has_value() || !state->grounded ||
                        !std::isfinite(state->position.x) ||
                        !std::isfinite(state->position.y) ||
                        !std::isfinite(state->position.z))
                    {
                        all_still_grounded = false;
                        break;
                    }
                    const float dist = std::hypot(
                        state->position.x - initial_npc_positions[i].x,
                        state->position.y - initial_npc_positions[i].y);
                    if (dist > 1.0F)
                        ++moved_npcs;
                }
                Check(all_still_grounded && moved_npcs >= 4U,
                    "W16-2 multiple POP NPCs actively patrol along their nav waypoints while staying grounded");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W16-2 multi-NPC POP sandbox tears down with zero GPU leaks");
            }
        }
    }

    // Part 2b: All-invalid POP spawns (OOB / too-close) gracefully fall back to 1 synthetic NPC.
    {
        std::vector<std::byte> bad_pop;
        AppendIsoU32(bad_pop, 70U);
        AppendIsoText(bad_pop, "TER:");
        AppendIsoU32(bad_pop, 1U);
        AppendIsoU32(bad_pop, 4U);
        AppendIsoU32(bad_pop, 10U);
        AppendIsoText(bad_pop, "CELLA.VUM");
        bad_pop.push_back(std::byte{0U});
        while ((bad_pop.size() % 4U) != 0U)
            bad_pop.push_back(std::byte{0U});
        AppendIsoText(bad_pop, "GOB:");
        AppendIsoText(bad_pop, "NPC:");
        AppendIsoU32(bad_pop, 2U);
        auto append_bad_npc = [&](const std::uint32_t id, const std::string_view model,
                                  const float x, const float y) {
            const std::size_t record_start = bad_pop.size();
            AppendIsoU32(bad_pop, 12U);
            AppendIsoU32(bad_pop, id);
            AppendIsoText(bad_pop, model);
            bad_pop.push_back(std::byte{0U});
            while (((bad_pop.size() - record_start) % 4U) != 0U)
                bad_pop.push_back(std::byte{0U});
            AppendIsoU32(bad_pop, 0xFFFFFF00U);
            AppendIsoU32(bad_pop, 200U);
            AppendIsoU32(bad_pop, 100U);
            AppendIsoF32(bad_pop, x);
            AppendIsoF32(bad_pop, y);
            AppendIsoF32(bad_pop, 0.0F);
            AppendIsoF32(bad_pop, 0.0F);
            AppendIsoF32(bad_pop, 0.0F);
            AppendIsoF32(bad_pop, 0.0F);
            AppendIsoF32(bad_pop, 1.0F);
        };
        append_bad_npc(0x3001U, "too_close.mdl", 0.5F, 0.5F);
        append_bad_npc(0x3002U, "way_oob.mdl", 400.0F, 400.0F);
        AppendIsoText(bad_pop, "WPN:");
        AppendIsoU32(bad_pop, 0U);
        AppendIsoText(bad_pop, "NOD:");
        AppendIsoU32(bad_pop, 0U);
        AppendIsoText(bad_pop, "GEN:");
        AppendIsoU32(bad_pop, 0U);
        AppendIsoText(bad_pop, "BOX:");
        AppendIsoU32(bad_pop, 1U);

        const std::vector<std::byte> col_floor = MakeIsoWalkableFloorCol(40.0F, 0.0F);
        const std::vector<std::byte> vum_visual = MakeIsoVumWithVisualGeometry("WALL.TDX");
        const std::array<IsoHogMember, 2U> cell_members{
            IsoHogMember{.name = "CELLA.VUM", .payload = vum_visual},
            IsoHogMember{.name = "FLOOR.COL", .payload = col_floor},
        };
        const std::vector<std::byte> cell_hog = MakeIsoMultiMemberHog(cell_members, 11U);
        const std::array<IsoHogMember, 1U> data_members{
            IsoHogMember{.name = "CELLA.HOG", .payload = cell_hog},
        };
        const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
        const std::array<IsoHogMember, 1U> tex_members{
            IsoHogMember{.name = "WALL.TDX", .payload = MakeIsoDirect24Tdx8x8()},
        };
        const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
        const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});
        SyntheticIsoDir iso_root{
            .name = "",
            .files = {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = IsoBytes(
                        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = IsoBytes("synthetic boot placeholder"),
                },
            },
            .subdirs = {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs = {
                        SyntheticIsoDir{
                            .name = "MINSK",
                            .files = {
                                SyntheticIsoFile{.name = "DATA.POP", .payload = bad_pop},
                                SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                                SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                                SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                            },
                            .subdirs = {},
                        },
                    },
                },
            },
        };
        const std::filesystem::path iso_path = work_dir / "synthetic_w16_pop_all_invalid.iso";
        Check(WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)),
            "W16-2b all-invalid POP ISO writes cleanly");
        omega::runtime::LaunchOptions start_opts{};
        start_opts.data_root = iso_path;
        start_opts.level_code = "MINSK";
        auto started = omega::runtime::StartContent(start_opts);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(started.has_value() && cfg.has_value(),
            "W16-2b all-invalid POP ISO startup and config parse succeed");
        if (started && cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(), "W16-2b all-invalid POP sandbox boots cleanly");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto snap = app.sandbox_3d_snapshot();
                Check(snap.has_value() &&
                          snap->provisional_pop_npc_spawn_count == 2U &&
                          snap->active_pop_npc_count == 0U &&
                          snap->npc_count == 1U &&
                          snap->alive_npc_count == 1U,
                    "W16-2b all-invalid POP spawns fall back cleanly to 1 synthetic NPC");
                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W16-2b all-invalid POP fallback releases GPU slots cleanly");
            }
        }
    }

    // Part 3: PS2 GS alpha scaling (Ps2GsDoubleClamped) + all-zero-alpha safety net.
    {
        auto run_alpha_iso = [&](const std::string_view tag,
                                 const std::string_view tex_tga_name,
                                 const std::string_view tex_tdx_name,
                                 const bool all_zero_alpha,
                                 std::size_t& out_matching_color_pixels,
                                 std::size_t& out_non_clear_pixels,
                                 std::vector<omega::runtime::RenderClearColorRgba8>*
                                     out_frame = nullptr,
                                 const bool solid_black = false) -> bool {
            out_matching_color_pixels = 0U;
            out_non_clear_pixels = 0U;
            if (out_frame)
                out_frame->clear();
            const std::vector<std::byte> col_floor = MakeIsoWalkableFloorCol(40.0F, 0.0F);
            const std::vector<std::byte> vum_left = MakeIsoVumMaterialMatchedUsn1(
                tex_tga_name, -40.0F, 0.0F, -40.0F, 40.0F);
            const std::vector<std::byte> vum_right = MakeIsoVumMaterialMatchedUsn1(
                tex_tga_name, 0.0F, 40.0F, -40.0F, 40.0F);
            const std::array<IsoHogMember, 2U> cell0_members{
                IsoHogMember{.name = "CELL0.VUM", .payload = vum_left},
                IsoHogMember{.name = "FLOOR0.COL", .payload = col_floor},
            };
            const std::array<IsoHogMember, 2U> cell1_members{
                IsoHogMember{.name = "CELL1.VUM", .payload = vum_right},
                IsoHogMember{.name = "FLOOR1.COL", .payload = col_floor},
            };
            const std::vector<std::byte> cell0_hog = MakeIsoMultiMemberHog(cell0_members, 11U);
            const std::vector<std::byte> cell1_hog = MakeIsoMultiMemberHog(cell1_members, 12U);
            const std::array<IsoHogMember, 2U> data_members{
                IsoHogMember{.name = "CELL0.HOG", .payload = cell0_hog},
                IsoHogMember{.name = "CELL1.HOG", .payload = cell1_hog},
            };
            const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
            const std::vector<std::byte> pop_bytes =
                MakeIsoMultiCellPopWithObjects({"CELL0.VUM", "CELL1.VUM"});
            const std::vector<std::byte> tdx_bytes =
                MakeIsoIndexed8CutoutOrZeroAlphaTdx16x16(all_zero_alpha, solid_black);
            const std::array<IsoHogMember, 1U> tex_members{
                IsoHogMember{.name = tex_tdx_name, .payload = tdx_bytes},
            };
            const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
            const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});

            SyntheticIsoDir iso_root{
                .name = "",
                .files = {
                    SyntheticIsoFile{
                        .name = "SYSTEM.CNF",
                        .payload = IsoBytes(
                            "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                    },
                    SyntheticIsoFile{
                        .name = "SCUS_972.64",
                        .payload = IsoBytes("synthetic boot placeholder"),
                    },
                },
                .subdirs = {
                    SyntheticIsoDir{
                        .name = "GAMEDATA",
                        .files = {},
                        .subdirs = {
                            SyntheticIsoDir{
                                .name = "MINSK",
                                .files = {
                                    SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                                    SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                                    SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                                    SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                                },
                                .subdirs = {},
                            },
                        },
                    },
                },
            };

            const std::filesystem::path iso_path =
                work_dir / ("synthetic_w16_alpha_" + std::string(tag) + ".iso");
            if (!WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)))
                return false;

            omega::runtime::LaunchOptions start_opts{};
            start_opts.data_root = iso_path;
            start_opts.level_code = "MINSK";
            auto started = omega::runtime::StartContent(start_opts);
            auto cfg = omega::runtime::ParseConfigText("");
            if (!started || !cfg)
                return false;

            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            if (!created)
                return false;

            auto app = std::move(*created);
            const auto gpu_before = Access::HostGpuSnapshot(app);
            const auto snap = app.sandbox_3d_snapshot();
            const bool snap_ok = snap.has_value() &&
                                 snap->uses_loaded_level_geometry &&
                                 snap->uses_loaded_level_texture &&
                                 snap->uses_provisional_vum_visual_meshes &&
                                 snap->loaded_level_texture_count == 1U &&
                                 snap->loaded_level_texture_width == 16U &&
                                 snap->loaded_level_texture_height == 16U &&
                                 snap->provisional_visual_mesh_count == 2U &&
                                 snap->loaded_level_rendered_cell_count == 2U &&
                                 snap->level_mesh_count == 1U && // One shared material batch.
                                 snap->fallback_visual_mesh_count == 0U;

            auto run2 = app.Run(2, -1,
                omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
            auto frame = Access::CaptureCurrentFrame(app);
            const bool frame_ok = run2.has_value() && run2->rendered_frames == 2 &&
                                  frame.has_value() && !frame->empty();
            if (frame_ok)
            {
                out_non_clear_pixels = CountNonClearPixels(*frame);
                for (const auto& px : *frame)
                {
                    if (!all_zero_alpha)
                    {
                        if (px.red > 130U && px.green < 90U && px.blue < 90U)
                            ++out_matching_color_pixels;
                    }
                    else
                    {
                        if (px.red > 100U && px.blue > 100U && px.green < 80U)
                            ++out_matching_color_pixels;
                    }
                }
                if (out_frame)
                    *out_frame = std::move(*frame);
            }

            Access::ReleaseDiagnosticScene(app);
            const auto gpu_after = Access::HostGpuSnapshot(app);
            const bool leak_free =
                Access::HostMeshSnapshot(app).resident_slots == 0U &&
                gpu_after.textures.resident_slots + 2U ==
                    gpu_before.textures.resident_slots;
            return snap_ok && frame_ok && leak_free;
        };

        std::size_t cutout_red_pixels = 0U;
        std::size_t cutout_non_clear = 0U;
        const bool cutout_ok = run_alpha_iso(
            "cutout", "CUTOUT.TGA", "CUTOUT.TDX", false,
            cutout_red_pixels, cutout_non_clear);
        Check(cutout_ok && cutout_non_clear > 0U && cutout_red_pixels > 0U,
            "W16-3 Ps2GsDoubleClamped Indexed8 cutout .TDX (0x00 transparent / 0x80 opaque red) renders live D3D12 foreground texels with zero GPU leaks");

        std::size_t zero_alpha_magenta_pixels = 0U;
        std::size_t zero_alpha_non_clear = 0U;
        std::vector<omega::runtime::RenderClearColorRgba8> magenta_frame;
        const bool zero_alpha_ok = run_alpha_iso(
            "zeroalpha", "ZEROA.TGA", "ZEROA.TDX", true,
            zero_alpha_magenta_pixels, zero_alpha_non_clear, &magenta_frame);
        Check(zero_alpha_ok && zero_alpha_non_clear > 0U &&
                  zero_alpha_magenta_pixels > 0U &&
                  cutout_non_clear < zero_alpha_non_clear,
            "W16-3 defensive all-zero-alpha safety net lifts degenerate alpha==0 .TDX textures to opaque while cutout alpha==0 stays clipped");

        // W51: sample only positions proven to belong to the mounted material
        // by the magenta control above, excluding clear color, HUD and actors.
        // Pixel buffers stay on the heap; the ISO/VUM/TDX loading path is shared.
        std::vector<omega::runtime::RenderClearColorRgba8> blank_frame;
        std::vector<omega::runtime::RenderClearColorRgba8> black_frame;
        std::size_t ignored_color_pixels = 0U;
        std::size_t blank_non_clear = 0U;
        std::size_t black_non_clear = 0U;
        const bool blank_ok = run_alpha_iso(
            "blank", "BLANK.TGA", "BLANK.TDX", true,
            ignored_color_pixels, blank_non_clear, &blank_frame, true);
        const bool black_ok = run_alpha_iso(
            "black", "BLACK.TGA", "BLACK.TDX", false,
            ignored_color_pixels, black_non_clear, &black_frame, true);
        std::size_t material_pixels = 0U;
        std::size_t blank_black_pixels = 0U;
        std::size_t opaque_black_pixels = 0U;
        const bool matching_frames = blank_frame.size() == magenta_frame.size() &&
                                     black_frame.size() == magenta_frame.size();
        if (matching_frames)
        {
            for (std::size_t i = 0U; i < magenta_frame.size(); ++i)
            {
                const auto& material = magenta_frame[i];
                if (material.red <= 100U || material.blue <= 100U ||
                    material.green >= 80U)
                    continue;
                ++material_pixels;
                const auto& blank = blank_frame[i];
                const auto& black = black_frame[i];
                if (blank.red == 0U && blank.green == 0U && blank.blue == 0U)
                    ++blank_black_pixels;
                if (black.red == 0U && black.green == 0U && black.blue == 0U)
                    ++opaque_black_pixels;
            }
        }
        // Allow small actor-edge changes between independently booted scenes;
        // a promoted blank layer instead covers essentially the whole material.
        Check(zero_alpha_ok && blank_ok && black_ok && matching_frames &&
                  material_pixels > 100U &&
                  opaque_black_pixels > material_pixels / 2U,
            "W51 opaque solid-black mounted TDX remains visible on real VUM meshes and releases all scene GPU slots");
        Check(zero_alpha_ok && blank_ok && black_ok && matching_frames &&
                  material_pixels > 100U &&
                  blank_black_pixels <= material_pixels / 100U &&
                  blank_black_pixels < opaque_black_pixels,
            "W51 all-zero RGBA mounted TDX stays transparent instead of becoming an opaque black material under the W16 alpha safety net");
    }

    std::error_code rm_ec;
    std::filesystem::remove_all(work_dir, rm_ec);
}

void TestWave17LevelSwitcherAudioAndStancePolish(
    const omega::runtime::RuntimeSettings& settings)
{
    // 30. Wave 17:
    //     (1) Multi-level ISO transactional live level switcher (SwitchSandbox3DLevel,
    //         CycleSandbox3DLevel, live F8/F9 switching, fail-closed invalid level
    //         preservation, non-12 POP NPC record tag 7U end-to-end, HUD LVL badge,
    //         live D3D12 offscreen frames, and zero leaked GPU mesh/texture slots).
    //     (2) Crisp procedural Jump / Land / Footstep audio cues on both AudioMixer
    //         and AudioMixStream with stride accumulation and nonzero PCM output.
    //     (3) Crouch (LCTRL) & Sprint (LSHIFT) speed scaling, smooth stance/sprint/air
    //         camera offsets, Tab Follow->FreeFly continuity (<= 1e-4F) while crouched,
    //         HUD badges (CRH/RUN/AIR/MLK), F6/F7 checkpoint round-trip, and
    //         sandbox-only binding verification (F8/F9/LSHIFT/LCTRL).
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-w17-switcher-audio-stance-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(work_dir, dir_ec);
    Check(!dir_ec, "W17 temp directory creates cleanly");
    if (dir_ec)
        return;

    // Part 1: Synthetic 2-level ISO9660 image (ALPHA z=0 + 1 POP NPC tag 12,
    //         BETA z=4 + 2 POP NPCs with non-12 section record tag 7U).
    {
        auto build_two_cell_pop =
            [](const std::uint32_t npc_record_tag, const float floor_z,
               const std::initializer_list<std::pair<float, float>> npc_xy)
                -> std::vector<std::byte> {
            std::vector<std::byte> bytes;
            AppendIsoU32(bytes, 70U);
            AppendIsoText(bytes, "TER:");
            AppendIsoU32(bytes, 2U);
            std::uint32_t observed_index = 10U;
            for (const std::string_view cell_name : {"CELL0.VUM", "CELL1.VUM"})
            {
                AppendIsoU32(bytes, 4U);
                AppendIsoU32(bytes, observed_index);
                observed_index += 10U;
                AppendIsoText(bytes, cell_name);
                bytes.push_back(std::byte{0U});
                while ((bytes.size() % 4U) != 0U)
                    bytes.push_back(std::byte{0U});
            }
            AppendIsoText(bytes, "GOB:");
            AppendIsoText(bytes, "NPC:");
            AppendIsoU32(bytes, static_cast<std::uint32_t>(npc_xy.size()));
            std::uint32_t next_id = 0x5100U;
            for (const auto& [nx, ny] : npc_xy)
            {
                const std::size_t record_start = bytes.size();
                AppendIsoU32(bytes, npc_record_tag);
                AppendIsoU32(bytes, next_id);
                const std::string model = "guard_" + std::to_string(next_id) + ".mdl";
                ++next_id;
                AppendIsoText(bytes, model);
                bytes.push_back(std::byte{0U});
                while (((bytes.size() - record_start) % 4U) != 0U)
                    bytes.push_back(std::byte{0U});
                AppendIsoU32(bytes, 0xFFFFFF00U);
                AppendIsoU32(bytes, 200U);
                AppendIsoU32(bytes, 100U);
                AppendIsoF32(bytes, nx);
                AppendIsoF32(bytes, ny);
                AppendIsoF32(bytes, floor_z);
                AppendIsoF32(bytes, 0.0F);
                AppendIsoF32(bytes, 0.0F);
                AppendIsoF32(bytes, 0.0F);
                AppendIsoF32(bytes, 1.0F);
            }
            AppendIsoText(bytes, "WPN:");
            AppendIsoU32(bytes, 0U);
            AppendIsoText(bytes, "NOD:");
            AppendIsoU32(bytes, 2U);
            auto append_nod = [&](const std::uint32_t id, const float x, const float y,
                                  const std::uint32_t neighbor) {
                AppendIsoU32(bytes, 12U);
                AppendIsoU32(bytes, id);
                AppendIsoU32(bytes, 0U);
                AppendIsoU32(bytes, 0U);
                AppendIsoF32(bytes, x);
                AppendIsoF32(bytes, y);
                AppendIsoF32(bytes, floor_z);
                for (int i = 0; i < 6; ++i)
                    AppendIsoF32(bytes, 0.0F);
                AppendIsoU32(bytes, 1U);
                AppendIsoU32(bytes, neighbor);
                AppendIsoU32(bytes, 10U);
            };
            append_nod(600U, 14.0F, 14.0F, 1U);
            append_nod(601U, 22.0F, 14.0F, 0U);
            AppendIsoText(bytes, "GEN:");
            AppendIsoU32(bytes, 0U);
            AppendIsoText(bytes, "BOX:");
            AppendIsoU32(bytes, 1U);
            return bytes;
        };

        auto build_level_dir =
            [&](const std::string_view code, const std::string_view tex_tga,
                const std::string_view tex_tdx, const std::vector<std::byte>& tdx_bytes,
                const float floor_z, const std::uint32_t npc_tag,
                const std::initializer_list<std::pair<float, float>> npc_xy,
                const bool empty_collision = false)
                -> SyntheticIsoDir {
            auto col_floor =
                MakeIsoWalkableFloorCol(40.0F, floor_z);
            if (empty_collision)
            {
                // Same leafless sentinel as MakeEmptyCol in the decoder tests.
                // Keep the COL5 magic and write one empty node with no leaves.
                col_floor.resize(128U);
                std::fill(col_floor.begin() + 4, col_floor.end(), std::byte{});
                WriteFixtureU32(col_floor, 4U, 1U);
                WriteFixtureU32(col_floor, 8U, 48U);
                for (const auto off : {16U, 24U, 32U, 36U, 44U})
                    WriteFixtureU32(col_floor, off, 112U);
                WriteFixtureU32(col_floor, 40U, 1U);
                for (const auto off : {48U, 52U, 56U})
                {
                    WriteFixtureU32(col_floor, off, 0x7F7FFFFFU);
                    WriteFixtureU32(col_floor, off + 16U, 0xFF7FFFFFU);
                }
                WriteIsoF32(col_floor, 60U, 1.0F);
                WriteIsoF32(col_floor, 76U, 1.0F);
                std::fill(col_floor.begin() + 112, col_floor.end(), std::byte{0x3C});
            }
            const std::vector<std::byte> vum0 =
                MakeIsoVumMaterialMatchedUsn1(tex_tga, -40.0F, 0.0F, -40.0F, 40.0F);
            const std::vector<std::byte> vum1 =
                MakeIsoVumMaterialMatchedUsn1(tex_tga, 0.0F, 40.0F, -40.0F, 40.0F);
            const std::array<IsoHogMember, 2U> cell0_members{
                IsoHogMember{.name = "CELL0.VUM", .payload = vum0},
                IsoHogMember{.name = "FLOOR0.COL", .payload = col_floor},
            };
            const std::array<IsoHogMember, 2U> cell1_members{
                IsoHogMember{.name = "CELL1.VUM", .payload = vum1},
                IsoHogMember{.name = "FLOOR1.COL", .payload = col_floor},
            };
            const std::vector<std::byte> cell0_hog = MakeIsoMultiMemberHog(cell0_members, 11U);
            const std::vector<std::byte> cell1_hog = MakeIsoMultiMemberHog(cell1_members, 12U);
            const std::array<IsoHogMember, 2U> data_members{
                IsoHogMember{.name = "CELL0.HOG", .payload = cell0_hog},
                IsoHogMember{.name = "CELL1.HOG", .payload = cell1_hog},
            };
            const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
            const std::vector<std::byte> pop_bytes =
                build_two_cell_pop(npc_tag, floor_z, npc_xy);
            const std::array<IsoHogMember, 1U> tex_members{
                IsoHogMember{.name = tex_tdx, .payload = tdx_bytes},
            };
            const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
            const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});
            return SyntheticIsoDir{
                .name = std::string(code),
                .files = {
                    SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                    SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                    SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                    SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                },
                .subdirs = {},
            };
        };

        const std::vector<std::byte> tex_a = MakeIsoSwizzledIndexed8Tdx32x32();
        const std::vector<std::byte> tex_b = MakeIsoSwizzledIndexed4Tdx32x32();
        SyntheticIsoDir iso_root{
            .name = "",
            .files = {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = IsoBytes(
                        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = IsoBytes("synthetic boot placeholder"),
                },
            },
            .subdirs = {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs = {
                        build_level_dir("ALPHA", "TEX_A.TGA", "TEX_A.TDX", tex_a,
                            0.0F, 12U, {{12.0F, 12.0F}}),
                        build_level_dir("BETA", "TEX_B.TGA", "TEX_B.TDX", tex_b,
                            4.0F, 7U, {{12.0F, 14.0F}, {-14.0F, 16.0F}}),
                    },
                },
            },
        };

        const std::filesystem::path iso_path = work_dir / "synthetic_w17_two_levels.iso";
        Check(WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)),
            "W17-1 synthetic 2-level ISO writes cleanly");

        omega::runtime::LaunchOptions start_opts{};
        start_opts.data_root = iso_path;
        start_opts.level_code = "ALPHA";
        auto started = omega::runtime::StartContent(start_opts);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(started.has_value() && cfg.has_value(),
            "W17-1 StartContent mounts 2-level ISO on ALPHA");
        if (started && cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                std::move(*started), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(), "W17-1 OmegaApp --3d-sandbox boots on ALPHA");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_initial = Access::HostGpuSnapshot(app);
                const auto clip_counts = Access::SandboxAudioClipCounts(app);

                Check(Access::HasInputBinding(app, omega::runtime::InputDevice::Keyboard,
                          static_cast<std::uint16_t>(SDL_SCANCODE_F8),
                          Access::SandboxNextLevelAction()) &&
                          Access::HasInputBinding(app, omega::runtime::InputDevice::Keyboard,
                              static_cast<std::uint16_t>(SDL_SCANCODE_F9),
                              Access::SandboxPrevLevelAction()) &&
                          Access::HasInputBinding(app, omega::runtime::InputDevice::Keyboard,
                              static_cast<std::uint16_t>(SDL_SCANCODE_LSHIFT),
                              Access::SandboxSprintAction()) &&
                          Access::HasInputBinding(app, omega::runtime::InputDevice::Keyboard,
                              static_cast<std::uint16_t>(SDL_SCANCODE_LCTRL),
                              Access::SandboxCrouchAction()),
                    "W17 sandbox binds F8/F9/LSHIFT/LCTRL strictly to sandbox actions");

                const auto snap_alpha = app.sandbox_3d_snapshot();
                Check(snap_alpha.has_value() &&
                          snap_alpha->active_level_code == "ALPHA" &&
                          snap_alpha->available_level_count == 2U &&
                          snap_alpha->active_level_index == 0U &&
                          snap_alpha->level_switch_count == 0U &&
                          snap_alpha->active_pop_npc_count == 1U &&
                          snap_alpha->player_state.grounded &&
                          std::fabs(snap_alpha->player_state.position.z - 2.0F) < 0.25F &&
                          snap_alpha->hud_text.find("LVL ALPHA") != std::string::npos &&
                          clip_counts.first == 6U &&
                          clip_counts.second == 9U,
                    "W17-1 initial ALPHA boot reports level metadata, 1 POP NPC, z=0 floor, LVL ALPHA HUD, and 6/9 audio clips");

                auto run_alpha = app.Run(2, -1,
                    omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                auto frame_alpha = Access::CaptureCurrentFrame(app);
                Check(run_alpha.has_value() && run_alpha->rendered_frames == 2 &&
                          frame_alpha.has_value() && !frame_alpha->empty() &&
                          CountNonClearPixels(*frame_alpha) > 0U,
                    "W17-1 ALPHA renders 2 live D3D12 frames with non-clear pixels");

                // Fail-closed invalid level switch preserves live ALPHA with zero GPU leaks.
                const auto gpu_before_bad = Access::HostGpuSnapshot(app);
                const auto handle_before_bad = Access::FirstResidentMeshHandle(app);
                const auto bad_switch = app.SwitchSandbox3DLevel("NONEXISTENT");
                const auto snap_after_bad = app.sandbox_3d_snapshot();
                const auto gpu_after_bad = Access::HostGpuSnapshot(app);
                Check(!bad_switch.has_value() &&
                          snap_after_bad.has_value() &&
                          snap_after_bad->active_level_code == "ALPHA" &&
                          snap_after_bad->level_switch_count == 0U &&
                          gpu_after_bad.meshes.resident_slots ==
                              gpu_before_bad.meshes.resident_slots &&
                          gpu_after_bad.textures.resident_slots ==
                              gpu_before_bad.textures.resident_slots &&
                          Access::FirstResidentMeshHandle(app) == handle_before_bad,
                    "W17-1 invalid SwitchSandbox3DLevel fails closed and preserves ALPHA with zero GPU leaks");

                // CycleSandbox3DLevel(0) is a no-op returning current level code.
                const auto noop_cycle = app.CycleSandbox3DLevel(0);
                Check(noop_cycle.has_value() && *noop_cycle == "ALPHA" &&
                          app.sandbox_3d_snapshot()->level_switch_count == 0U,
                    "W17-1 CycleSandbox3DLevel(0) is a clean no-op");

                // CycleSandbox3DLevel(+1) switches transactionally to BETA (z=4, tag 7U 2 POP NPCs).
                const auto to_beta = app.CycleSandbox3DLevel(1);
                const auto snap_beta = app.sandbox_3d_snapshot();
                const auto gpu_beta = Access::HostGpuSnapshot(app);
                Check(to_beta.has_value() && *to_beta == "BETA" &&
                          snap_beta.has_value() &&
                          snap_beta->active_level_code == "BETA" &&
                          snap_beta->active_level_index == 1U &&
                          snap_beta->available_level_count == 2U &&
                          snap_beta->level_switch_count == 1U &&
                          snap_beta->active_pop_npc_count == 2U &&
                          snap_beta->player_state.grounded &&
                          std::fabs(snap_beta->player_state.position.z - 6.0F) < 0.25F &&
                          snap_beta->hud_text.find("LVL BETA") != std::string::npos &&
                          gpu_beta.meshes.resident_slots == gpu_initial.meshes.resident_slots &&
                          gpu_beta.textures.resident_slots == gpu_initial.textures.resident_slots,
                    "W17-1 CycleSandbox3DLevel(+1) switches live to BETA with 2 tag-7U POP NPCs, z=4 floor, LVL BETA HUD, and zero GPU leaks");

                auto run_beta = app.Run(1);
                auto frame_beta = Access::CaptureCurrentFrame(app);
                Check(run_beta.has_value() && run_beta->rendered_frames == 1 &&
                          frame_beta.has_value() && !frame_beta->empty() &&
                          CountNonClearPixels(*frame_beta) > 0U,
                    "W17-1 switched BETA level renders live D3D12 frame with non-clear pixels");

                // Live F9 key switches backward from BETA -> ALPHA.
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                Check(PushKey(SDL_SCANCODE_F9, true) && PushKey(SDL_SCANCODE_F9, false),
                    "W17-1 F9 keydown+keyup enqueues");
                auto run_f9 = app.Run(1);
                const auto snap_after_f9 = app.sandbox_3d_snapshot();
                const auto gpu_after_f9 = Access::HostGpuSnapshot(app);
                Check(run_f9.has_value() && snap_after_f9.has_value() &&
                          snap_after_f9->active_level_code == "ALPHA" &&
                          snap_after_f9->active_level_index == 0U &&
                          snap_after_f9->level_switch_count == 2U &&
                          snap_after_f9->active_pop_npc_count == 1U &&
                          std::fabs(snap_after_f9->player_state.position.z - 2.0F) < 0.25F &&
                          snap_after_f9->hud_text.find("LVL ALPHA") != std::string::npos &&
                          gpu_after_f9.meshes.resident_slots ==
                              gpu_initial.meshes.resident_slots &&
                          gpu_after_f9.textures.resident_slots ==
                              gpu_initial.textures.resident_slots,
                    "W17-1 live F9 hotkey switches back to ALPHA with zero GPU leaks");

                // Live F8 key switches forward from ALPHA -> BETA again.
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                Check(PushKey(SDL_SCANCODE_F8, true) && PushKey(SDL_SCANCODE_F8, false),
                    "W17-1 F8 keydown+keyup enqueues");
                auto run_f8 = app.Run(1);
                const auto snap_after_f8 = app.sandbox_3d_snapshot();
                const auto gpu_after_f8 = Access::HostGpuSnapshot(app);
                Check(run_f8.has_value() && snap_after_f8.has_value() &&
                          snap_after_f8->active_level_code == "BETA" &&
                          snap_after_f8->active_level_index == 1U &&
                          snap_after_f8->level_switch_count == 3U &&
                          snap_after_f8->active_pop_npc_count == 2U &&
                          snap_after_f8->hud_text.find("LVL BETA") != std::string::npos &&
                          gpu_after_f8.meshes.resident_slots ==
                              gpu_initial.meshes.resident_slots &&
                          gpu_after_f8.textures.resident_slots ==
                              gpu_initial.textures.resident_slots,
                    "W17-1 live F8 hotkey switches forward to BETA with zero GPU leaks");

                // Negative wraparound and INT_MIN delta safety (2-level ring: INT_MIN is even ->
                // stays on BETA index 1; -3 is odd -> wraps to ALPHA index 0).
                const auto int_min_cycle =
                    app.CycleSandbox3DLevel(std::numeric_limits<int>::min());
                const auto neg3_cycle = app.CycleSandbox3DLevel(-3);
                const auto snap_after_neg = app.sandbox_3d_snapshot();
                const auto gpu_after_neg = Access::HostGpuSnapshot(app);
                Check(int_min_cycle.has_value() && *int_min_cycle == "BETA" &&
                          neg3_cycle.has_value() && *neg3_cycle == "ALPHA" &&
                          snap_after_neg.has_value() &&
                          snap_after_neg->active_level_code == "ALPHA" &&
                          snap_after_neg->active_level_index == 0U &&
                          snap_after_neg->level_switch_count == 5U &&
                          gpu_after_neg.meshes.resident_slots ==
                              gpu_initial.meshes.resident_slots &&
                          gpu_after_neg.textures.resident_slots ==
                              gpu_initial.textures.resident_slots,
                    "W17-1 CycleSandbox3DLevel handles INT_MIN and negative wraparound cleanly with zero GPU leaks");

                // Inspect the mounted scene independently of the diagnostic actor.
                // Deterministic elapsed overrides keep input checks independent of GPU timing.
                const auto inspection_frame = [&](const int milliseconds) {
                    Access::SetNextRunElapsedOverride(app,
                        std::chrono::milliseconds(milliseconds));
                    Check(app.Run(1).has_value(), "mounted inspection event frame runs");
                    return app.sandbox_3d_snapshot();
                };
                const auto inspection_tap = [&](const SDL_Scancode key) {
                    Check(PushKey(key, true) && PushKey(key, false),
                        "mounted inspection key tap enqueues");
                    return inspection_frame(0);
                };
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                const auto before_inspection = app.sandbox_3d_snapshot();
                const auto info = inspection_tap(SDL_SCANCODE_F11);
                Check(info && before_inspection &&
                          info->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                          info->player_state == before_inspection->player_state &&
                          info->hud_active &&
                          info->hud_text.find("ALPHA") != std::string::npos &&
                          info->hud_text.find("CELLS") != std::string::npos &&
                          info->hud_text.find("TEX") != std::string::npos &&
                          info->hud_text.find("F11") != std::string::npos &&
                          Access::ActiveMeshDrawList(app).size() == info->level_mesh_count &&
                          Access::ActiveOverlayDrawList(app).size() == 1U,
                    "F11 shows mounted-level metadata over environment geometry alone");
                Check(PushKey(SDL_SCANCODE_W, true) &&
                          PushKey(SDL_SCANCODE_F, true) &&
                          PushKey(SDL_SCANCODE_TAB, true) && PushKey(SDL_SCANCODE_TAB, false) &&
                          PushKey(SDL_SCANCODE_F6, true) && PushKey(SDL_SCANCODE_F6, false) &&
                          PushKey(SDL_SCANCODE_F7, true) && PushKey(SDL_SCANCODE_F7, false),
                    "inspection camera movement and diagnostic actions enqueue together");
                const auto inspected_move = inspection_frame(17);
                Check(info && inspected_move &&
                          inspected_move->active_camera_eye != info->active_camera_eye,
                    "W moves the independent inspection camera");
                Check(info && inspected_move &&
                          inspected_move->player_state == info->player_state &&
                          inspected_move->player_health.hitpoints == info->player_health.hitpoints &&
                          inspected_move->active_magazine_ammo == info->active_magazine_ammo &&
                          inspected_move->player_shots_fired == info->player_shots_fired &&
                          inspected_move->npc_shots_fired == info->npc_shots_fired &&
                          inspected_move->mission_graph_checkpoint_mask == info->mission_graph_checkpoint_mask &&
                          inspected_move->checkpoint_capture_count == info->checkpoint_capture_count &&
                          inspected_move->checkpoint_restore_count == info->checkpoint_restore_count &&
                          inspected_move->camera_mode == info->camera_mode,
                    "inspection freezes player and mission state while suppressing fire, Tab and checkpoints");
                Check(PushKey(SDL_SCANCODE_W, false) && PushKey(SDL_SCANCODE_F, false),
                    "inspection held controls release");
                const auto scenery = inspection_tap(SDL_SCANCODE_F11);
                Check(scenery && scenery->view_mode == omega::app::Sandbox3DViewMode::Scenery &&
                          !scenery->hud_active && scenery->hud_text.empty() &&
                          Access::ActiveMeshDrawList(app).size() == scenery->level_mesh_count &&
                          Access::ActiveOverlayDrawList(app).empty(),
                    "second F11 displays scenery without diagnostic actors or overlays");
                const auto inspection_beta = inspection_tap(SDL_SCANCODE_F8);
                Check(inspection_beta &&
                          inspection_beta->view_mode == omega::app::Sandbox3DViewMode::Scenery &&
                          inspection_beta->active_level_code == "BETA" &&
                          Access::ActiveMeshDrawList(app).size() == inspection_beta->level_mesh_count &&
                          Access::ActiveOverlayDrawList(app).empty(),
                    "F8 preserves scenery inspection mode when switching mounted levels");
                const auto inspection_alpha = inspection_tap(SDL_SCANCODE_F9);
                Check(inspection_alpha &&
                          inspection_alpha->view_mode == omega::app::Sandbox3DViewMode::Scenery &&
                          inspection_alpha->active_level_code == "ALPHA" &&
                          Access::ActiveOverlayDrawList(app).empty(),
                    "F9 preserves scenery inspection mode when returning to ALPHA");
                Check(PushKey(SDL_SCANCODE_W, true) && PushKey(SDL_SCANCODE_F, true),
                    "hold movement and fire through the return to diagnostics");
                (void)inspection_frame(17);
                const auto diagnostics = inspection_tap(SDL_SCANCODE_F11);
                const auto gpu_after_inspection = Access::HostGpuSnapshot(app);
                Check(diagnostics && inspection_alpha &&
                          diagnostics->view_mode == omega::app::Sandbox3DViewMode::Diagnostics &&
                          diagnostics->hud_active &&
                          diagnostics->player_state == inspection_alpha->player_state &&
                          Access::ActiveMeshDrawList(app).size() > diagnostics->level_mesh_count &&
                          Access::ActiveOverlayDrawList(app).size() == 1U &&
                          gpu_after_inspection.meshes.resident_slots == gpu_initial.meshes.resident_slots &&
                          gpu_after_inspection.textures.resident_slots == gpu_initial.textures.resident_slots,
                    "third F11 restores diagnostics after mounted-level inspection without GPU residency growth");
                const auto resumed = inspection_frame(17);
                Check(resumed && diagnostics &&
                          resumed->player_state.position.x == diagnostics->player_state.position.x &&
                          resumed->player_state.position.y == diagnostics->player_state.position.y &&
                          resumed->player_shots_fired == diagnostics->player_shots_fired,
                    "held inspection movement and fire do not transfer into the first resumed step");
                Check(PushKey(SDL_SCANCODE_W, false) && PushKey(SDL_SCANCODE_F, false),
                    "release held inspection keys after diagnostics resume");
                (void)inspection_frame(0);

                // Exercise the opaque details panel separately so its level switches
                // cannot change the actor baselines used by the inspection checks.
                const auto details_info = inspection_tap(SDL_SCANCODE_F11);
                const auto gpu_before_details = Access::HostGpuSnapshot(app);
                const auto details = inspection_tap(SDL_SCANCODE_F1);
                const auto gpu_details = Access::HostGpuSnapshot(app);
                Check(details_info && details &&
                          details_info->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                          !details_info->level_details_open &&
                          details->level_details_open &&
                          details->model_inventory_available &&
                          details->model_inventory_candidates == 0U &&
                          details->active_level_code == "ALPHA" &&
                          Access::ActiveMeshDrawList(app).empty() &&
                          Access::ActiveOverlayDrawList(app).size() == 1U &&
                          gpu_details.meshes.resident_slots ==
                              gpu_before_details.meshes.resident_slots &&
                          gpu_details.textures.resident_slots ==
                              gpu_before_details.textures.resident_slots + 1U,
                    "F1 opens an opaque level details panel with a known-empty model inventory and exactly one extra texture slot");

                const auto shared_details = inspection_tap(SDL_SCANCODE_F3);
                Check(shared_details && shared_details->level_details_open &&
                          shared_details->common_models_selected &&
                          !shared_details->model_inventory_available &&
                          shared_details->model_inventory_candidates == 0U &&
                          !shared_details->telemetry_hud_enabled &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              gpu_details.textures.resident_slots,
                    "F3 distinguishes a missing COMMON library from an empty level inventory");
                const auto local_details = inspection_tap(SDL_SCANCODE_F3);
                Check(local_details && local_details->level_details_open &&
                          !local_details->common_models_selected &&
                          local_details->model_inventory_available &&
                          !local_details->telemetry_hud_enabled,
                    "F3 restores local models and preserves diagnostic telemetry state");
                const auto details_idle = inspection_frame(0);
                const auto gpu_details_idle = Access::HostGpuSnapshot(app);
                Check(details_idle && details_idle->level_details_open &&
                          gpu_details_idle.textures.resident_slots ==
                              gpu_details.textures.resident_slots &&
                          Access::ActiveMeshDrawList(app).empty() &&
                          Access::ActiveOverlayDrawList(app).size() == 1U,
                    "idle details frames reuse the panel texture and keep geometry hidden");
                Check(PushKey(SDL_SCANCODE_W, true),
                    "details panel inspection movement enqueues");
                const auto details_move = inspection_frame(17);
                Check(details && details_move && details_move->level_details_open &&
                          details_move->active_camera_eye == details->active_camera_eye &&
                          details_move->player_state == details->player_state,
                    "opaque details panel freezes the independent camera and player");
                Check(PushKey(SDL_SCANCODE_W, false),
                    "details panel inspection movement releases");
                (void)inspection_frame(0);

                const auto details_beta = inspection_tap(SDL_SCANCODE_F8);
                const auto gpu_details_beta = Access::HostGpuSnapshot(app);
                Check(details_beta && details_beta->level_details_open &&
                          details_beta->active_level_code == "BETA" &&
                          details_beta->active_pop_npc_count == 2U &&
                          details_beta->model_inventory_available &&
                          details_beta->model_inventory_candidates == 0U &&
                          Access::ActiveMeshDrawList(app).empty() &&
                          Access::ActiveOverlayDrawList(app).size() == 1U &&
                          gpu_details_beta.textures.resident_slots ==
                              gpu_details.textures.resident_slots,
                    "F8 preserves the opaque panel while refreshing BETA metadata without texture growth");
                Check(Access::RememberedLevelCount(app) == 2U,
                    "a successful switch keeps both completed level inventories distinct from COMMON");
                const auto details_alpha = inspection_tap(SDL_SCANCODE_F9);
                const auto gpu_details_alpha = Access::HostGpuSnapshot(app);
                Check(details_alpha && details_alpha->level_details_open &&
                          details_alpha->active_level_code == "ALPHA" &&
                          details_alpha->active_pop_npc_count == 1U &&
                          details_alpha->model_inventory_available &&
                          details_alpha->model_inventory_candidates == 0U &&
                          Access::ActiveMeshDrawList(app).empty() &&
                          Access::ActiveOverlayDrawList(app).size() == 1U &&
                          gpu_details_alpha.textures.resident_slots ==
                              gpu_details.textures.resident_slots,
                    "F9 preserves the opaque panel while refreshing ALPHA metadata without texture growth");

                const auto details_closed = inspection_tap(SDL_SCANCODE_F1);
                const auto gpu_details_closed = Access::HostGpuSnapshot(app);
                Check(details_closed && !details_closed->level_details_open &&
                          details_closed->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                          Access::ActiveMeshDrawList(app).size() == details_closed->level_mesh_count &&
                          Access::ActiveOverlayDrawList(app).size() == 1U &&
                          gpu_details_closed.textures.resident_slots ==
                              gpu_before_details.textures.resident_slots,
                    "F1 returns to level info, restores geometry and releases the details texture");
                Check(PushKey(SDL_SCANCODE_W, true),
                    "inspection movement after closing details enqueues");
                const auto details_resumed = inspection_frame(17);
                Check(details_closed && details_resumed &&
                          details_resumed->active_camera_eye != details_closed->active_camera_eye &&
                          details_resumed->player_state == details_closed->player_state,
                    "closing details resumes independent inspection camera movement");
                Check(PushKey(SDL_SCANCODE_W, false),
                    "inspection movement after closing details releases");
                (void)inspection_frame(0);

                const auto details_reopened = inspection_tap(SDL_SCANCODE_F1);
                Check(details_reopened && details_reopened->level_details_open,
                    "F1 can reopen details after inspection resumes");
                const auto details_clean = inspection_tap(SDL_SCANCODE_F11);
                const auto gpu_details_clean = Access::HostGpuSnapshot(app);
                Check(details_clean && !details_clean->level_details_open &&
                          details_clean->view_mode == omega::app::Sandbox3DViewMode::Scenery &&
                          !details_clean->hud_active &&
                          Access::ActiveOverlayDrawList(app).empty() &&
                          Access::ActiveMeshDrawList(app).size() == details_clean->level_mesh_count &&
                          gpu_details_clean.textures.resident_slots ==
                              gpu_before_details.textures.resident_slots,
                    "F11 from details enters clean scenery and releases the opaque panel");
                (void)inspection_tap(SDL_SCANCODE_F11);
                const auto details_info_again = inspection_tap(SDL_SCANCODE_F11);
                Check(details_info_again && !details_info_again->level_details_open &&
                          details_info_again->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                          Access::ActiveOverlayDrawList(app).size() == 1U &&
                          Access::HostGpuSnapshot(app).textures.resident_slots ==
                              gpu_before_details.textures.resident_slots,
                    "cycling F11 returns to level info with details closed and no leaked texture");
                (void)inspection_tap(SDL_SCANCODE_F11);
                (void)inspection_tap(SDL_SCANCODE_F11);

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_clean = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_clean.textures.resident_slots + 2U ==
                              gpu_initial.textures.resident_slots,
                    "W17-1 multi-switch teardown releases 100% of GPU mesh and texture slots cleanly");
            }
        }

        // Verify that a failed PC agent restart cannot replace a mounted
        // scene with an arena and leave the next attempt without a level.
        iso_root.subdirs[0].subdirs[1] =
            build_level_dir("BETA", "TEX_B.TGA", "TEX_B.TDX", tex_b, 4.0F, 7U, {}, true);
        start_opts.data_root = work_dir / "agent-reset.iso";
        Check(WriteFixtureBytes(*start_opts.data_root, BuildSyntheticIso9660Image(iso_root)),
            "agent reset fixture writes a valid level with empty collision");
        auto reset_content = omega::runtime::StartContent(start_opts);
        auto reset_config = omega::runtime::ParseConfigText("");
        Check(reset_content && reset_config, "agent reset fixture mounts");
        if (reset_content && reset_config)
        {
            auto created = Access::CreateSandbox(std::move(*reset_config), settings,
                std::move(*reset_content), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(), "agent reset fixture starts in ALPHA");
            if (created)
            {
                auto& app = *created;
                const auto before = Access::HostGpuSnapshot(app);
                const bool refused = !Access::ResetAgentScene(app, "BETA");
                const auto after = Access::HostGpuSnapshot(app);
                const auto kept = app.sandbox_3d_snapshot();
                Check(refused && kept && kept->uses_loaded_level_geometry &&
                          kept->active_level_code == "ALPHA" && kept->level_switch_count == 0U &&
                          before.meshes.resident_slots == after.meshes.resident_slots &&
                          before.textures.resident_slots == after.textures.resident_slots,
                    "a fallback during owner change preserves the mounted level and GPU residency");
                const bool retried = Access::ResetAgentScene(app, "ALPHA");
                const auto fresh = app.sandbox_3d_snapshot();
                Check(retried && fresh && fresh->uses_loaded_level_geometry &&
                          fresh->active_level_code == "ALPHA" && fresh->level_switch_count == 1U,
                    "an agent can retry from the retained level");
                const auto fallback = app.SwitchSandbox3DLevel("BETA");
                const auto arena = app.sandbox_3d_snapshot();
                Check(fallback && arena && !arena->uses_loaded_level_geometry,
                    "the ordinary permissive switch actually accepts this fallback arena");
                Access::ReleaseDiagnosticScene(app);
            }
        }
    }

    // Part 2 & 3: Procedural Jump/Land/Footstep audio cues, Crouch/Sprint speed &
    //             stance camera offsets, Tab continuity while crouched, HUD badges,
    //             and F6/F7 checkpoint round-trip.
    {
        auto cfg = omega::runtime::ParseConfigText("");
        Check(cfg.has_value(), "W17-2 synthetic sandbox config parses");
        if (cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(), "W17-2 synthetic sandbox boots cleanly");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto clip_counts = Access::SandboxAudioClipCounts(app);
                const auto snap0 = app.sandbox_3d_snapshot();
                Check(snap0.has_value() &&
                          clip_counts.first == 6U &&
                          clip_counts.second == 9U &&
                          snap0->audio_jump_cues_triggered == 0U &&
                          snap0->audio_land_cues_triggered == 0U &&
                          snap0->audio_footstep_cues_triggered == 0U &&
                          snap0->active_level_code.empty() &&
                          snap0->available_level_count == 0U &&
                          !snap0->player_crouching &&
                          !snap0->player_sprinting &&
                          snap0->camera_stance_height_offset == 0.0F &&
                          snap0->camera_sprint_distance_offset == 0.0F &&
                          snap0->camera_air_height_offset == 0.0F,
                    "W17-2 synthetic sandbox initializes with 6/9 audio clips and zero stance/camera offsets");

                // Synthetic sandbox cleanly rejects level switching without mutating state.
                Check(!app.SwitchSandbox3DLevel("ALPHA").has_value() &&
                          !app.CycleSandbox3DLevel(1).has_value(),
                    "W17-2 synthetic sandbox without mounted game data rejects level switch cleanly");

                constexpr float kDt = 1.0F / 60.0F;
                Access::SetSandboxPlayerPosition(
                    app, omega::asset::Float3IR{.x = 0.0F, .y = -25.0F, .z = 2.0F});
                Check(app.StepSandbox3D({}, kDt).has_value(), "W17-2 settle step succeeds");

                // Walk forward 40 ticks -> triggers >= 2 alternating footstep cues with nonzero audio.
                for (int i = 0; i < 40; ++i)
                    static_cast<void>(app.StepSandbox3D({.move_forward = 1.0F}, kDt));
                const auto after_walk = app.sandbox_3d_snapshot();
                Check(after_walk.has_value() &&
                          after_walk->audio_footstep_cues_triggered >= 2U &&
                          after_walk->audio_mixed_frames > 0U &&
                          after_walk->audio_nonzero_samples > 0U,
                    "W17-2 grounded walking triggers >= 2 procedural footstep cues and mixes nonzero PCM");

                // Jump launch -> audio_jump_cues_triggered == 1 and AIR badge; land -> land cue == 1.
                Check(app.StepSandbox3D({.jump_pressed = true}, kDt).has_value(),
                    "W17-2 jump step succeeds");
                const auto after_jump = app.sandbox_3d_snapshot();
                Check(after_jump.has_value() &&
                          !after_jump->player_state.grounded &&
                          after_jump->audio_jump_cues_triggered == 1U &&
                          after_jump->audio_land_cues_triggered == 0U &&
                          after_jump->hud_text.find("AIR") != std::string::npos,
                    "W17-2 grounded jump triggers jump cue (1) and displays AIR HUD badge");

                for (int i = 0; i < 100; ++i)
                {
                    static_cast<void>(app.StepSandbox3D({}, kDt));
                    if (const auto s = app.sandbox_3d_snapshot(); s && s->player_state.grounded)
                        break;
                }
                const auto after_land = app.sandbox_3d_snapshot();
                Check(after_land.has_value() &&
                          after_land->player_state.grounded &&
                          after_land->audio_land_cues_triggered == 1U,
                    "W17-2 landing triggers procedural land cue (1)");

                // Measure baseline walking speed over 15 ticks from clear origin (0, -25, 2).
                Access::SetSandboxPlayerPosition(
                    app, omega::asset::Float3IR{.x = 0.0F, .y = -25.0F, .z = 2.0F});
                for (int i = 0; i < 60; ++i)
                    static_cast<void>(app.StepSandbox3D({}, kDt));
                const auto stand_snap = app.sandbox_3d_snapshot();
                const float eye_z_stand = stand_snap ? stand_snap->active_camera_eye.z : 0.0F;
                const float walk_y0 = stand_snap ? stand_snap->player_state.position.y : 0.0F;
                for (int i = 0; i < 15; ++i)
                    static_cast<void>(app.StepSandbox3D({.move_forward = 1.0F}, kDt));
                const float walk_dy =
                    app.sandbox_3d_snapshot()->player_state.position.y - walk_y0;

                // Crouch: slower speed, lowered stance offset & camera eye, CRH HUD, Tab continuity.
                Access::SetSandboxPlayerPosition(
                    app, omega::asset::Float3IR{.x = 0.0F, .y = -25.0F, .z = 2.0F});
                static_cast<void>(app.StepSandbox3D({}, kDt));
                const float crouch_y0 = app.sandbox_3d_snapshot()->player_state.position.y;
                for (int i = 0; i < 15; ++i)
                {
                    static_cast<void>(app.StepSandbox3D(
                        {.move_forward = 1.0F, .crouch_held = true}, kDt));
                }
                const auto crouch_snap = app.sandbox_3d_snapshot();
                const float crouch_dy =
                    crouch_snap ? (crouch_snap->player_state.position.y - crouch_y0) : 0.0F;
                Check(crouch_snap.has_value() &&
                          crouch_snap->player_crouching &&
                          !crouch_snap->player_sprinting &&
                          walk_dy > 4.0F &&
                          crouch_dy > 1.0F &&
                          crouch_dy < walk_dy * 0.70F &&
                          crouch_snap->camera_stance_height_offset < -0.2F &&
                          crouch_snap->active_camera_eye.z < eye_z_stand - 0.15F &&
                          crouch_snap->player_crouch_blend > 0.5F &&
                          crouch_snap->hud_text.find("CRH") != std::string::npos,
                    "W17-2 crouch scales speed down (~0.55x), lowers camera stance offset & eye Z, blends skeleton, and shows CRH HUD badge");

                const auto view_before_tab = Access::ActiveCameraWorldToView(app);
                const auto toggled_ff = app.ToggleSandbox3DCameraMode();
                const auto view_after_tab = Access::ActiveCameraWorldToView(app);
                bool tab_crouch_continuous =
                    view_before_tab.has_value() && view_after_tab.has_value();
                if (tab_crouch_continuous)
                {
                    for (std::size_t m = 0U; m < 16U; ++m)
                    {
                        if (std::fabs(view_before_tab->row_major[m] -
                                      view_after_tab->row_major[m]) > 1e-4F)
                        {
                            tab_crouch_continuous = false;
                            break;
                        }
                    }
                }
                Check(toggled_ff.has_value() &&
                          *toggled_ff == omega::app::Sandbox3DCameraMode::FreeFly &&
                          tab_crouch_continuous,
                    "W17-2 Tab Follow->FreeFly preserves world_to_view within 1e-4F while crouched");
                Check(app.ToggleSandbox3DCameraMode().has_value(),
                    "W17-2 returns to ThirdPersonFollow after crouched Tab test");

                // Sprint: faster speed (~1.35x), widened camera distance offset, RUN HUD badge.
                Access::SetSandboxPlayerPosition(
                    app, omega::asset::Float3IR{.x = 0.0F, .y = -25.0F, .z = 2.0F});
                for (int i = 0; i < 25; ++i)
                    static_cast<void>(app.StepSandbox3D({}, kDt));
                const float sprint_y0 = app.sandbox_3d_snapshot()->player_state.position.y;
                for (int i = 0; i < 15; ++i)
                {
                    static_cast<void>(app.StepSandbox3D(
                        {.move_forward = 1.0F, .sprint_held = true}, kDt));
                }
                const auto sprint_snap = app.sandbox_3d_snapshot();
                const float sprint_dy =
                    sprint_snap ? (sprint_snap->player_state.position.y - sprint_y0) : 0.0F;
                Check(sprint_snap.has_value() &&
                          sprint_snap->player_sprinting &&
                          !sprint_snap->player_crouching &&
                          sprint_dy > walk_dy * 1.20F &&
                          sprint_snap->camera_sprint_distance_offset > 0.5F &&
                          sprint_snap->hud_text.find("RUN") != std::string::npos,
                    "W17-2 sprint scales speed up (~1.35x), pulls follow camera back, and shows RUN HUD badge");

                // F6/F7 checkpoint round-trips sprint stance and camera offsets cleanly.
                const float saved_sprint_offset =
                    sprint_snap ? sprint_snap->camera_sprint_distance_offset : 0.0F;
                const float saved_stance_offset =
                    sprint_snap ? sprint_snap->camera_stance_height_offset : 0.0F;
                Check(app.CaptureSandbox3DCheckpoint().has_value(),
                    "W17-2 F6 checkpoint capture succeeds while sprinting");
                for (int i = 0; i < 20; ++i)
                    static_cast<void>(app.StepSandbox3D({.crouch_held = true}, kDt));
                const auto diverged = app.sandbox_3d_snapshot();
                Check(diverged.has_value() && diverged->player_crouching &&
                          !diverged->player_sprinting &&
                          diverged->camera_stance_height_offset < -0.2F,
                    "W17-2 state diverges to crouching before F7 restore");
                Check(app.RestoreSandbox3DCheckpoint().has_value(),
                    "W17-2 F7 checkpoint restore succeeds");
                const auto restored = app.sandbox_3d_snapshot();
                Check(restored.has_value() &&
                          restored->player_sprinting &&
                          !restored->player_crouching &&
                          std::fabs(restored->camera_sprint_distance_offset -
                                    saved_sprint_offset) < 1e-5F &&
                          std::fabs(restored->camera_stance_height_offset -
                                    saved_stance_offset) < 1e-5F,
                    "W17-2 F7 checkpoint restores sprint stance and camera offsets accurately");

                // Mouse-look capture displays MLK badge when space permits and HUD stays
                // within the 73-char 448px bar width with single-blit overlay_draw_list.
                Access::SetFrontEndMode(app, omega::app::FrontEndMode::DiagnosticPlay);
                Check(app.StepSandbox3D({.toggle_mouse_look_capture = true}, kDt).has_value(),
                    "W17-2 toggle mouse_look_captured succeeds");
                const auto hud_snap = app.sandbox_3d_snapshot();
                Check(hud_snap.has_value() &&
                          hud_snap->hud_text.find("MLK") != std::string::npos &&
                          hud_snap->hud_text.size() <= 73U &&
                          Access::ActiveOverlayDrawList(app).size() == 1U,
                    "W17-2 mouse_look_captured displays MLK HUD badge within 73-char budget and single-blit overlay");

                // Crouched pitch sweep hits zero-deadzone clamp and reverses immediately on first down step.
                for (int i = 0; i < 20; ++i)
                {
                    static_cast<void>(app.StepSandbox3D(
                        {.mouse_delta_y = -400.0F, .crouch_held = true}, kDt));
                }
                const auto crouch_max_pitch = app.sandbox_3d_snapshot();
                static_cast<void>(app.StepSandbox3D(
                    {.release_mouse_look_capture = true, .crouch_held = true}, kDt));
                Check(app.StepSandbox3D({.mouse_delta_y = 25.0F, .crouch_held = true}, kDt)
                          .has_value(),
                    "W17-2 single downward step from crouched max pitch succeeds");
                const auto crouch_first_down = app.sandbox_3d_snapshot();
                Check(crouch_max_pitch.has_value() && crouch_first_down.has_value() &&
                          crouch_first_down->follow_pitch_offset <
                              crouch_max_pitch->follow_pitch_offset - 0.01F &&
                          crouch_first_down->active_camera_eye.z >
                              crouch_max_pitch->active_camera_eye.z + 0.10F,
                    "W17-2 crouched follow-camera pitch clamp has zero reversal deadzone");

                // FreeFly mode must NEVER launch player or fire jump/land/footstep audio cues.
                Check(app.ToggleSandbox3DCameraMode().has_value(),
                    "W17-2 switches to FreeFly for audio-isolation check");
                const auto ff_cue_before = app.sandbox_3d_snapshot();
                for (int i = 0; i < 15; ++i)
                {
                    static_cast<void>(app.StepSandbox3D(
                        {.move_forward = 1.0F, .jump_pressed = (i == 0)}, kDt));
                }
                const auto ff_cue_after = app.sandbox_3d_snapshot();
                Check(ff_cue_before.has_value() && ff_cue_after.has_value() &&
                          ff_cue_after->audio_jump_cues_triggered ==
                              ff_cue_before->audio_jump_cues_triggered &&
                          ff_cue_after->audio_land_cues_triggered ==
                              ff_cue_before->audio_land_cues_triggered &&
                          ff_cue_after->audio_footstep_cues_triggered ==
                              ff_cue_before->audio_footstep_cues_triggered &&
                          std::fabs(ff_cue_after->player_state.position.z -
                                    ff_cue_before->player_state.position.z) < 1e-4F,
                    "W17-2 FreeFly mode never triggers player jump, landing, or footstep cues");

                // Dead player must NEVER fire jump, landing, or footstep cues even when falling/sliding.
                Check(app.ToggleSandbox3DCameraMode().has_value(),
                    "W17-2 returns to ThirdPersonFollow for dead-state audio-isolation check");
                Access::SetSandboxPlayerDeadAirborne(
                    app, omega::asset::Float3IR{.x = 0.0F, .y = -10.0F, .z = 6.0F},
                    omega::asset::Float3IR{.x = 6.0F, .y = 6.0F, .z = -2.0F});
                const auto dead_cue_before = app.sandbox_3d_snapshot();
                for (int i = 0; i < 40; ++i)
                {
                    static_cast<void>(app.StepSandbox3D(
                        {.move_forward = 1.0F, .jump_pressed = (i == 20)}, kDt));
                }
                const auto dead_cue_after = app.sandbox_3d_snapshot();
                Check(dead_cue_before.has_value() && dead_cue_after.has_value() &&
                          !dead_cue_after->player_health.alive &&
                          dead_cue_after->player_state.grounded &&
                          dead_cue_after->audio_jump_cues_triggered ==
                              dead_cue_before->audio_jump_cues_triggered &&
                          dead_cue_after->audio_land_cues_triggered ==
                              dead_cue_before->audio_land_cues_triggered &&
                          dead_cue_after->audio_footstep_cues_triggered ==
                              dead_cue_before->audio_footstep_cues_triggered,
                    "W17-2 dead player landing or sliding never triggers jump, land, or footstep cues");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W17-2 synthetic audio/stance test tears down with zero GPU leaks");
            }
        }
    }

    std::error_code rm_ec;
    std::filesystem::remove_all(work_dir, rm_ec);
}

void TestWave18AtmosphereBriefingAndCombatFeel(
    const omega::runtime::RuntimeSettings& settings)
{
    // 31. Wave 18:
    //     (1) Unobstructed sleek floor-pad objective beacon preserving trigger physics.
    //     (2) Tactical over-the-shoulder aim mode (V / aim_held): camera_aim_blend,
    //         player_aim_blend, closer + right-shoulder active_camera_eye shift,
    //         Tab Follow->FreeFly world_to_view continuity <= 1e-4F, sprint override,
    //         AIM HUD badge (<= 73 chars, 1 overlay blit), F6/F7 round-trip, and
    //         non-sandbox 26-binding / 9-action isolation.
    //     (3) Visual hitscan weapon tracers (spawn + decay to 0 after > 0.12s) and
    //         crisp procedural hit-confirm audio cue (6/9 clips, audio_hit_cues_triggered,
    //         nonzero mixed PCM).
    //     (4) Distinct raised-weapon alert NPC mesh pose (npc_alert_mesh_active)
    //         lazily uploaded on alert and released cleanly on neutralize/restore/teardown.
    //     (5) Mounted multi-level ISO -> BriefingRoomSession population via
    //         BuildMountedLevelBriefingScenes, SelectNextBriefingScene +
    //         DeploySelectedBriefingLevel transactional switch with zero GPU leaks,
    //         and fail-closed rejection when sandbox inactive or scene locked.
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-w18-combat-feel-briefing-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(work_dir, dir_ec);
    Check(!dir_ec, "W18 temp directory creates cleanly");
    if (dir_ec)
        return;

    // Part A: Tactical OTS aim, tracers, hit-confirm audio cue, alert NPC mesh,
    //         and locked-scene fail-closed rejection in synthetic --3d-sandbox.
    {
        auto cfg = omega::runtime::ParseConfigText("");
        Check(cfg.has_value(), "W18-A synthetic sandbox config parses");
        if (cfg)
        {
            auto created = Access::CreateSandbox(std::move(*cfg), settings,
                omega::runtime::ContentStartupState{}, false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(), "W18-A synthetic sandbox boots cleanly");
            if (created)
            {
                auto app = std::move(*created);
                const auto gpu_before = Access::HostGpuSnapshot(app);
                const auto clip_counts = Access::SandboxAudioClipCounts(app);
                const auto snap0 = app.sandbox_3d_snapshot();
                const auto trig0_floor_z = Access::SandboxTriggerVisualFloorZ(app, 0U);
                Check(snap0.has_value() &&
                          trig0_floor_z.has_value() &&
                          std::fabs(*trig0_floor_z - 0.09F) < 0.05F &&
                          clip_counts.first == 6U &&
                          clip_counts.second == 9U &&
                          Access::HasInputBinding(app,
                              omega::runtime::InputDevice::Keyboard,
                              static_cast<std::uint16_t>(SDL_SCANCODE_V),
                              Access::SandboxAimAction()) &&
                          Access::HasInputBinding(app,
                              omega::runtime::InputDevice::Keyboard,
                              static_cast<std::uint16_t>(SDL_SCANCODE_LEFTBRACKET),
                              Access::SandboxBriefingPrevAction()) &&
                          Access::HasInputBinding(app,
                              omega::runtime::InputDevice::Keyboard,
                              static_cast<std::uint16_t>(SDL_SCANCODE_RIGHTBRACKET),
                              Access::SandboxBriefingNextAction()) &&
                          Access::HasInputBinding(app,
                              omega::runtime::InputDevice::Keyboard,
                              static_cast<std::uint16_t>(SDL_SCANCODE_F4),
                              Access::SandboxBriefingDeployAction()) &&
                          !snap0->player_aiming &&
                          snap0->camera_aim_blend == 0.0F &&
                          snap0->active_tracer_count == 0U &&
                          snap0->tracers_spawned == 0U &&
                          snap0->audio_hit_cues_triggered == 0U &&
                          !snap0->npc_alert_mesh_active &&
                          !Access::SandboxNpcAlertMeshHandle(app).valid() &&
                          snap0->hud_text.find("AMMO 6/18") != std::string::npos &&
                          snap0->hud_text.find("SLOT 1") != std::string::npos &&
                          snap0->hud_text.find("CAM FOLLOW") != std::string::npos &&
                          snap0->hud_text.find("OBJ 0/2") != std::string::npos &&
                          snap0->hud_text.find("PH 1/2") != std::string::npos &&
                          snap0->hud_text.find("HP 100") != std::string::npos &&
                          snap0->hud_text.find("NPC PATROL") != std::string::npos &&
                          snap0->hud_text.find("AIM") == std::string::npos,
                    "W18-A synthetic sandbox boots with V->Aim binding, 6/9 clips, zero aim/tracer/alert state, and untouched default HUD");

                // Default SDK-6 briefing roster stays intact when no content is mounted:
                // locked slot 1 fails closed on DeploySelectedBriefingLevel(), and unlocked
                // slot 0 fails closed with no mounted levels.
                Check(app.briefing_room_session().scenes().size() == 3U &&
                          app.briefing_room_session().selected_index() == 0U,
                    "W18-A synthetic sandbox keeps 3 default SDK-6 briefing scenes");
                const auto deploy_unmounted = app.DeploySelectedBriefingLevel();
                Check(!deploy_unmounted.has_value(),
                    "W18-A DeploySelectedBriefingLevel rejects unmounted synthetic sandbox");
                app.SelectNextBriefingScene();
                Check(app.briefing_room_session().selected_index() == 1U &&
                          !app.briefing_room_session().CanDeploySelectedScene(),
                    "W18-A slot 1 in default briefing roster is locked");
                const auto deploy_locked = app.DeploySelectedBriefingLevel();
                Check(!deploy_locked.has_value(),
                    "W18-A DeploySelectedBriefingLevel fails closed when selected briefing scene is locked");
                app.SelectPreviousBriefingScene();

                Access::SetFrontEndMode(app, omega::app::FrontEndMode::DiagnosticPlay);
                constexpr float kDt = 1.0F / 60.0F;
                Access::SetSandboxPlayerPosition(
                    app, omega::asset::Float3IR{.x = 0.0F, .y = -25.0F, .z = 2.0F});
                for (int i = 0; i < 10; ++i)
                    static_cast<void>(app.StepSandbox3D({}, kDt));
                const auto idle_snap = app.sandbox_3d_snapshot();
                Check(idle_snap.has_value() && idle_snap->camera_aim_blend == 0.0F,
                    "W18-A un-aimed baseline settles at exact 0.0F camera_aim_blend");

                // Hold aim_held + sprint_held + move_forward: aim overrides sprint,
                // ramps camera_aim_blend and player_aim_blend, shifts eye closer and
                // laterally to right shoulder (-X at yaw=0), shows AIM HUD <= 73 chars.
                for (int i = 0; i < 30; ++i)
                {
                    Check(app.StepSandbox3D(
                              {.move_forward = 1.0F,
                               .sprint_held = true,
                               .aim_held = true},
                              kDt)
                              .has_value(),
                        "W18-A tactical aim step succeeds");
                }
                const auto aim_snap = app.sandbox_3d_snapshot();
                const float idle_dist_y = idle_snap
                    ? (idle_snap->player_state.position.y - idle_snap->active_camera_eye.y)
                    : 0.0F;
                const float aim_dist_y = aim_snap
                    ? (aim_snap->player_state.position.y - aim_snap->active_camera_eye.y)
                    : 0.0F;
                const float aim_lateral_x = aim_snap
                    ? (aim_snap->active_camera_eye.x - aim_snap->player_state.position.x)
                    : 0.0F;
                Check(idle_snap.has_value() && aim_snap.has_value() &&
                          aim_snap->player_aiming &&
                          !aim_snap->player_sprinting &&
                          aim_snap->camera_aim_blend > 0.90F &&
                          aim_snap->player_aim_blend > 0.90F &&
                          aim_dist_y < idle_dist_y - 3.5F &&
                          aim_snap->active_camera_eye.z <
                              idle_snap->active_camera_eye.z - 0.5F &&
                          aim_lateral_x < -1.2F &&
                          aim_snap->hud_text.find("AIM") != std::string::npos &&
                          aim_snap->hud_text.size() <= 73U &&
                          Access::ActiveOverlayDrawList(app).size() == 1U,
                    "W18-A tactical aim overrides sprint, tightens follow distance/height with right-shoulder offset, raises weapon blend, and shows AIM HUD badge within 73 chars");

                // Tab Follow->FreeFly continuity <= 1e-4F while aiming over the shoulder.
                const auto view_before_tab = Access::ActiveCameraWorldToView(app);
                const auto toggled_ff = app.ToggleSandbox3DCameraMode();
                const auto view_after_tab = Access::ActiveCameraWorldToView(app);
                bool tab_aim_continuous =
                    view_before_tab.has_value() && view_after_tab.has_value();
                if (tab_aim_continuous)
                {
                    for (std::size_t m = 0U; m < 16U; ++m)
                    {
                        if (std::fabs(view_before_tab->row_major[m] -
                                      view_after_tab->row_major[m]) > 1e-4F)
                        {
                            tab_aim_continuous = false;
                            break;
                        }
                    }
                }
                Check(toggled_ff.has_value() &&
                          *toggled_ff == omega::app::Sandbox3DCameraMode::FreeFly &&
                          tab_aim_continuous,
                    "W18-A Tab Follow->FreeFly preserves world_to_view within 1e-4F while aiming over-the-shoulder");
                Check(app.ToggleSandbox3DCameraMode().has_value(),
                    "W18-A returns cleanly to ThirdPersonFollow after aim Tab check");

                // B1 regression: aiming backed directly against a BVH wall (y=12 face
                // behind player at (-18, 14.05, 2) facing +Y) must clip camera while
                // keeping view forward yaw within <= 2 deg of player_yaw (zero yaw whip!)
                // and preserving Tab FreeFly world_to_view continuity <= 1e-4F.
                {
                    Access::SetSandboxPlayerPosition(
                        app, omega::asset::Float3IR{.x = -18.0F, .y = 14.05F, .z = 2.0F});
                    for (int i = 0; i < 10; ++i)
                    {
                        Check(app.StepSandbox3D({.aim_held = true}, kDt).has_value(),
                            "W18-A back-to-wall aim step succeeds");
                    }
                    const auto wall_aim_snap = app.sandbox_3d_snapshot();
                    const auto wall_view_before = Access::ActiveCameraWorldToView(app);
                    float back_wall_yaw_err = 99.0F;
                    if (wall_aim_snap && wall_view_before)
                    {
                        const float fx = wall_view_before->row_major[8U];
                        const float fy = wall_view_before->row_major[9U];
                        const float cam_yaw = std::atan2(fx, fy);
                        back_wall_yaw_err = std::fabs(cam_yaw - wall_aim_snap->player_yaw);
                    }
                    const auto wall_tab_ff = app.ToggleSandbox3DCameraMode();
                    const auto wall_view_after = Access::ActiveCameraWorldToView(app);
                    bool wall_tab_continuous =
                        wall_view_before.has_value() && wall_view_after.has_value();
                    if (wall_tab_continuous)
                    {
                        for (std::size_t m = 0U; m < 16U; ++m)
                        {
                            if (std::fabs(wall_view_before->row_major[m] -
                                          wall_view_after->row_major[m]) > 1e-4F)
                            {
                                wall_tab_continuous = false;
                                break;
                            }
                        }
                    }
                    Check(wall_aim_snap.has_value() &&
                              wall_aim_snap->player_aiming &&
                              wall_aim_snap->follow_camera_clipped &&
                              back_wall_yaw_err <= 0.035F &&
                              wall_tab_ff.has_value() &&
                              *wall_tab_ff == omega::app::Sandbox3DCameraMode::FreeFly &&
                              wall_tab_continuous,
                        "W18-A B1 back-to-wall aim clips cleanly with <=2 deg yaw deviation and <=1e-4F Tab continuity");
                    Check(app.ToggleSandbox3DCameraMode().has_value(),
                        "W18-A returns cleanly to ThirdPersonFollow after back-to-wall check");

                    // Right-hand shoulder probe: place player 0.9u from the x=-14 wall
                    // along screen-right (-X at yaw=0) and refresh camera directly ->
                    // shoulder probe clamps lateral shift so eye never penetrates x=-14,
                    // yaw stays <= 2 deg of player_yaw, and Tab continuity <= 1e-4F.
                    Access::SetSandboxPlayerPosition(
                        app, omega::asset::Float3IR{.x = -13.1F, .y = 10.0F, .z = 2.0F});
                    Check(app.SetSandbox3DCameraMode(
                                 omega::app::Sandbox3DCameraMode::ThirdPersonFollow)
                              .has_value(),
                        "W18-A right-wall shoulder-probe refresh succeeds");
                    const auto right_wall_snap = app.sandbox_3d_snapshot();
                    const auto right_view_before = Access::ActiveCameraWorldToView(app);
                    float right_wall_yaw_err = 99.0F;
                    if (right_wall_snap && right_view_before)
                    {
                        const float fx = right_view_before->row_major[8U];
                        const float fy = right_view_before->row_major[9U];
                        right_wall_yaw_err =
                            std::fabs(std::atan2(fx, fy) - right_wall_snap->player_yaw);
                    }
                    const auto right_tab_ff = app.ToggleSandbox3DCameraMode();
                    const auto right_view_after = Access::ActiveCameraWorldToView(app);
                    bool right_tab_continuous =
                        right_view_before.has_value() && right_view_after.has_value();
                    if (right_tab_continuous)
                    {
                        for (std::size_t m = 0U; m < 16U; ++m)
                        {
                            if (std::fabs(right_view_before->row_major[m] -
                                          right_view_after->row_major[m]) > 1e-4F)
                            {
                                right_tab_continuous = false;
                                break;
                            }
                        }
                    }
                    Check(right_wall_snap.has_value() &&
                              right_wall_snap->follow_camera_clipped &&
                              right_wall_snap->active_camera_eye.x > -14.0F &&
                              right_wall_snap->active_camera_eye.x > -13.8F &&
                              right_wall_yaw_err <= 0.035F &&
                              right_tab_ff.has_value() &&
                              right_tab_continuous,
                        "W18-A B1 right-hand wall shoulder probe scales lateral aim offset without wall penetration or yaw whip");
                    Check(app.ToggleSandbox3DCameraMode().has_value(),
                        "W18-A returns cleanly to ThirdPersonFollow after right-wall check");

                    // Restore open-space position & aiming blend for F6/F7 checkpoint test.
                    Access::SetSandboxPlayerPosition(
                        app, omega::asset::Float3IR{.x = 0.0F, .y = -13.0F, .z = 2.0F});
                    for (int i = 0; i < 10; ++i)
                        static_cast<void>(app.StepSandbox3D({.aim_held = true}, kDt));
                }

                // F6/F7 checkpoint round-trips player_aiming and camera_aim_blend accurately.
                const auto aim_before_chk = app.sandbox_3d_snapshot();
                const float saved_aim_blend =
                    aim_before_chk ? aim_before_chk->camera_aim_blend : 0.0F;
                Check(app.CaptureSandbox3DCheckpoint().has_value(),
                    "W18-A F6 checkpoint capture succeeds while aiming");
                for (int i = 0; i < 35; ++i)
                    static_cast<void>(app.StepSandbox3D({}, kDt));
                const auto released_aim = app.sandbox_3d_snapshot();
                Check(released_aim.has_value() &&
                          !released_aim->player_aiming &&
                          released_aim->camera_aim_blend < 0.10F &&
                          released_aim->hud_text.find("AIM") == std::string::npos,
                    "W18-A releasing aim decays camera_aim_blend and clears AIM HUD badge");
                Check(app.RestoreSandbox3DCheckpoint().has_value(),
                    "W18-A F7 checkpoint restore succeeds");
                const auto restored_aim = app.sandbox_3d_snapshot();
                Check(restored_aim.has_value() &&
                          restored_aim->player_aiming &&
                          std::fabs(restored_aim->camera_aim_blend - saved_aim_blend) < 1e-5F,
                    "W18-A F7 checkpoint restores player_aiming and camera_aim_blend accurately");

                // Live interactive 'V' hotkey hold activates tactical aim via Run(1).
                for (int i = 0; i < 35; ++i)
                    static_cast<void>(app.StepSandbox3D({}, kDt));
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                Check(PushKey(SDL_SCANCODE_V, true), "W18-A V aim keydown enqueues");
                Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
                auto v_aim_run = app.Run(1);
                Check(PushKey(SDL_SCANCODE_V, false), "W18-A V aim keyup enqueues");
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                const auto after_v_aim = app.sandbox_3d_snapshot();
                Check(v_aim_run.has_value() && after_v_aim.has_value() &&
                          after_v_aim->player_aiming &&
                          after_v_aim->camera_aim_blend > 0.0F,
                    "W18-A interactive V key activates tactical over-the-shoulder aim");

                // Capture clean pre-alert checkpoint at (0, 0, 2) (>20u outside NPC vision),
                // then step closer to (0, 5, 2) (outside trigger r=4 at y=10; shot intensity >= 0.268 > 0.25).
                Access::SetSandboxPlayerPosition(
                    app, omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 2.0F});
                for (int i = 0; i < 5; ++i)
                    static_cast<void>(app.StepSandbox3D({}, kDt));
                Check(app.CaptureSandbox3DCheckpoint().has_value(),
                    "W18-A pre-combat F6 checkpoint captures cleanly");

                // Fire hitscan shot straight into NPC 0: spawns tracer beam, triggers
                // crisp hit-confirm audio cue with nonzero PCM, and alerts NPC 0 ->
                // activates distinct raised-weapon npc_alert_mesh_handle!
                Access::SetSandboxPlayerPosition(
                    app, omega::asset::Float3IR{.x = 0.0F, .y = 5.0F, .z = 2.0F});
                const auto before_fire = app.sandbox_3d_snapshot();
                const std::uint64_t nonzero_before =
                    before_fire ? before_fire->audio_nonzero_samples : 0ULL;
                Check(app.StepSandbox3D({.fire_held = true}, kDt).has_value(),
                    "W18-A combat fire step succeeds");
                const auto after_fire = app.sandbox_3d_snapshot();
                Check(after_fire.has_value() &&
                          after_fire->player_shots_fired >= 1U &&
                          after_fire->player_hits_landed >= 1U &&
                          after_fire->tracers_spawned >= 1U &&
                          after_fire->active_tracer_count >= 1U &&
                          after_fire->audio_hit_cues_triggered >= 1U &&
                          after_fire->audio_nonzero_samples > nonzero_before &&
                          after_fire->alerted_or_chasing_npc_count >= 1U &&
                          after_fire->npc_alert_mesh_active &&
                          Access::SandboxNpcAlertMeshHandle(app).valid(),
                    "W18-A hitscan hit spawns active tracer, triggers crisp hit-confirm audio cue with nonzero PCM, and activates distinct alert NPC mesh pose");

                // Decay > 0.12s (10 ticks @ 60Hz = 0.167s < 0.40s NPC aim_up) clears active tracers cleanly
                // while throttled (~15 Hz) alert-NPC re-skinning keeps chasing leg cycles animated without
                // 60 Hz per-frame alert mesh churn (<= 4 alert handle replacements across 10 ticks).
                std::uint32_t alert_handle_changes = 0U;
                auto prev_alert_handle = Access::SandboxNpcAlertMeshHandle(app);
                for (int i = 0; i < 10; ++i)
                {
                    static_cast<void>(app.StepSandbox3D({}, kDt));
                    const auto cur_alert_handle = Access::SandboxNpcAlertMeshHandle(app);
                    if (cur_alert_handle != prev_alert_handle)
                    {
                        ++alert_handle_changes;
                        prev_alert_handle = cur_alert_handle;
                    }
                }
                const auto after_decay = app.sandbox_3d_snapshot();
                Check(after_decay.has_value() &&
                          after_decay->active_tracer_count == 0U &&
                          after_decay->tracers_spawned >= 1U &&
                          after_decay->npc_alert_mesh_active &&
                          Access::SandboxNpcAlertMeshHandle(app).valid() &&
                          alert_handle_changes <= 4U,
                    "W18-A weapon tracer decays to 0 after > 0.12s and npc_alert_mesh_handle stays throttled");

                // Restoring pre-alert checkpoint releases npc_alert_mesh_handle cleanly.
                Check(app.RestoreSandbox3DCheckpoint().has_value(),
                    "W18-A F7 restore to un-alerted patrol state succeeds");
                const auto after_restore_patrol = app.sandbox_3d_snapshot();
                Check(after_restore_patrol.has_value() &&
                          after_restore_patrol->alerted_or_chasing_npc_count == 0U &&
                          !after_restore_patrol->npc_alert_mesh_active &&
                          !Access::SandboxNpcAlertMeshHandle(app).valid() &&
                          after_restore_patrol->active_tracer_count == 0U,
                    "W18-A restoring un-alerted checkpoint releases npc_alert_mesh_handle cleanly");

                // Alert again, then neutralize NPC 0 -> releases npc_alert_mesh_handle cleanly.
                Access::SetSandboxPlayerPosition(
                    app, omega::asset::Float3IR{.x = 0.0F, .y = 5.0F, .z = 2.0F});
                Check(app.StepSandbox3D({.fire_held = true}, kDt).has_value(),
                    "W18-A re-alert fire step succeeds");
                const auto realert_snap = app.sandbox_3d_snapshot();
                Check(realert_snap.has_value() && realert_snap->npc_alert_mesh_active,
                    "W18-A re-alerting NPC reactivates npc_alert_mesh_active");
                for (int i = 0; i < 40; ++i)
                    static_cast<void>(app.StepSandbox3D({.fire_held = true}, kDt));
                const auto after_neutralize = app.sandbox_3d_snapshot();
                Check(after_neutralize.has_value() &&
                          after_neutralize->alive_npc_count == 0U &&
                          !after_neutralize->npc_alert_mesh_active &&
                          !Access::SandboxNpcAlertMeshHandle(app).valid(),
                    "W18-A neutralizing alerted NPC releases npc_alert_mesh_handle cleanly");

                Access::ReleaseDiagnosticScene(app);
                const auto gpu_after = Access::HostGpuSnapshot(app);
                Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                          gpu_after.textures.resident_slots + 2U ==
                              gpu_before.textures.resident_slots,
                    "W18-A teardown releases 100% of GPU mesh and texture slots with zero leaks");
            }
        }
    }

    // Part B: Mounted 3-level clean-room ISO9660 image (ZONEA, ZONEB, ZONEC) ->
    //         BriefingRoomSession populated via BuildMountedLevelBriefingScenes,
    //         non-sandbox 26-binding / 9-action isolation + fail-closed deploy,
    //         and live SelectNextBriefingScene() + DeploySelectedBriefingLevel()
    //         transactional level switching with zero GPU leaks.
    {
        auto build_clean_level_dir =
            [](const std::string_view code, const std::string_view tex_tga,
               const std::string_view tex_tdx, const std::vector<std::byte>& tdx_bytes,
               const float floor_z) -> SyntheticIsoDir {
            const std::vector<std::byte> col_floor =
                MakeIsoWalkableFloorCol(40.0F, floor_z);
            const std::vector<std::byte> vum0 =
                MakeIsoVumMaterialMatchedUsn1(tex_tga, -40.0F, 0.0F, -40.0F, 40.0F);
            const std::array<IsoHogMember, 2U> cell0_members{
                IsoHogMember{.name = "CELL0.VUM", .payload = vum0},
                IsoHogMember{.name = "FLOOR0.COL", .payload = col_floor},
            };
            const std::vector<std::byte> cell0_hog =
                MakeIsoMultiMemberHog(cell0_members, 11U);
            const std::array<IsoHogMember, 1U> data_members{
                IsoHogMember{.name = "CELL0.HOG", .payload = cell0_hog},
            };
            const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);
            std::vector<std::byte> pop_bytes;
            AppendIsoU32(pop_bytes, 70U);
            AppendIsoText(pop_bytes, "TER:");
            AppendIsoU32(pop_bytes, 1U);
            AppendIsoU32(pop_bytes, 4U);
            AppendIsoU32(pop_bytes, 10U);
            AppendIsoText(pop_bytes, "CELL0.VUM");
            pop_bytes.push_back(std::byte{0U});
            while ((pop_bytes.size() % 4U) != 0U)
                pop_bytes.push_back(std::byte{0U});
            AppendIsoText(pop_bytes, "GOB:");
            AppendIsoText(pop_bytes, "NPC:");
            AppendIsoU32(pop_bytes, 0U);
            AppendIsoText(pop_bytes, "WPN:");
            AppendIsoU32(pop_bytes, 0U);
            AppendIsoText(pop_bytes, "NOD:");
            AppendIsoU32(pop_bytes, 0U);
            AppendIsoText(pop_bytes, "GEN:");
            AppendIsoU32(pop_bytes, 0U);
            AppendIsoText(pop_bytes, "BOX:");
            AppendIsoU32(pop_bytes, 0U);

            const std::array<IsoHogMember, 1U> tex_members{
                IsoHogMember{.name = tex_tdx, .payload = tdx_bytes},
            };
            const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
            const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});
            return SyntheticIsoDir{
                .name = std::string(code),
                .files = {
                    SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                    SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                    SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                    SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                },
                .subdirs = {},
            };
        };

        const std::vector<std::byte> tex_a = MakeIsoSwizzledIndexed8Tdx32x32();
        const std::vector<std::byte> tex_b = MakeIsoSwizzledIndexed4Tdx32x32();
        SyntheticIsoDir iso_root{
            .name = "",
            .files = {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = IsoBytes(
                        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = IsoBytes("synthetic boot placeholder"),
                },
            },
            .subdirs = {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs = {
                        build_clean_level_dir("ZONEA", "TEX_A.TGA", "TEX_A.TDX", tex_a, 0.0F),
                        build_clean_level_dir("ZONEB", "TEX_B.TGA", "TEX_B.TDX", tex_b, 4.0F),
                        build_clean_level_dir("ZONEC", "TEX_A.TGA", "TEX_A.TDX", tex_a, 8.0F),
                    },
                },
            },
        };

        const std::filesystem::path iso_path = work_dir / "synthetic_w18_briefing_levels.iso";
        Check(WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)),
            "W18-B synthetic 3-level ISO writes cleanly");

        // Non-sandbox startup: preserves EXACTLY 26 bindings / 9 actions, populates
        // BriefingRoomSession with mounted levels, and rejects DeploySelectedBriefingLevel().
        {
            omega::runtime::LaunchOptions non_sb_opts{};
            non_sb_opts.data_root = iso_path;
            non_sb_opts.level_code = "ZONEA";
            auto non_sb_started = omega::runtime::StartContent(non_sb_opts);
            auto non_sb_cfg = omega::runtime::ParseConfigText("");
            Check(non_sb_started.has_value() && non_sb_cfg.has_value(),
                "W18-B non-sandbox StartContent mounts 3-level ISO");
            if (non_sb_started && non_sb_cfg)
            {
                auto non_sb_created = Access::CreateNonSandbox(
                    std::move(*non_sb_cfg), settings, std::move(*non_sb_started));
                Check(non_sb_created.has_value(),
                    "W18-B non-sandbox OmegaApp creates cleanly with mounted 3-level ISO");
                if (non_sb_created)
                {
                    auto non_sb_app = std::move(*non_sb_created);
                    const auto counts = Access::InputBindingCounts(non_sb_app);
                    const auto deploy_inactive = non_sb_app.DeploySelectedBriefingLevel();
                    Check(!non_sb_app.sandbox_3d_active() &&
                              counts.first == 26U &&
                              counts.second == 9U &&
                              non_sb_app.briefing_room_session().scenes().size() == 3U &&
                              !deploy_inactive.has_value(),
                        "W18-B non-sandbox preserves exact 26 bindings / 9 actions, loads 3 mounted briefing scenes, and fails closed on DeploySelectedBriefingLevel");
                    Access::ReleaseDiagnosticScene(non_sb_app);
                }
            }
        }

        // Sandbox startup: BriefingRoomSession populated via BuildMountedLevelBriefingScenes,
        // SelectNextBriefingScene() + DeploySelectedBriefingLevel() switches cleanly across
        // ZONEA -> ZONEB -> ZONEC with zero GPU leaks.
        {
            omega::runtime::LaunchOptions sb_opts{};
            sb_opts.data_root = iso_path;
            sb_opts.level_code = "ZONEA";
            auto started = omega::runtime::StartContent(sb_opts);
            auto cfg = omega::runtime::ParseConfigText("");
            Check(started.has_value() && cfg.has_value(),
                "W18-B sandbox StartContent mounts 3-level ISO on ZONEA");
            if (started && cfg)
            {
                auto created = Access::CreateSandbox(std::move(*cfg), settings,
                    std::move(*started), false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
                Check(created.has_value(),
                    "W18-B sandbox boots cleanly on ZONEA");
                if (created)
                {
                    auto app = std::move(*created);
                    const auto gpu_initial = Access::HostGpuSnapshot(app);
                    const auto& briefing0 = app.briefing_room_session();
                    const auto* sel0 = briefing0.selected_scene();
                    Check(briefing0.scenes().size() == 3U &&
                              briefing0.selected_index() == 0U &&
                              briefing0.CanDeploySelectedScene() &&
                              sel0 != nullptr &&
                              sel0->scene_id == "zonea" &&
                              sel0->display_label == "LEVEL ZONEA",
                        "W18-B mounted 3-level ISO populates BriefingRoomSession via BuildMountedLevelBriefingScenes");

                    // N9: Deploying the already-active level is a clean no-op (no reload).
                    const auto noop_deploy = app.DeploySelectedBriefingLevel();
                    const auto snap_after_noop = app.sandbox_3d_snapshot();
                    const auto gpu_after_noop = Access::HostGpuSnapshot(app);
                    Check(noop_deploy.has_value() && *noop_deploy == "ZONEA" &&
                              snap_after_noop.has_value() &&
                              snap_after_noop->active_level_code == "ZONEA" &&
                              snap_after_noop->level_switch_count == 0U &&
                              gpu_after_noop.meshes.resident_slots == gpu_initial.meshes.resident_slots &&
                              gpu_after_noop.textures.resident_slots == gpu_initial.textures.resident_slots,
                        "W18-B DeploySelectedBriefingLevel on already-active level is a zero-reload no-op");

                    // I1: Live interactive ']' + 'F4' + '[' hotkeys wired through RunLoop.
                    auto play_run = app.Run(1, -1,
                        omega::app::OmegaAppStartMode::ProjectDiagnosticPlay);
                    Check(play_run.has_value() &&
                              app.front_end_state().mode ==
                                  omega::app::FrontEndMode::DiagnosticPlay,
                        "W18-B enters DiagnosticPlay for live briefing hotkey verification");

                    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                    Check(PushKey(SDL_SCANCODE_RIGHTBRACKET, true) &&
                              PushKey(SDL_SCANCODE_RIGHTBRACKET, false),
                        "W18-B ']' briefing next hotkey enqueues");
                    auto next_key_run = app.Run(1);
                    const auto* sel1 = app.briefing_room_session().selected_scene();
                    Check(next_key_run.has_value() &&
                              app.briefing_room_session().selected_index() == 1U &&
                              sel1 != nullptr && sel1->scene_id == "zoneb",
                        "W18-B live ']' hotkey advances BriefingRoomSession to zoneb");
                    const auto selected_hint = app.sandbox_3d_snapshot();
                    Check(selected_hint &&
                              selected_hint->view_mode == omega::app::Sandbox3DViewMode::Diagnostics &&
                              !selected_hint->level_browser_open &&
                              !selected_hint->level_details_open &&
                              selected_hint->active_level_code == "ZONEA" &&
                              selected_hint->level_switch_count == 0U &&
                              selected_hint->hud_text.find("ZONEB") != std::string::npos &&
                              selected_hint->hud_text.find("F4") != std::string::npos,
                        "W29 diagnostic bracket selection advertises ZONEB and F4 without deploying or opening a panel");

                    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                    Check(PushKey(SDL_SCANCODE_F4, true) && PushKey(SDL_SCANCODE_F4, false),
                        "W18-B F4 briefing deploy hotkey enqueues");
                    auto f4_deploy_run = app.Run(1);
                    const auto snap_b = app.sandbox_3d_snapshot();
                    const auto gpu_b = Access::HostGpuSnapshot(app);
                    Check(f4_deploy_run.has_value() &&
                              snap_b.has_value() &&
                              snap_b->active_level_code == "ZONEB" &&
                              snap_b->active_level_index == 1U &&
                              snap_b->level_switch_count == 1U &&
                              std::fabs(snap_b->player_state.position.z - 6.0F) < 0.25F &&
                              app.briefing_room_session().selected_index() == 1U &&
                              gpu_b.meshes.resident_slots == gpu_initial.meshes.resident_slots &&
                              gpu_b.textures.resident_slots == gpu_initial.textures.resident_slots,
                        "W18-B live F4 hotkey deploys ZONEB (z=4 floor) through RunLoop with zero GPU leaks");

                    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                    Check(PushKey(SDL_SCANCODE_LEFTBRACKET, true) &&
                              PushKey(SDL_SCANCODE_LEFTBRACKET, false),
                        "W18-B '[' briefing previous hotkey enqueues");
                    auto prev_key_run = app.Run(1);
                    Check(prev_key_run.has_value() &&
                              app.briefing_room_session().selected_index() == 0U,
                        "W18-B live '[' hotkey moves BriefingRoomSession selection back to zonea");

                    app.SelectNextBriefingScene();
                    app.SelectNextBriefingScene();
                    const auto deployed_c = app.DeploySelectedBriefingLevel();
                    const auto snap_c = app.sandbox_3d_snapshot();
                    const auto gpu_c = Access::HostGpuSnapshot(app);
                    Check(deployed_c.has_value() && *deployed_c == "ZONEC" &&
                              snap_c.has_value() &&
                              snap_c->active_level_code == "ZONEC" &&
                              snap_c->active_level_index == 2U &&
                              snap_c->level_switch_count == 2U &&
                              std::fabs(snap_c->player_state.position.z - 10.0F) < 0.25F &&
                              app.briefing_room_session().selected_index() == 2U &&
                              gpu_c.meshes.resident_slots == gpu_initial.meshes.resident_slots &&
                              gpu_c.textures.resident_slots == gpu_initial.textures.resident_slots,
                        "W18-B DeploySelectedBriefingLevel switches cleanly to ZONEC (z=8 floor) with zero GPU leaks");

                    // Direct SwitchSandbox3DLevel keeps BriefingRoomSession selection synced.
                    const auto switched_a = app.SwitchSandbox3DLevel("ZONEA");
                    Check(switched_a.has_value() && *switched_a == "ZONEA" &&
                              app.briefing_room_session().selected_index() == 0U,
                        "W18-B SwitchSandbox3DLevel keeps BriefingRoomSession selected_index synced");

                    // N9: Unmatched briefing scene fails closed without mutating live level or leaking GPU slots.
                    const auto mounted_briefing_scenes = app.briefing_room_session().scenes();
                    Check(Access::SetBriefingScenesForTesting(app,
                              std::vector<omega::app::BriefingSceneEntry>{
                                  omega::app::BriefingSceneEntry{
                                      .mission_slot = 0U,
                                      .scene_id = "unmatched_zone",
                                      .display_label = "LEVEL UNMATCHED_ZONE",
                                      .relative_package_path = "level/unmatched_zone.oocook",
                                      .prereq_slots = {},
                                      .prereq_count = 0U,
                                  },
                              }),
                        "W18-B custom unmatched briefing scene sets cleanly for fail-closed check");
                    const auto unmatched_deploy = app.DeploySelectedBriefingLevel();
                    const auto snap_after_unmatched = app.sandbox_3d_snapshot();
                    const auto gpu_after_unmatched = Access::HostGpuSnapshot(app);
                    Check(!unmatched_deploy.has_value() &&
                              snap_after_unmatched.has_value() &&
                              snap_after_unmatched->active_level_code == "ZONEA" &&
                              snap_after_unmatched->level_switch_count == 3U &&
                              gpu_after_unmatched.meshes.resident_slots == gpu_initial.meshes.resident_slots &&
                              gpu_after_unmatched.textures.resident_slots == gpu_initial.textures.resident_slots,
                        "W18-B unmatched briefing scene fails closed without mutating ZONEA or leaking GPU slots");

                    // Reuse the mounted fixture after its original switch-count checks.
                    Check(Access::SetBriefingScenesForTesting(app, mounted_briefing_scenes),
                        "W29 restores mounted briefing scenes after fail-closed coverage");
                    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                    const auto browser_frame = [&](const int milliseconds) {
                        Access::SetNextRunElapsedOverride(app,
                            std::chrono::milliseconds(milliseconds));
                        Check(app.Run(1).has_value(), "W29 mounted browser event frame runs");
                        return app.sandbox_3d_snapshot();
                    };
                    const auto browser_tap = [&](const SDL_Scancode key) {
                        Check(PushKey(key, true) && PushKey(key, false),
                            "W29 mounted browser key tap enqueues");
                        return browser_frame(0);
                    };
                    const auto browser_info = browser_tap(SDL_SCANCODE_F11);
                    const auto gpu_browser_info = Access::HostGpuSnapshot(app);
                    Check(browser_info &&
                              browser_info->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                              !browser_info->level_browser_open && !browser_info->level_details_open,
                        "W29 F11 enters level info before opening the mounted browser");
                    const auto browser_b = browser_tap(SDL_SCANCODE_RIGHTBRACKET);
                    const auto gpu_browser_b = Access::HostGpuSnapshot(app);
                    Check(browser_b && browser_info && browser_b->level_browser_open &&
                              browser_b->level_details_open &&
                              browser_b->active_level_code == "ZONEA" &&
                              browser_b->level_switch_count == browser_info->level_switch_count &&
                              app.briefing_room_session().selected_index() == 1U &&
                              Access::ActiveMeshDrawList(app).empty() &&
                              Access::ActiveOverlayDrawList(app).size() == 1U &&
                              gpu_browser_b.meshes.resident_slots == gpu_browser_info.meshes.resident_slots &&
                              gpu_browser_b.textures.resident_slots == gpu_browser_info.textures.resident_slots + 1U,
                        "W29 bracket opens an opaque browser on ZONEB without switching ZONEA and uses one panel texture");
                    Check(PushKey(SDL_SCANCODE_W, true) && PushKey(SDL_SCANCODE_F, true),
                        "W29 browser movement and fire inputs enqueue");
                    const auto browser_paused = browser_frame(34);
                    Check(browser_b && browser_paused && browser_paused->level_browser_open &&
                              browser_paused->player_state == browser_b->player_state &&
                              browser_paused->active_camera_eye == browser_b->active_camera_eye &&
                              browser_paused->player_health.hitpoints == browser_b->player_health.hitpoints &&
                              browser_paused->active_magazine_ammo == browser_b->active_magazine_ammo &&
                              browser_paused->player_shots_fired == browser_b->player_shots_fired &&
                              browser_paused->npc_shots_fired == browser_b->npc_shots_fired,
                        "W29 open browser pauses actor simulation, fire and inspection camera movement");
                    Check(PushKey(SDL_SCANCODE_W, false) && PushKey(SDL_SCANCODE_F, false),
                        "W29 browser movement and fire inputs release");
                    (void)browser_frame(0);
                    const auto browser_c = browser_tap(SDL_SCANCODE_RIGHTBRACKET);
                    Check(browser_c && browser_c->level_browser_open &&
                              browser_c->active_level_code == "ZONEA" &&
                              app.briefing_room_session().selected_index() == 2U,
                        "W29 second bracket advances open browser to ZONEC without loading it");
                    const auto browser_end = browser_tap(SDL_SCANCODE_RIGHTBRACKET);
                    Check(browser_end && browser_end->level_browser_open &&
                              app.briefing_room_session().selected_index() == 2U,
                        "W29 browser keeps the last entry selected at the end of the list");
                    const auto browser_previous = browser_tap(SDL_SCANCODE_LEFTBRACKET);
                    Check(browser_previous && browser_previous->level_browser_open &&
                              browser_previous->active_level_code == "ZONEA" &&
                              app.briefing_room_session().selected_index() == 1U &&
                              Access::HostGpuSnapshot(app).textures.resident_slots ==
                                  gpu_browser_b.textures.resident_slots,
                        "W29 browser moves back to ZONEB while reusing the panel texture");
                    (void)browser_tap(SDL_SCANCODE_LEFTBRACKET);
                    const auto browser_first = browser_tap(SDL_SCANCODE_LEFTBRACKET);
                    Check(browser_first && browser_first->level_browser_open &&
                              app.briefing_room_session().selected_index() == 0U,
                        "W29 browser keeps the first entry selected at the start of the list");
                    (void)browser_tap(SDL_SCANCODE_RIGHTBRACKET);
                    const auto browser_before_cancel = browser_tap(SDL_SCANCODE_RIGHTBRACKET);
                    Check(browser_before_cancel && browser_before_cancel->level_browser_open &&
                              app.briefing_room_session().selected_index() == 2U &&
                              Access::HostGpuSnapshot(app).textures.resident_slots ==
                                  gpu_browser_b.textures.resident_slots,
                        "W29 browsing all entries keeps the panel resident before cancel");
                    const auto browser_cancel = browser_tap(SDL_SCANCODE_F1);
                    Check(browser_cancel && browser_info && !browser_cancel->level_browser_open &&
                              !browser_cancel->level_details_open &&
                              browser_cancel->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                              browser_cancel->active_level_code == "ZONEA" &&
                              browser_cancel->level_switch_count == browser_info->level_switch_count &&
                              app.briefing_room_session().selected_index() == 0U &&
                              Access::ActiveMeshDrawList(app).size() == browser_cancel->level_mesh_count &&
                              Access::HostGpuSnapshot(app).textures.resident_slots ==
                                  gpu_browser_info.textures.resident_slots,
                        "W29 F1 cancels browser, restores active selection and info geometry, and releases its texture");
                    (void)browser_tap(SDL_SCANCODE_RIGHTBRACKET);
                    const auto browser_loaded = browser_tap(SDL_SCANCODE_F4);
                    const auto gpu_browser_loaded = Access::HostGpuSnapshot(app);
                    Check(browser_loaded && browser_info && !browser_loaded->level_browser_open &&
                              !browser_loaded->level_details_open &&
                              browser_loaded->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                              browser_loaded->active_level_code == "ZONEB" &&
                              browser_loaded->active_level_index == 1U &&
                              browser_loaded->level_switch_count == browser_info->level_switch_count + 1U &&
                              app.briefing_room_session().selected_index() == 1U &&
                              browser_loaded->hud_active &&
                              browser_loaded->hud_text.find("ZONEB") != std::string::npos &&
                              Access::ActiveMeshDrawList(app).size() == browser_loaded->level_mesh_count &&
                              gpu_browser_loaded.meshes.resident_slots == gpu_browser_info.meshes.resident_slots &&
                              gpu_browser_loaded.textures.resident_slots == gpu_browser_info.textures.resident_slots,
                        "W29 F4 loads browser selection ZONEB and returns to the info strip without GPU residency growth");
                    const auto browser_reopened = browser_tap(SDL_SCANCODE_RIGHTBRACKET);
                    Check(browser_reopened && browser_reopened->level_browser_open &&
                              app.briefing_room_session().selected_index() == 2U &&
                              browser_reopened->active_level_code == "ZONEB",
                        "W29 browser reopens relative to the newly active level");
                    const auto browser_clean = browser_tap(SDL_SCANCODE_F11);
                    Check(browser_clean && browser_loaded && !browser_clean->level_browser_open &&
                              !browser_clean->level_details_open &&
                              browser_clean->view_mode == omega::app::Sandbox3DViewMode::Scenery &&
                              browser_clean->active_level_code == "ZONEB" &&
                              browser_clean->level_switch_count == browser_loaded->level_switch_count &&
                              !browser_clean->hud_active && browser_clean->hud_text.empty() &&
                              Access::ActiveOverlayDrawList(app).empty() &&
                              Access::ActiveMeshDrawList(app).size() == browser_clean->level_mesh_count &&
                              Access::HostGpuSnapshot(app).textures.resident_slots ==
                                  gpu_browser_info.textures.resident_slots,
                        "W29 F11 dismisses the browser into clean scenery without deploying its selection or leaking a panel texture");
                    (void)browser_tap(SDL_SCANCODE_F11);
                    (void)browser_tap(SDL_SCANCODE_F11);
                    (void)browser_tap(SDL_SCANCODE_LEFTBRACKET);
                    const auto escape_cancel = browser_tap(SDL_SCANCODE_ESCAPE);
                    Check(escape_cancel && !escape_cancel->level_browser_open &&
                              escape_cancel->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                              escape_cancel->active_level_code == "ZONEB" &&
                              app.briefing_room_session().selected_index() == 1U &&
                              app.front_end_state().mode == omega::app::FrontEndMode::DiagnosticPlay,
                        "Escape backs out of the browser without leaving the mounted viewer");
                    (void)browser_tap(SDL_SCANCODE_LEFTBRACKET);
                    const auto confirmed = browser_tap(SDL_SCANCODE_RETURN);
                    Check(confirmed && !confirmed->level_browser_open &&
                              confirmed->active_level_code == "ZONEA" &&
                              confirmed->view_mode == omega::app::Sandbox3DViewMode::LevelInfo &&
                              app.briefing_room_session().selected_index() == 0U &&
                              app.front_end_state().mode == omega::app::FrontEndMode::DiagnosticPlay,
                        "Enter deploys the selected browser row and preserves the inspection strip");
                    (void)browser_tap(SDL_SCANCODE_F11);
                    (void)browser_tap(SDL_SCANCODE_F11);

                    Access::ReleaseDiagnosticScene(app);
                    const auto gpu_clean = Access::HostGpuSnapshot(app);
                    Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                              gpu_clean.textures.resident_slots + 2U ==
                                  gpu_initial.textures.resident_slots,
                        "W18-B briefing-deploy teardown releases 100% of GPU mesh and texture slots cleanly");
                }
            }
        }

        // N9: Cooked-package mode rejects DeploySelectedBriefingLevel fail-closed.
        {
            omega::asset::CookedAssetPackage cooked_pkg{};
            cooked_pkg.chunks.push_back(omega::asset::CookedAssetChunk{
                .key = "levels/w18_cooked_floor",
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
            auto cooked_scene = omega::runtime::LoadCookedSandboxSceneFromPackage(cooked_pkg);
            auto cooked_cfg = omega::runtime::ParseConfigText("");
            Check(cooked_scene.has_value() && cooked_cfg.has_value(),
                "W18-B cooked-package fixture loads for deploy fail-closed check");
            if (cooked_scene && cooked_cfg)
            {
                auto cooked_created = Access::CreateSandbox(std::move(*cooked_cfg), settings,
                    omega::runtime::ContentStartupState{}, false,
                    omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
                    false, std::nullopt, std::move(*cooked_scene));
                Check(cooked_created.has_value(),
                    "W18-B cooked-package sandbox boots cleanly");
                if (cooked_created)
                {
                    auto cooked_app = std::move(*cooked_created);
                    const auto cooked_deploy = cooked_app.DeploySelectedBriefingLevel();
                    Check(!cooked_deploy.has_value(),
                        "W18-B cooked-package mode rejects DeploySelectedBriefingLevel fail-closed");
                    Access::ReleaseDiagnosticScene(cooked_app);
                    Check(Access::HostMeshSnapshot(cooked_app).resident_slots == 0U,
                        "W18-B cooked-package sandbox tears down with 0 resident meshes");
                }
            }
        }
    }

    std::error_code rm_ec;
    std::filesystem::remove_all(work_dir, rm_ec);
}
void TestSandboxStartView()
{
    using Point = omega::asset::Float3IR;
    struct Batch
    {
        std::vector<Point> positions;
        std::vector<std::uint32_t> indices;
    };
    struct Camera
    {
        Point eye;
        Point target;
    };
    constexpr float kPi = 3.14159265358979323846F;
    constexpr float kYawStep = kPi / 4.0F;
    const Point player{0.0F, 0.0F, 0.0F};
    const auto camera_at_yaw = [](const float yaw)
    {
        return Camera{
            .eye = {-16.0F * std::sin(yaw), -16.0F * std::cos(yaw), 8.0F},
            .target = {0.0F, 0.0F, 1.0F},
        };
    };
    const auto wall_y = [](const float y, const float half_width,
                            const float low_z, const float high_z)
    {
        return Batch{
            .positions = {
                {-half_width, y, low_z}, {half_width, y, low_z},
                {half_width, y, high_z}, {-half_width, y, high_z},
            },
            .indices = {0U, 1U, 2U, 0U, 2U, 3U},
        };
    };
    const auto near_yaw = [](const float actual, const float expected)
    {
        return std::fabs(actual - expected) < 1e-5F;
    };

    std::vector<float> calls;
    const auto recorded_camera = [&](const float yaw)
    {
        calls.push_back(yaw);
        return camera_at_yaw(yaw);
    };
    const std::array<Batch, 0U> empty{};
    const float clear_yaw = omega::app::ChooseSandboxStartYaw(
        0.3F, player, 8.0F, empty, recorded_camera);
    Check(near_yaw(clear_yaw, 0.3F) && calls.size() == 1U,
        "start view preserves clear initial yaw with a single camera evaluation");

    calls.clear();
    const float walkable = omega::app::ChooseSandboxStartYaw(
        0.0F, player, 8.0F, empty, recorded_camera,
        [](const float yaw) { return yaw < 0.0F; });
    Check(near_yaw(walkable, -kYawStep) && calls.size() == 1U &&
              near_yaw(calls.front(), -kYawStep),
        "blocked forward walks are rejected before scanning visible geometry");
    calls.clear();
    const float no_route = omega::app::ChooseSandboxStartYaw(
        0.3F, player, 8.0F, empty, recorded_camera, [](float) { return false; });
    Check(near_yaw(no_route, 0.3F) && calls.empty(),
        "no supported route preserves the starting heading");

    const std::array blocked{wall_y(-8.0F, 2.0F, -1.0F, 10.0F)};
    calls.clear();
    const float diagonal = omega::app::ChooseSandboxStartYaw(
        0.0F, player, 8.0F, blocked, recorded_camera);
    Check(near_yaw(diagonal, kYawStep) && calls.size() == 2U &&
              near_yaw(calls[0U], 0.0F) && near_yaw(calls[1U], kYawStep),
        "wall blocking both initial sightlines selects the first clear +45 degree view");

    // At y=-8 the player ray has z=4, while the target ray has z=4.5.
    // Either clear ray is enough to retain the initial authored heading.
    for (const float center_z : {4.0F, 4.5F})
    {
        const std::array partial{
            wall_y(-8.0F, 2.0F, center_z - 0.1F, center_z + 0.1F)};
        calls.clear();
        const float retained = omega::app::ChooseSandboxStartYaw(
            0.0F, player, 8.0F, partial, recorded_camera);
        Check(near_yaw(retained, 0.0F) && calls.size() == 1U,
            "one unobstructed initial sightline preserves the initial start yaw");
    }

    calls.clear();
    const auto first_clipped_camera = [&](const float yaw)
    {
        calls.push_back(yaw);
        if (near_yaw(yaw, kYawStep))
            return Camera{.eye = {0.0F, -2.0F, 1.0F}, .target = {0.0F, 0.0F, 1.0F}};
        return camera_at_yaw(yaw);
    };
    const float second = omega::app::ChooseSandboxStartYaw(
        0.0F, player, 8.0F, blocked, first_clipped_camera);
    Check(near_yaw(second, -kYawStep) && calls.size() == 3U &&
              near_yaw(calls[1U], kYawStep) && near_yaw(calls[2U], -kYawStep),
        "start view skips a clipped +45 candidate and considers -45 next");

    calls.clear();
    const auto clipped_alternatives = [&](const float yaw)
    {
        calls.push_back(yaw);
        return near_yaw(yaw, 0.0F) ? camera_at_yaw(yaw) :
            Camera{.eye = {0.0F, -2.0F, 1.0F}, .target = {0.0F, 0.0F, 1.0F}};
    };
    const float clipped_fallback = omega::app::ChooseSandboxStartYaw(
        0.0F, player, 8.0F, blocked, clipped_alternatives);
    Check(near_yaw(clipped_fallback, 0.0F) && calls.size() == 8U,
        "all clear but too-near alternate views preserve the initial yaw within eight calls");

    Batch left_wall{
        .positions = {{-8.0F, -20.0F, -1.0F}, {-8.0F, 20.0F, -1.0F},
            {-8.0F, 20.0F, 10.0F}, {-8.0F, -20.0F, 10.0F}},
        .indices = {0U, 1U, 2U, 0U, 2U, 3U},
    };
    Batch right_wall = left_wall;
    for (auto& point : right_wall.positions)
        point.x = 8.0F;
    const std::array enclosed{
        wall_y(-8.0F, 20.0F, -1.0F, 10.0F),
        wall_y(8.0F, 20.0F, -1.0F, 10.0F), left_wall, right_wall};
    calls.clear();
    const float enclosed_fallback = omega::app::ChooseSandboxStartYaw(
        0.0F, player, 8.0F, enclosed, recorded_camera);
    const std::array expected_offsets{
        0.0F, kYawStep, -kYawStep, 2.0F * kYawStep,
        -2.0F * kYawStep, 3.0F * kYawStep, -3.0F * kYawStep, kPi};
    bool ordered = calls.size() == expected_offsets.size();
    for (std::size_t i = 0U; ordered && i < expected_offsets.size(); ++i)
        ordered = near_yaw(calls[i], expected_offsets[i]);
    Check(near_yaw(enclosed_fallback, 0.0F) && ordered,
        "fully enclosed start preserves initial yaw after seven candidates in bounded order");

    // Constant-speed fixtures isolate the walk checks from broad-phase geometry.
    const omega::gameplay::CharacterState origin{.grounded = true};
    const omega::asset::Float3IR ahead{0.0F, 1.0F, 0.0F};
    const auto travel = [&](const int blocked, const int gap, const int limit,
                            const bool sideways, const bool replacement = false) {
        int calls_made = 0;
        const bool valid = omega::app::HasSupportedStartWalk(origin, ahead, 1.0F,
            [&](auto& state) {
                ++calls_made;
                if (calls_made > limit)
                    return false;
                if (calls_made <= blocked)
                    (sideways ? state.position.x : state.position.y) += 1.0F;
                state.grounded = calls_made != gap;
                return true;
            }, replacement);
        return std::pair{valid, calls_made};
    };
    Check(travel(120, 0, 120, false) == std::pair{true, 120} &&
              origin.position == omega::asset::Float3IR{} && origin.grounded,
        "full forward trial advances exactly two seconds without changing its input state");
    Check(travel(24, 0, 120, false) == std::pair{false, 30} &&
              travel(120, 0, 120, true) == std::pair{false, 15},
        "a wall after the first sample and pure lateral sliding do not count as forward travel");
    Check(travel(120, 56, 120, false) == std::pair{false, 56} &&
              travel(120, 0, 37, false) == std::pair{false, 38},
        "intermediate loss of ground and depleted collision budget both stop a trial immediately");
    Check(travel(110, 0, 120, false).first && !travel(110, 0, 120, false, true).first,
        "a late collision disqualifies a replacement even when cumulative distance is adequate");

    // Supported-walk selection uses a finer 15-degree search after settling.
    constexpr float walk_step = kPi / 12.0F;
    std::size_t walk_checks = 0U;
    std::size_t arm_checks = 0U;
    const auto clear_arm = [&](float)
    {
        ++arm_checks;
        return 8.0F;
    };
    const float settled = 7.0F; // Preserve the exact input, even outside [-pi, pi].
    const float preserved = omega::app::ChooseSupportedWalkYaw(
        settled, 8.0F, 2.0F,
        [&](float yaw) { ++walk_checks; return yaw == settled; }, clear_arm);
    Check(preserved == settled && walk_checks == 1U && arm_checks == 0U,
        "supported settled walk preserves exact yaw without checking camera arm");

    const auto alternate_walk = [&](float yaw) { return !near_yaw(yaw, 0.0F); };
    const float preferred = omega::app::ChooseSupportedWalkYaw(
        0.0F, 8.0F, 2.0F, alternate_walk,
        [&](float yaw) { return near_yaw(yaw, walk_step) ? 2.0F : 8.0F; });
    Check(near_yaw(preferred, -walk_step),
        "preferred arm outranks earlier minimum-arm fallback at the nearest angle");
    const float tied = omega::app::ChooseSupportedWalkYaw(
        0.0F, 8.0F, 2.0F, alternate_walk, [](float) { return 8.0F; });
    Check(near_yaw(tied, walk_step),
        "equal preferred-arm walks choose positive 15 degrees first");
    const float farther = omega::app::ChooseSupportedWalkYaw(
        0.0F, 8.0F, 2.0F, alternate_walk,
        [&](float yaw) { return near_yaw(yaw, 2.0F * walk_step) ? 8.0F : 2.0F; });
    Check(near_yaw(farther, 2.0F * walk_step),
        "later preferred-arm walk outranks all nearer minimum-arm walks");
    const float fallback = omega::app::ChooseSupportedWalkYaw(
        0.0F, 8.0F, 2.0F, alternate_walk,
        [&](float yaw) { return near_yaw(yaw, walk_step) ? 1.99F : 2.0F; });
    Check(near_yaw(fallback, -walk_step),
        "minimum-arm boundary selects earliest passing walk when no preferred arm exists");

    const float wrapped = omega::app::ChooseSupportedWalkYaw(
        kPi - walk_step / 2.0F, 8.0F, 2.0F,
        [&](float yaw) { return near_yaw(yaw, -kPi + walk_step / 2.0F); },
        [](float) { return 8.0F; });
    Check(near_yaw(wrapped, -kPi + walk_step / 2.0F),
        "supported-walk candidate wraps across positive pi in radians");

    const float gap = -6.5F * walk_step;
    const float narrow = omega::app::ChooseSupportedWalkYaw(
        0.0F, 8.0F, 2.0F, [&](float yaw) { return near_yaw(yaw, gap); },
        [](float) { return 8.0F; });
    Check(near_yaw(narrow, gap), "a narrow supported path between coarse headings is usable");
    const float retained = omega::app::ChooseSupportedWalkYaw(
        0.0F, 8.0F, 2.0F,
        [&](float yaw) { return near_yaw(yaw, walk_step) || near_yaw(yaw, gap); },
        [&](float yaw) { return near_yaw(yaw, gap) ? 8.0F : 2.0F; });
    Check(near_yaw(retained, walk_step),
        "a usable coarse fallback takes precedence over refining the search");
    const float fine_arm = omega::app::ChooseSupportedWalkYaw(
        0.0F, 8.0F, 2.0F,
        [&](float yaw) { return near_yaw(std::abs(yaw), walk_step * 0.5F); },
        [](float yaw) { return yaw < 0.0F ? 8.0F : 2.0F; });
    Check(near_yaw(fine_arm, -walk_step * 0.5F),
        "the refined search still prefers a clear longer camera arm");

    calls.clear();
    arm_checks = 0U;
    const float blocked_walk = omega::app::ChooseSupportedWalkYaw(
        0.0F, 8.0F, 2.0F,
        [&](float yaw) { calls.push_back(yaw); return false; }, clear_arm);
    bool complete_candidates = calls.size() == 48U;
    for (int step = -23; step <= 24; ++step)
    {
        std::size_t matches = 0U;
        for (std::size_t i = 0; i < calls.size(); ++i)
            if ((i < 24U) == (step % 2 == 0) &&
                (near_yaw(calls[i], static_cast<float>(step) * walk_step * 0.5F) ||
                    (step == 24 && near_yaw(calls[i], -kPi))))
                ++matches;
        complete_candidates = complete_candidates && matches == 1U;
    }
    Check(blocked_walk == 0.0F && complete_candidates && arm_checks == 47U,
        "blocked search covers 24 unique headings then their 24 midpoints with one half-turn");

    for (const float unusable_arm : {0.0F, -1.0F,
             std::numeric_limits<float>::quiet_NaN(),
             std::numeric_limits<float>::infinity()})
    {
        walk_checks = 0U;
        arm_checks = 0U;
        const float rejected = omega::app::ChooseSupportedWalkYaw(
            0.0F, 8.0F, 2.0F,
            [&](float yaw) { ++walk_checks; return alternate_walk(yaw); },
            [&](float) { ++arm_checks; return unusable_arm; });
        Check(rejected == 0.0F && walk_checks == 1U && arm_checks == 47U,
            "unusable alternate cameras skip expensive trial walks and preserve the settled yaw");
    }

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (const auto limits : {std::array{0.0F, 2.0F}, std::array{8.0F, 0.0F},
             std::array{-1.0F, 2.0F}, std::array{8.0F, -1.0F},
             std::array{2.0F, 8.0F}, std::array{nan, 2.0F},
             std::array{8.0F, nan}, std::array{inf, 2.0F}, std::array{8.0F, inf}})
    {
        const float invalid = omega::app::ChooseSupportedWalkYaw(
            settled, limits[0U], limits[1U], [](float) { return false; },
            [](float) { return 8.0F; });
        Check(invalid == settled, "invalid supported-walk arm thresholds preserve settled yaw");
    }
}

void TestSandboxActorFacing(const omega::runtime::RuntimeSettings& settings)
{
    auto config = omega::runtime::ParseConfigText("");
    Check(config.has_value(), "actor facing synthetic configuration parses");
    if (!config)
        return;
    auto created = Access::CreateSandbox(std::move(*config), settings,
        omega::runtime::ContentStartupState{}, false);
    Check(created.has_value(), "actor facing synthetic sandbox initializes");
    if (!created)
        return;
    auto app = std::move(*created);
    Access::SetFrontEndMode(app, omega::app::FrontEndMode::DiagnosticPlay);
    Access::NeutralizeAllSandboxNpcs(app);

    const auto check_facing = [&]()
    {
        const auto snapshot = app.sandbox_3d_snapshot();
        const auto matrices = Access::SandboxActorFacingMatrices(app);
        Check(snapshot.has_value() && matrices.has_value(),
            "actor facing obtains actual player draw and active camera matrices");
        if (!snapshot || !matrices)
            return;
        // The diagnostic rig's aim and crouch poses extend along local -Y.
        // Compare that direction in the submitted draw with player forward in
        // world space after both pass through the same active camera. Using
        // direction vectors (w=0) excludes actor translation from the assertion.
        const auto& actor = matrices->first.row_major;
        const auto& world = matrices->second.row_major;
        const float forward_x = std::sin(snapshot->player_yaw);
        const float forward_y = std::cos(snapshot->player_yaw);
        double dot = 0.0;
        double actor_length_squared = 0.0;
        double forward_length_squared = 0.0;
        for (std::size_t row = 0U; row < 4U; ++row)
        {
            const double actual = -actor[row * 4U + 1U];
            const double expected = world[row * 4U] * forward_x +
                world[row * 4U + 1U] * forward_y;
            dot += actual * expected;
            actor_length_squared += actual * actual;
            forward_length_squared += expected * expected;
        }
        Check(actor_length_squared > 1e-10 && forward_length_squared > 1e-10 &&
                  dot > 0.99999 * std::sqrt(
                      actor_length_squared * forward_length_squared),
            "rendered diagnostic actor -Y front faces the player's world forward");
    };

    check_facing(); // Initial presentation must obey the same convention as updates.
    for (const float yaw_delta : {0.65F, -1.8F, 0.9F})
    {
        const auto step = app.StepSandbox3D({.yaw_delta = yaw_delta}, 1.0F / 60.0F);
        Check(step.has_value(), "actor facing yaw update succeeds");
        if (!step)
            break;
        check_facing();
    }
    Access::ReleaseDiagnosticScene(app);
}

void TestSandboxGamepadAxes(const omega::runtime::RuntimeSettings& base_settings)
{
    VirtualPadFixture pad;
    Check(pad.profile_ready && pad.initialized && pad.id != 0U,
        "application virtual gamepad and private controls directory initialize");
    if (!pad.profile_ready || !pad.initialized || pad.id == 0U)
        return;
    auto cfg = omega::runtime::ParseConfigText("input.gamepad_enabled=true\n");
    Check(cfg.has_value(), "application controller opt-in configuration parses");
    if (!cfg)
        return;
    auto settings = base_settings;
    settings.gamepad_enabled = true;
    const auto profile_path = pad.profile_dir / "bindings.cfg";
    auto created = Access::CreateSandbox(std::move(*cfg), settings, {}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::nullopt, std::nullopt, nullptr,
        std::nullopt, std::nullopt, profile_path);
    Check(created.has_value(), "controller-enabled synthetic sandbox starts");
    if (!created)
        return;
    auto& app = *created;
    Check(SDL_GetGamepadFromID(pad.id) != nullptr, "application owns the isolated primary pad");
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "controller fixture enters diagnostic play");
    const auto frame = [&]() {
        Access::SetNextRunElapsedOverride(app, std::chrono::milliseconds(17));
        Check(app.Run(1).has_value(), "controller application event frame runs");
        return app.sandbox_3d_snapshot();
    };
    const auto axis = [&](const SDL_GamepadAxis control, const Sint16 value,
                          const SDL_JoystickID device) {
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        event.gaxis.which = device;
        event.gaxis.axis = static_cast<Uint8>(control);
        event.gaxis.value = value;
        Check(SDL_PushEvent(&event), "controller axis event enqueues");
    };
    const auto tap = [&](const SDL_Scancode key) {
        Check(PushKey(key, true), "controller fixture keyboard press enqueues");
        (void)frame();
        Check(PushKey(key, false), "controller fixture keyboard release enqueues");
        (void)frame();
    };
    const auto initial = app.sandbox_3d_snapshot();
    axis(SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(-3000), pad.id);
    const auto dead = frame();
    Check(initial && dead && initial->player_state.position == dead->player_state.position,
        "left stick dead zone prevents application movement");
    axis(SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(-32767), pad.id + 1U);
    const auto wrong = frame();
    Check(dead && wrong && dead->player_state.position == wrong->player_state.position,
        "a nonprimary axis cannot move the application player");
    axis(SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(-19660), pad.id);
    const auto partial = frame();
    axis(SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(-32767), pad.id);
    const auto full = frame();
    Check(wrong && partial && full &&
              partial->player_state.position.y > wrong->player_state.position.y &&
              full->player_state.position.y - partial->player_state.position.y >
                  (partial->player_state.position.y - wrong->player_state.position.y) * 1.5F,
        "partial stick travel moves more slowly than full travel in native gameplay");
    axis(SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(0), pad.id);
    axis(SDL_GAMEPAD_AXIS_LEFTX, static_cast<Sint16>(32767), pad.id);
    const auto right = frame();
    Check(full && right && right->player_state.position.x < full->player_state.position.x,
        "stick-right moves toward screen-right in the follow camera");
    axis(SDL_GAMEPAD_AXIS_LEFTX, static_cast<Sint16>(0), pad.id);
    Check(PushKey(SDL_SCANCODE_D, true), "keyboard screen-right press queues");
    const auto keyboard_right = frame();
    Check(PushKey(SDL_SCANCODE_D, false), "keyboard screen-right release queues");
    Check(right && keyboard_right &&
              keyboard_right->player_state.position.x < right->player_state.position.x,
        "keyboard and controller agree on screen-right in follow mode");
    axis(SDL_GAMEPAD_AXIS_RIGHTX, static_cast<Sint16>(32767), pad.id);
    const auto turn = frame();
    Check(right && turn && turn->player_yaw < right->player_yaw,
        "right stick turns the follow camera toward screen-right");
    axis(SDL_GAMEPAD_AXIS_RIGHTX, static_cast<Sint16>(0), pad.id);
    axis(SDL_GAMEPAD_AXIS_RIGHTY, static_cast<Sint16>(-32767), pad.id);
    const auto pitch = frame();
    Check(turn && pitch && pitch->follow_pitch_offset > turn->follow_pitch_offset,
        "right stick up raises the follow view");
    axis(SDL_GAMEPAD_AXIS_RIGHTY, static_cast<Sint16>(0), pad.id);
    tap(SDL_SCANCODE_TAB);
    const auto free_before = app.sandbox_3d_snapshot();
    axis(SDL_GAMEPAD_AXIS_RIGHTX, static_cast<Sint16>(32767), pad.id);
    const auto free_after = frame();
    Check(free_before && free_after &&
              free_after->free_fly_pose.yaw > free_before->free_fly_pose.yaw,
        "right stick screen direction is consistent after switching to free camera");
    axis(SDL_GAMEPAD_AXIS_RIGHTX, static_cast<Sint16>(0), pad.id);
    tap(SDL_SCANCODE_TAB);
    axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, static_cast<Sint16>(20000), pad.id);
    const auto aimed = frame();
    Check(aimed && aimed->player_aiming, "left trigger reaches native aiming");
    axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, static_cast<Sint16>(15000), pad.id);
    const auto held = frame();
    Check(held && held->player_aiming, "left trigger hysteresis holds aim above release threshold");
    axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, static_cast<Sint16>(10000), pad.id);
    const auto released = frame();
    Check(released && !released->player_aiming, "left trigger below release threshold ends aim");
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, static_cast<Sint16>(20000), pad.id);
    const auto fired = frame();
    Check(released && fired && fired->player_shots_fired == released->player_shots_fired + 1U,
        "right trigger reaches the native firing action");
    axis(SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(-32767), pad.id);
    tap(SDL_SCANCODE_F2);
    const auto paused = app.sandbox_3d_snapshot();
    axis(SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(-32767), pad.id);
    axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, static_cast<Sint16>(32767), pad.id);
    const auto blocked = frame();
    Check(paused && blocked && paused->player_state == blocked->player_state &&
              paused->player_shots_fired == blocked->player_shots_fired &&
              Access::ActiveMeshDrawList(app).empty(),
        "F2 suppresses controller movement and fire while editing");
    tap(SDL_SCANCODE_ESCAPE);
    const auto resumed = app.sandbox_3d_snapshot();
    const auto idle = frame();
    Check(resumed && idle && resumed->player_state.position == idle->player_state.position &&
              resumed->player_shots_fired == idle->player_shots_fired,
        "closing F2 does not replay controller axes or a held trigger");

    const auto original_profile = app.active_input_binding_profile();
    const auto jump_index = static_cast<std::size_t>(omega::runtime::LogicalInputAction::Jump);
    const auto pad_button = [&](const bool down) {
        SDL_Event event{};
        event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
        event.gbutton.which = pad.id;
        event.gbutton.button = static_cast<Uint8>(SDL_GAMEPAD_BUTTON_WEST);
        event.gbutton.down = down;
        Check(SDL_PushEvent(&event), "secondary Jump controller button enqueues");
    };
    tap(SDL_SCANCODE_F2);
    tap(SDL_SCANCODE_TAB); // Edit the secondary slot without leaving the paused view.
    for (int i = 0; i < 7; ++i)
        tap(SDL_SCANCODE_DOWN);
    tap(SDL_SCANCODE_RETURN);
    pad_button(true);
    (void)frame();
    pad_button(false);
    (void)frame();
    Check(app.active_input_binding_profile() == original_profile,
        "capturing a controller secondary edits only the unsaved draft");
    tap(SDL_SCANCODE_F8);
    const auto saved_profile = app.active_input_binding_profile();
    const auto loaded_profile = omega::runtime::LoadInputBindingProfileFromFile(profile_path);
    Check(loaded_profile && *loaded_profile == saved_profile &&
              saved_profile.actions[jump_index].primary == original_profile.actions[jump_index].primary &&
              saved_profile.actions[jump_index].secondary ==
                  omega::runtime::NeutralControlBinding::Gamepad(omega::runtime::NeutralGamepadButton::West),
        "F2 secondary capture saves controller Jump while retaining its keyboard primary");
    tap(SDL_SCANCODE_ESCAPE);
    const auto before_jump = app.sandbox_3d_snapshot();
    Check(before_jump && before_jump->player_state.grounded && idle &&
              before_jump->camera_mode == idle->camera_mode &&
              before_jump->player_state.position == idle->player_state.position &&
              !Access::ActiveMeshDrawList(app).empty(),
        "Tab in the editor cannot switch cameras and captured Jump cannot leak into gameplay");
    pad_button(true);
    const auto jumped = frame();
    pad_button(false);
    (void)frame();
    Check(before_jump && jumped && !jumped->player_state.grounded &&
              jumped->player_state.velocity.z > 0.0F &&
              jumped->audio_jump_cues_triggered == before_jump->audio_jump_cues_triggered + 1U &&
              jumped->camera_mode == before_jump->camera_mode,
        "a fresh controller secondary press reaches gameplay Jump after saving and release");
    Access::ReleaseDiagnosticScene(app);
}
void TestLevelAudioPreview()
{
    using Action = omega::app::LevelAudioAction;
    using Status = omega::app::LevelAudioStatus;
    using omega::app::LevelAudioHit;
    Check(LevelAudioHit(38.0, 307.0) == Action::Previous &&
              LevelAudioHit(91.999, 340.999) == Action::Previous &&
              LevelAudioHit(92.0, 322.0) == Action::None &&
              LevelAudioHit(98.0, 322.0) == Action::Play &&
              LevelAudioHit(236.0, 322.0) == Action::None &&
              LevelAudioHit(245.0, 322.0) == Action::Next &&
              LevelAudioHit(295.5, 341.0) == Action::None &&
              LevelAudioHit(std::numeric_limits<double>::quiet_NaN(), 320.0) == Action::None,
        "audio pointer preserves fractional coordinates, margins and gaps");
    auto stream = omega::runtime::AudioMixStream::Create(
        {.output_sample_rate_hz = 48000U, .max_clips = 2U, .max_voices = 2U, .max_total_samples = 128U});
    Check(stream.has_value(), "preview stream initializes");
    if (!stream)
        return;
    auto& output = **stream;
    using Load = omega::app::LevelAudioPreview::LoadResult;
    constexpr std::size_t kPositive = 0U, kNegative = 1U, kLong = 2U, kBad = 3U, kBig = 4U;
    std::vector<std::size_t> loads;
    // Stand-in for the app loader. A real one excludes the callback; this stream has none.
    const auto load = [&](const std::size_t ordinal, const omega::runtime::AudioClipHandle prior) -> Load {
        loads.push_back(ordinal);
        if (ordinal == kLong)
            return std::unexpected(Status::TooLong);
        if (ordinal == kBad)
            return std::unexpected(Status::BadClip);
        if (!prior.IsNull() && output.HasClip(prior))
            (void)output.UnloadClip(prior);
        const std::size_t samples = ordinal == kBig ? 200U : 64U;
        const std::int16_t level = ordinal == kNegative ? -12000 : 12000;
        const auto handle = output.LoadClip({48000U, std::vector<std::int16_t>(samples, level), {}});
        if (!handle)
            return std::unexpected(Status::NoRoom);
        return *handle;
    };
    omega::app::LevelAudioPreview audio;
    Check(!audio.Handle(Action::Play, &output, load) && audio.count == 0U && loads.empty() &&
              output.Stats().queued_commands == 0U, "an empty list is silent and decodes nothing");
    audio.SetCount(5U);
    Check(audio.count == 5U && loads.empty() && output.LoadedClipCount() == 0U,
        "listing clips decodes none of them");
    Check(!audio.Handle(Action::Previous, &output, load) && audio.selected == 4U && audio.dirty &&
              !audio.Handle(Action::Play, nullptr, load) && audio.status == Status::Unavailable &&
              loads.empty(),
        "reverse wrap and an unavailable device neither decode, play nor lose the selection");
    Check(!audio.Handle(Action::Next, &output, load) && audio.selected == 0U && loads.empty(),
        "forward wrap selects the first clip without decoding it");

    Check(audio.Handle(Action::Play, &output, load) && audio.status == Status::Queued &&
              loads == std::vector<std::size_t>{kPositive} && output.LoadedClipCount() == 1U &&
              output.Stats().queued_commands == 1U,
        "play decodes only the selected clip");
    Check(!audio.Handle(Action::Play, &output, load) && audio.status == Status::Busy &&
              loads.size() == 1U && output.Stats().queued_commands == 1U,
        "a second request cannot stack pending clips or decode while busy");
    std::array<std::int16_t, 16U> head{};
    std::array<std::int16_t, 160U> tail{};
    Check(output.ProcessAndMixStereoPcm16(head) == 8U && head[0] > 0 &&
              !audio.Handle(Action::Play, &output, load) && audio.status == Status::Busy &&
              loads.size() == 1U,
        "the selected clip is heard and a live voice is not interrupted");
    (void)output.ProcessAndMixStereoPcm16(tail);
    Check(audio.Handle(Action::Play, &output, load) && loads.size() == 1U &&
              output.LoadedClipCount() == 1U,
        "replaying the same selection reuses its decoded clip");
    (void)output.ProcessAndMixStereoPcm16(tail);
    (void)output.ProcessAndMixStereoPcm16(tail);

    Check(!audio.Handle(Action::Next, &output, load) && audio.selected == 1U &&
              audio.Handle(Action::Play, &output, load) &&
              loads == std::vector<std::size_t>{kPositive, kNegative} &&
              output.LoadedClipCount() == 1U &&
              output.ProcessAndMixStereoPcm16(tail) == 80U && tail[0] < 0,
        "a new selection replaces the scratch clip and plays the right payload");
    (void)output.ProcessAndMixStereoPcm16(tail);

    Check(!audio.Handle(Action::Next, &output, load) && audio.selected == 2U &&
              !audio.Handle(Action::Play, &output, load) && audio.status == Status::TooLong &&
              output.Stats().queued_commands == 0U && output.LoadedClipCount() == 1U,
        "an over-long clip is refused without losing the scratch clip");
    Check(!audio.Handle(Action::Next, &output, load) && audio.status == Status::Ready &&
              !audio.Handle(Action::Play, &output, load) && audio.status == Status::BadClip &&
              output.Stats().queued_commands == 0U,
        "a malformed clip reports a decode failure and navigation clears it");
    Check(!audio.Handle(Action::Next, &output, load) && audio.selected == 4U &&
              !audio.Handle(Action::Play, &output, load) && audio.status == Status::NoRoom &&
              output.Stats().queued_commands == 0U,
        "a clip over the sample budget reports no room");
    const auto before_return = loads.size();
    Check(!audio.Handle(Action::Previous, &output, load) && !audio.Handle(Action::Previous, &output, load) &&
              !audio.Handle(Action::Previous, &output, load) && audio.selected == 1U &&
              output.LoadedClipCount() == 0U,
        "a failed swap that released the scratch clip leaves nothing resident");
    Check(audio.Handle(Action::Play, &output, load) && loads.size() == before_return + 1U &&
              output.LoadedClipCount() == 1U && output.ProcessAndMixStereoPcm16(tail) == 80U &&
              tail[0] < 0,
        "a lost scratch clip is decoded again on the next play");

    audio.ResetSelection();
    Check(audio.selected == 0U && !audio.dirty && audio.status == Status::Ready && audio.count == 5U,
        "closing resets the selection and keeps the list");
    audio.SetCount(10'000U);
    Check(audio.count == audio.kCapacity && audio.selected == 0U && audio.scratch.IsNull() &&
              audio.scratch_ordinal == audio.kNone,
        "a new list is bounded and forgets the old scratch clip");
}

void TestWave40SandboxCoopWeaponSlotSync(const omega::runtime::RuntimeSettings& settings)
{
    auto cfg = omega::runtime::ParseConfigText("");
    Check(cfg.has_value(), "Wave 40 sandbox config parses");
    if (!cfg)
        return;

    auto created = Access::CreateSandbox(std::move(*cfg), settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        false, std::nullopt, std::nullopt, std::nullopt, nullptr,
        std::uint16_t{0U}, std::nullopt, std::nullopt, std::string{"AlphaHost"});
    Check(created.has_value(), "Wave 40 sandbox co-op host app creates cleanly");
    if (!created)
        return;

    auto host_app = std::move(*created);
    Access::SetFrontEndMode(host_app, omega::app::FrontEndMode::DiagnosticPlay);
    const auto snap0 = host_app.sandbox_3d_snapshot();
    Check(snap0.has_value() && snap0->mp_bound_port != 0U,
        "Wave 40 sandbox co-op host binds ephemeral UDP port");
    if (!snap0 || snap0->mp_bound_port == 0U)
        return;

    omega::runtime::RenderMeshHandle wpn0{};
    omega::runtime::RenderMeshHandle wpn1{};
    Check(Access::InstallSyntheticSandboxPeerWeaponsForTest(host_app, wpn0, wpn1) &&
              wpn0.valid() && wpn1.valid() && wpn0 != wpn1,
        "Wave 40 installs synthetic sandbox ISO actor + 2 weapon meshes cleanly");

    omega::multiplayer_net::MpSessionRunner client;
    const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
        .host_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(snap0->mp_bound_port),
        .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
        .player_name = "BravoPeer",
        .client_nonce = 4099U,
        .auto_ready = true,
        .interpolation_delay_ms = 0U,
    };
    Check(client.StartClient(client_cfg, 0U).has_value() && client.IsRunning(),
        "Wave 40 sandbox loopback client starts cleanly");

    constexpr float kDt = 1.0F / 60.0F;
    constexpr float kClientX = 4.0F;
    constexpr float kClientY = 10.0F;
    constexpr float kClientZ = 2.0F;
    std::uint32_t client_tick = 0U;

    const auto pump_sandbox_slot = [&](const std::uint8_t peer_slot_code,
                                       const std::uint8_t expected_local_slot_code) {
        const std::uint8_t flags = static_cast<std::uint8_t>(
            omega::multiplayer::kSandboxPoseFlagMoving |
            omega::multiplayer::PackSandboxPoseWeaponSlotFlag(peer_slot_code));
        for (int step = 0; step < 30; ++step)
        {
            const omega::multiplayer::SandboxActorPoseFrame client_pose{
                .peer_slot = 1U,
                .tick = ++client_tick,
                .pos = {kClientX, kClientY, kClientZ},
                .yaw_radians = 0.0F,
                .anim_phase = static_cast<float>(step) * kDt,
                .hp = 100.0F,
                .flags = flags,
                .objective_mask = 0U,
            };
            static_cast<void>(client.Step(static_cast<double>(kDt), client_pose));
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            static_cast<void>(host_app.StepSandbox3D({.move_forward = 0.05F}, kDt));
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            const auto inbound_flags = Access::SandboxRemotePeerFlags(host_app, 0U);
            const auto outbound_peers = client.RemotePeerSnapshots();
            if (step >= 4 && inbound_flags.has_value() &&
                omega::multiplayer::UnpackSandboxPoseWeaponSlot(*inbound_flags) ==
                    peer_slot_code &&
                !outbound_peers.empty() && outbound_peers[0U].has_pose &&
                omega::multiplayer::UnpackSandboxPoseWeaponSlot(
                    outbound_peers[0U].interpolated_pose.flags) == expected_local_slot_code)
            {
                break;
            }
        }
        static_cast<void>(host_app.StepSandbox3D({}, kDt));
    };

    const auto find_sandbox_peer_weapon =
        [&]() -> std::optional<omega::runtime::RenderMeshDrawCommand> {
        for (const auto& c : Access::ActiveMeshDrawList(host_app).commands())
        {
            const bool is_peer_tint =
                (c.color.red == 196U && c.color.green == 244U && c.color.blue == 255U) ||
                (c.color.red == 156U && c.color.green == 224U && c.color.blue == 242U);
            if (is_peer_tint && (c.mesh == wpn0 || c.mesh == wpn1) &&
                std::fabs(c.world_origin.x - kClientX) < 2.0F &&
                std::fabs(c.world_origin.y - kClientY) < 2.0F)
            {
                return c;
            }
        }
        return std::nullopt;
    };

    pump_sandbox_slot(omega::multiplayer::kSandboxPoseWeaponSlotPrimary,
        omega::multiplayer::kSandboxPoseWeaponSlotPrimary);
    const auto draw_p = find_sandbox_peer_weapon();
    Check(draw_p.has_value() && draw_p->mesh == wpn0,
        "Wave 40 sandbox inbound Primary peer pose binds Primary weapon mesh");

    Check(Access::SetSandboxActiveLoadoutSlotForTest(host_app, omega::gameplay::LoadoutSlot::Sidearm),
        "Wave 40 sandbox host selects Sidearm loadout");
    pump_sandbox_slot(omega::multiplayer::kSandboxPoseWeaponSlotSidearm,
        omega::multiplayer::kSandboxPoseWeaponSlotSidearm);
    const auto draw_s = find_sandbox_peer_weapon();
    const auto client_peers_s = client.RemotePeerSnapshots();
    Check(!client_peers_s.empty() && client_peers_s[0U].has_pose &&
              omega::multiplayer::UnpackSandboxPoseWeaponSlot(
                  client_peers_s[0U].interpolated_pose.flags) ==
                  omega::multiplayer::kSandboxPoseWeaponSlotSidearm,
        "Wave 40 sandbox outbound OOPOSE01 flags replicate local Sidearm slot");
    Check(draw_s.has_value() && draw_s->mesh == wpn1,
        "Wave 40 sandbox inbound Sidearm peer pose binds Sidearm weapon mesh");

    Check(Access::SetSandboxActiveLoadoutSlotForTest(host_app, omega::gameplay::LoadoutSlot::Gadget),
        "Wave 40 sandbox host selects Gadget loadout");
    pump_sandbox_slot(omega::multiplayer::kSandboxPoseWeaponSlotGadget,
        omega::multiplayer::kSandboxPoseWeaponSlotGadget);
    const auto draw_g = find_sandbox_peer_weapon();
    const auto client_peers_g = client.RemotePeerSnapshots();
    Check(!client_peers_g.empty() && client_peers_g[0U].has_pose &&
              omega::multiplayer::UnpackSandboxPoseWeaponSlot(
                  client_peers_g[0U].interpolated_pose.flags) ==
                  omega::multiplayer::kSandboxPoseWeaponSlotGadget,
        "Wave 40 sandbox outbound OOPOSE01 flags replicate local Gadget slot");
    Check(draw_g.has_value() && draw_p.has_value() && draw_s.has_value() &&
              draw_g->object_to_clip != draw_p->object_to_clip &&
              draw_g->object_to_clip != draw_s->object_to_clip,
        "Wave 40 sandbox inbound Gadget peer pose applies compact Gadget transform");

    Access::ReleaseDiagnosticScene(host_app);
    Check(Access::HostMeshSnapshot(host_app).resident_slots == 0U,
        "Wave 40 sandbox co-op weapon slot sync tears down with 0 GPU mesh leaks");
}

void TestWave56SandboxSpatialSndOcclusionAndMovieSubtitlesParity(
    const omega::runtime::RuntimeSettings& settings)
{
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-w56-sandbox-snd-sub-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(work_dir, dir_ec);
    Check(!dir_ec, "Wave 56 sandbox temp directory creates cleanly");
    if (dir_ec)
        return;

    auto build_pop_with_snd = [&](const float floor_z, const bool include_snd)
        -> std::vector<std::byte> {
        std::vector<std::byte> bytes;
        AppendIsoU32(bytes, 70U);
        AppendIsoText(bytes, "TER:");
        AppendIsoU32(bytes, 1U);
        AppendIsoU32(bytes, 4U);
        AppendIsoU32(bytes, 10U);
        AppendIsoText(bytes, "CELL0.VUM");
        bytes.push_back(std::byte{0U});
        while ((bytes.size() % 4U) != 0U)
            bytes.push_back(std::byte{0U});
        AppendIsoText(bytes, "GOB:");
        AppendIsoText(bytes, "SND:");
        if (include_snd)
        {
            AppendIsoU32(bytes, 2U);
            auto append_snd = [&](const std::uint32_t uid, const std::string_view name,
                                  const float x, const float y, const float z) {
                AppendIsoU32(bytes, 1U);
                AppendIsoU32(bytes, 1U);
                AppendIsoU32(bytes, uid);
                const std::size_t name_start = bytes.size();
                AppendIsoText(bytes, name);
                bytes.push_back(std::byte{0U});
                while (((bytes.size() - name_start) % 4U) != 0U)
                    bytes.push_back(std::byte{0U});
                AppendIsoU32(bytes, 0xFFFFFF00U);
                AppendIsoF32(bytes, x);
                AppendIsoF32(bytes, y);
                AppendIsoF32(bytes, z);
                constexpr std::array<float, 9U> kId3{
                    1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
                for (const float v : kId3)
                    AppendIsoF32(bytes, v);
                AppendIsoU32(bytes, 0U);
                AppendIsoU32(bytes, 0U);
                AppendIsoU32(bytes, 0U);
            };
            // [0] Open emitter 8.0m to +X at ear height (z=2.5, unoccluded above z=0 floor).
            append_snd(901U, "open_hum", 8.0F, 0.0F, floor_z + 2.5F);
            // [1] Occluded emitter below z=0 .COL floor (dist ~8.06m, ray hits floor BVH).
            append_snd(902U, "buried_hum", 0.0F, 7.0F, floor_z - 1.5F);
        }
        else
        {
            AppendIsoU32(bytes, 0U);
        }
        AppendIsoText(bytes, "INL:");
        AppendIsoU32(bytes, 0U);
        AppendIsoText(bytes, "NPC:");
        AppendIsoU32(bytes, 0U);
        AppendIsoText(bytes, "WPN:");
        AppendIsoU32(bytes, 0U);
        AppendIsoText(bytes, "NOD:");
        AppendIsoU32(bytes, 0U);
        AppendIsoText(bytes, "GEN:");
        AppendIsoU32(bytes, 0U);
        AppendIsoText(bytes, "BOX:");
        AppendIsoU32(bytes, 0U);
        return bytes;
    };

    auto build_level = [&](const std::string_view code, const float floor_z,
                           const bool include_snd) -> SyntheticIsoDir {
        const std::vector<std::byte> col_floor = MakeIsoWalkableFloorCol(40.0F, floor_z);
        const std::vector<std::byte> vum0 =
            MakeIsoVumMaterialMatchedUsn1("TEX_A.TGA", -40.0F, 40.0F, -40.0F, 40.0F);
        const std::array<IsoHogMember, 2U> cell0_members{
            IsoHogMember{.name = "CELL0.VUM", .payload = vum0},
            IsoHogMember{.name = "FLOOR0.COL", .payload = col_floor},
        };
        const std::vector<std::byte> cell0_hog = MakeIsoMultiMemberHog(cell0_members, 11U);
        const std::array<IsoHogMember, 1U> data_members{
            IsoHogMember{.name = "CELL0.HOG", .payload = cell0_hog},
        };
        const std::array<IsoHogMember, 1U> tex_members{
            IsoHogMember{.name = "TEX_A.TDX", .payload = MakeIsoSwizzledIndexed8Tdx32x32()},
        };
        const std::array<IsoHogMember, 2U> sfx_members{
            IsoHogMember{.name = "AMB_A.VAG", .payload = MakeIsoSyntheticVag(0x00U, 0x31U)},
            IsoHogMember{.name = "AMB_B.VAG", .payload = MakeIsoSyntheticVag(0x02U, 0x52U)},
        };
        return SyntheticIsoDir{
            .name = std::string(code),
            .files = {
                SyntheticIsoFile{.name = "DATA.POP", .payload = build_pop_with_snd(floor_z, include_snd)},
                SyntheticIsoFile{.name = "DATA.HOG", .payload = MakeIsoMultiMemberHog(data_members)},
                SyntheticIsoFile{.name = "TEX.HOG", .payload = MakeIsoMultiMemberHog(tex_members)},
                SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = MakeIsoMultiMemberHog({})},
                SyntheticIsoFile{.name = "SFX.HOG", .payload = MakeIsoMultiMemberHog(sfx_members)},
            },
            .subdirs = {},
        };
    };

    const std::string movie_sub_text =
        "# synthetic wave 56 sandbox movie subtitle fixture\n"
        "0:01:00 0:03:50 [OP_CTRL]\n"
        "Sandbox link established.\n";
    std::vector<std::byte> sub_bytes;
    sub_bytes.reserve(movie_sub_text.size());
    for (const char ch : movie_sub_text)
        sub_bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
    const std::array<IsoHogMember, 2U> zmovie_members{
        IsoHogMember{.name = "INTRO_W56.PSS", .payload = {std::byte{0x00}, std::byte{0x01}}},
        IsoHogMember{.name = "INTRO_W56.SUB", .payload = sub_bytes},
    };
    const SyntheticIsoDir iso_root{
        .name = "",
        .files = {
            SyntheticIsoFile{
                .name = "SYSTEM.CNF",
                .payload = IsoBytes(
                    "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
            },
            SyntheticIsoFile{
                .name = "SCUS_972.64",
                .payload = IsoBytes("synthetic boot placeholder"),
            },
        },
        .subdirs = {
            SyntheticIsoDir{
                .name = "GAMEDATA",
                .files = {},
                .subdirs = {
                    build_level("ALPHA", 0.0F, true),
                    build_level("BETA", 0.0F, false),
                },
            },
            SyntheticIsoDir{
                .name = "ZMEDIA",
                .files = {
                    SyntheticIsoFile{
                        .name = "ZMOVIES.HOG",
                        .payload = MakeIsoMultiMemberHog(zmovie_members),
                    },
                },
                .subdirs = {},
            },
        },
    };

    const std::filesystem::path iso_path = work_dir / "w56-sandbox.iso";
    Check(WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)),
        "Wave 56 sandbox ISO fixture writes cleanly");

    // Part A: --3d-sandbox Spatial .SND BVH Wall Occlusion + Level Switch Reset + 0 Leaks.
    {
        omega::runtime::LaunchOptions opts{};
        opts.data_root = iso_path;
        opts.level_code = "ALPHA";
        auto content = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText("");
        Check(content.has_value() && cfg.has_value(),
            "Wave 56 sandbox Part A mounts ALPHA cleanly");
        if (content && cfg)
        {
            omega::runtime::RuntimeSettings sb_settings = settings;
            sb_settings.accessibility.audio_cue_captions = true;
            auto created = Access::CreateSandbox(std::move(*cfg), sb_settings,
                std::move(*content), false,
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(), "Wave 56 sandbox Part A creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Check(Access::SandboxAmbientEmitterCount(app) == 2U,
                    "Wave 56 --3d-sandbox loads both .POP SND: ambient emitters");

                // Stand on z=0 floor (player radius 1.6 -> ear z=2.5) at (0, 0, 1.6).
                Access::SetSandboxPlayerPosition(
                    app, omega::asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.6F});
                const omega::app::Sandbox3DInput idle_input{};
                Check(app.StepSandbox3D(idle_input, 1.0F / 60.0F).has_value(),
                    "Wave 56 --3d-sandbox steps spatial .SND emitters cleanly");
                const auto e0 = Access::SandboxAmbientEmitterTelemetry(app, 0U);
                const auto e1 = Access::SandboxAmbientEmitterTelemetry(app, 1U);
                Check(Access::SandboxSpatialEmitterTriggers(app) >= 2U &&
                          Access::SandboxSpatialEmitterOccludedTriggers(app) >= 1U &&
                          e0.has_value() && e1.has_value() &&
                          !e0->occluded && e1->occluded &&
                          e0->gain > e1->gain && e1->gain > 0.0F,
                    "Wave 56 --3d-sandbox .COL BVH raycast occludes buried emitter and attenuates gain vs open emitter");

                // Level switch to BETA resets spatial emitter counters & list cleanly with 0 leaks.
                const auto switched = app.CycleSandbox3DLevel(1);
                Check(switched.has_value() && *switched == "BETA" &&
                          Access::SandboxAmbientEmitterCount(app) == 0U &&
                          Access::SandboxSpatialEmitterTriggers(app) == 0U &&
                          Access::SandboxSpatialEmitterOccludedTriggers(app) == 0U,
                    "Wave 56 --3d-sandbox level switch cleanly resets ambient emitters and occlusion counters");

                // In-sandbox PcMovieBrowser-style LoadMovieSubtitlesForStem + Advance + Clear.
                Access::LoadSandboxMovieSubtitlesForStem(app, "INTRO_W56.PSS");
                Check(Access::SandboxMovieSubtitleCount(app) == 1U &&
                          !Access::SandboxHasCaptionStripTexture(app),
                    "Wave 56 --3d-sandbox loads paired INTRO_W56.SUB from ZMOVIES.HOG");
                Access::AdvanceSandboxMovieSubtitles(app, 1200U);
                Check(Access::SandboxHasCaptionStripTexture(app) &&
                          Access::SandboxCaptionOverlayDrawListSize(app) >= 1U &&
                          Access::SandboxCaptionStripLastLine(app).find("Sandbox link established.") !=
                              std::string_view::npos &&
                          Access::SandboxCaptionStripLastLine(app).find("[[") ==
                              std::string_view::npos,
                    "Wave 56 --3d-sandbox AdvanceMovieSubtitles renders caption_strip with trimmed speaker brackets");
                Access::ClearSandboxMovieSubtitles(app);
                Check(!Access::SandboxHasCaptionStripTexture(app) &&
                          Access::SandboxMovieSubtitleCount(app) == 0U,
                    "Wave 56 --3d-sandbox ClearMovieSubtitles releases caption strip with 0 leaks");

                Access::ReleaseDiagnosticScene(app);
                Check(!Access::SandboxHasCaptionStripTexture(app) &&
                          Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 56 --3d-sandbox Part A tears down with 0 GPU mesh or caption leaks");
            }
        }
    }

    // Part B: --3d-sandbox Opening Movie startup .SUB load AFTER AdoptLevelContent + clean skip/teardown.
    {
        class StubOpeningMoviePlayback final : public omega::app::OpeningMoviePlayback
        {
        public:
            StubOpeningMoviePlayback()
            {
                frame_.width = 16U;
                frame_.height = 16U;
                frame_.pixels.assign(16U * 16U * 4U, std::byte{0x40U});
            }

            std::expected<omega::app::OpeningMoviePlayerUpdate,
                omega::app::OpeningMoviePlayerError>
            Advance(const std::chrono::nanoseconds) override
            {
                return omega::app::OpeningMoviePlayerUpdate{
                    .status = omega::app::OpeningMoviePlayerStatus::Ready,
                    .frame_updated = true,
                    .current_frame = &frame_,
                };
            }

            std::expected<std::uint64_t, omega::app::OpeningMoviePlayerError>
            ReadAudioFrames(std::span<std::int16_t>) override
            {
                return 0ULL;
            }

            bool audio_finished() const noexcept override { return false; }
            std::uint32_t width() const noexcept override { return frame_.width; }
            std::uint32_t height() const noexcept override { return frame_.height; }
            std::uint64_t safety_duration_ticks() const noexcept override { return 10'000'000ULL; }

        private:
            omega::media::Rgba8VideoFrame frame_{};
        };

        omega::runtime::LaunchOptions opts{};
        opts.data_root = iso_path;
        opts.level_code = "ALPHA";
        auto content = omega::runtime::StartContent(opts);
        auto cfg = omega::runtime::ParseConfigText(
            "content.opening_movie_member=INTRO_W56.PSS\n");
        Check(content.has_value() && cfg.has_value(),
            "Wave 56 sandbox Part B mounts ALPHA cleanly");
        if (content && cfg)
        {
            omega::runtime::RuntimeSettings movie_settings = settings;
            movie_settings.accessibility.audio_cue_captions = true;
            auto created = Access::CreateSandboxWithOpeningMoviePlayback(
                std::move(*cfg), movie_settings, std::move(*content), false,
                std::make_unique<StubOpeningMoviePlayback>(),
                omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
            Check(created.has_value(),
                "Wave 56 --3d-sandbox with opening movie playback creates cleanly");
            if (created)
            {
                auto app = std::move(*created);
                Check(Access::SandboxMovieSubtitleCount(app) == 1U,
                    "Wave 56 --3d-sandbox startup loads opening_movie_member .SUB AFTER AdoptLevelContent");
                Access::AdvanceSandboxMovieSubtitles(app, 1200U);
                Check(Access::SandboxHasCaptionStripTexture(app) &&
                          Access::SandboxCaptionOverlayDrawListSize(app) >= 2U &&
                          Access::SandboxCaptionStripLastLine(app).find("[OP_CTRL] ") !=
                              std::string_view::npos &&
                          Access::SandboxCaptionStripLastLine(app).find(
                              "Sandbox link established.") != std::string_view::npos &&
                          Access::SandboxCaptionStripLastLine(app).find("[[") ==
                              std::string_view::npos &&
                          Access::SandboxCaptionStripLastLine(app).find("]]") ==
                              std::string_view::npos,
                    "Wave 56 --3d-sandbox opening movie composites caption_strip over movie draw list");
                Access::ReleaseSandboxOpeningMovie(app);
                Check(!Access::SandboxHasCaptionStripTexture(app) &&
                          Access::SandboxMovieSubtitleCount(app) == 0U,
                    "Wave 56 --3d-sandbox opening movie exit clears subtitles and caption strip");
                Access::ReleaseDiagnosticScene(app);
                Check(!Access::SandboxHasCaptionStripTexture(app) &&
                          Access::HostMeshSnapshot(app).resident_slots == 0U,
                    "Wave 56 --3d-sandbox Part B tears down with 0 GPU mesh or caption leaks");
            }
        }
    }

    std::error_code rm_ec;
    std::filesystem::remove_all(work_dir, rm_ec);
}

void TestWave57SandboxThrowableBounceCueParity(
    const omega::runtime::RuntimeSettings& settings)
{
    auto cfg = omega::runtime::ParseConfigText("");
    Check(cfg.has_value(), "Wave 57 sandbox bounce test config parses");
    if (!cfg)
        return;
    omega::runtime::RuntimeSettings sb_settings = settings;
    sb_settings.accessibility.audio_cue_captions = true;
    auto created = Access::CreateSandbox(std::move(*cfg), sb_settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
    Check(created.has_value(), "Wave 57 --3d-sandbox boots cleanly for bounce cue parity");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto snap0 = app.sandbox_3d_snapshot();
    Check(snap0.has_value() && Access::SandboxThrowableBounceCues(app) == 0U,
        "Wave 57 --3d-sandbox starts with 0 throwable_bounce_cues");

    omega::app::Sandbox3DInput throw_input{};
    throw_input.throw_pressed = true;
    Check(app.StepSandbox3D(throw_input, 1.0F / 60.0F).has_value(),
        "Wave 57 --3d-sandbox launches arcing throwable cleanly");

    const omega::app::Sandbox3DInput idle_input{};
    bool saw_bounce_cue_before_detonation = false;
    for (int i = 0; i < 90; ++i)
    {
        Check(app.StepSandbox3D(idle_input, 1.0F / 60.0F).has_value(),
            "Wave 57 --3d-sandbox throwable flight step succeeds");
        const auto snap = app.sandbox_3d_snapshot();
        if (snap && Access::SandboxThrowableBounceCues(app) >= 1U &&
            snap->projectile_detonations == 0U)
        {
            saw_bounce_cue_before_detonation =
                Access::SandboxHasCaptionStripTexture(app) &&
                Access::SandboxCaptionStripLastLine(app).find("[SFX] GRENADE BOUNCE") !=
                    std::string_view::npos;
            break;
        }
    }
    Check(saw_bounce_cue_before_detonation &&
              Access::SandboxThrowableBounceCues(app) >= 1U,
        "Wave 57 --3d-sandbox throwable bounce emits footstep audio cue and [SFX] GRENADE BOUNCE caption before detonation");

    for (int i = 0; i < 60; ++i)
    {
        const auto snap = app.sandbox_3d_snapshot();
        if (snap && snap->projectile_detonations >= 1U)
            break;
        Check(app.StepSandbox3D(idle_input, 1.0F / 60.0F).has_value(),
            "Wave 57 --3d-sandbox post-bounce detonation step succeeds");
    }
    const auto snap_end = app.sandbox_3d_snapshot();
    Check(snap_end.has_value() && snap_end->projectile_detonations >= 1U,
        "Wave 57 --3d-sandbox throwable detonates cleanly after bounce");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::SandboxHasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 57 --3d-sandbox throwable bounce parity tears down with 0 GPU mesh or caption leaks");
}

void TestWave58SandboxPauseDossierAndNpcReloadParity(
    const omega::runtime::RuntimeSettings& settings)
{
    auto cfg = omega::runtime::ParseConfigText("");
    Check(cfg.has_value(), "Wave 58 sandbox test config parses");
    if (!cfg)
        return;

    omega::runtime::RuntimeSettings sb_settings = settings;
    sb_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    sb_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    sb_settings.accessibility.audio_cue_captions = true;
    auto created = Access::CreateSandbox(std::move(*cfg), sb_settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
    Check(created.has_value(), "Wave 58 --3d-sandbox boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 58 --3d-sandbox enters DiagnosticPlay cleanly");

    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    const auto tap_zero_sim = [&](const SDL_Scancode code) {
        if (!PushKey(code, true) || !PushKey(code, false))
            return false;
        Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
        return app.Run(1).has_value();
    };
    const auto capture_pause = [&]() {
        const auto sp = Access::SandboxPcPauseMenuPixels(app);
        return std::vector<std::uint8_t>(sp.begin(), sp.end());
    };

    // Part A: --3d-sandbox Pause Dossier parity + Q/E read-only slot preview + R EQMODIFY toggle.
    Check(Access::SandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
        "Wave 58 --3d-sandbox starts on Primary loadout slot");
    Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open() &&
              Access::SandboxPauseDossierTab(app) == 0U &&
              !Access::SandboxPauseLoadoutPreviewSlot(app).has_value(),
        "Wave 58 --3d-sandbox P opens Pause Menu on Tab 0 (Objectives)");
    const auto px_tab0 = capture_pause();

    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
              Access::SandboxPauseDossierTab(app) == 1U,
        "Wave 58 --3d-sandbox steps Pause dossier Tab 0 -> 1 (Briefing)");
    const auto px_tab1 = capture_pause();
    Check(!px_tab0.empty() && px_tab1.size() == px_tab0.size() && px_tab1 != px_tab0,
        "Wave 58 --3d-sandbox Pause Dossier renders live mission data (dossier.available==true)");

    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
              Access::SandboxPauseDossierTab(app) == 2U,
        "Wave 58 --3d-sandbox steps Pause dossier Tab 1 -> 2 (Loadout)");
    const auto px_slot0 = capture_pause();
    Check(px_slot0 != px_tab1, "Wave 58 --3d-sandbox Pause Loadout renders live loadout telemetry");

    Check(tap_zero_sim(SDL_SCANCODE_E) &&
              Access::SandboxPauseLoadoutPreviewSlot(app) ==
                  std::optional<std::uint8_t>{std::uint8_t{1U}} &&
              Access::SandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
        "Wave 58 --3d-sandbox E cycles Loadout preview 0->1 without mutating live slot");
    const auto px_slot1 = capture_pause();
    Check(px_slot1 != px_slot0,
        "Wave 58 --3d-sandbox Pause Loadout slot 1 renders distinct SIDEARM stats");

    Check(tap_zero_sim(SDL_SCANCODE_E) &&
              Access::SandboxPauseLoadoutPreviewSlot(app) ==
                  std::optional<std::uint8_t>{std::uint8_t{2U}} &&
              Access::SandboxActiveLoadoutSlot(app) == omega::gameplay::LoadoutSlot::Primary,
        "Wave 58 --3d-sandbox E cycles Loadout preview 1->2 without mutating live slot");
    const auto px_slot2 = capture_pause();
    Check(px_slot2 != px_slot1 && px_slot2 != px_slot0,
        "Wave 58 --3d-sandbox Pause Loadout slot 2 renders distinct GADGET stats");

    Check(tap_zero_sim(SDL_SCANCODE_Q) &&
              Access::SandboxPauseLoadoutPreviewSlot(app) ==
                  std::optional<std::uint8_t>{std::uint8_t{1U}} &&
              capture_pause() == px_slot1,
        "Wave 58 --3d-sandbox Q steps Loadout preview backward 2->1 reproducing slot 1 pixels");

    Check(tap_zero_sim(SDL_SCANCODE_R) && Access::SandboxPauseLoadoutModifySubview(app),
        "Wave 58 --3d-sandbox R toggles Loadout EQMODIFY sub-view");
    const auto px_mod = capture_pause();
    Check(px_mod != px_slot1,
        "Wave 58 --3d-sandbox Pause Loadout EQMODIFY renders distinct tuning indicator");

    Check(tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
              Access::SandboxPauseDossierTab(app) == 3U &&
              !Access::SandboxPauseLoadoutModifySubview(app) &&
              !Access::SandboxPauseLoadoutPreviewSlot(app).has_value(),
        "Wave 58 --3d-sandbox leaving Loadout tab resets preview slot and modify sub-view");
    Check(capture_pause() != px_mod,
        "Wave 58 --3d-sandbox Pause Agency tab renders distinct telemetry");

    Check(tap_zero_sim(SDL_SCANCODE_P) && !app.pause_menu_open(),
        "Wave 58 --3d-sandbox P closes Pause Menu cleanly");

    // Part B: --3d-sandbox NPC visual reload pose cycle via StepSandbox3D.
    Check(Access::SandboxNpcReloadPoseTransitions(app) == 0U &&
              Access::PrepareSandboxNpcForReloadTest(app),
        "Wave 58 --3d-sandbox prepares NPC 0 for visual reload pose transition test");
    const omega::app::Sandbox3DInput idle_input{};
    bool saw_reload_pose = false;
    for (int step = 0; step < 120; ++step)
    {
        Check(app.StepSandbox3D(idle_input, 1.0F / 60.0F).has_value(),
            "Wave 58 --3d-sandbox NPC reload simulation step succeeds");
        if (Access::SandboxNpcReloadPoseTransitions(app) >= 1U &&
            Access::SandboxNpcVisualReloadRemaining(app, 0U) > 0.0F)
        {
            saw_reload_pose = true;
            break;
        }
    }
    Check(saw_reload_pose && Access::SandboxNpcReloadPoseTransitions(app) >= 1U,
        "Wave 58 --3d-sandbox NPC firing triggers visual reload pose cycle (npc_reload_pose_transitions >= 1)");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::SandboxHasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 58 --3d-sandbox Pause Dossier + NPC reload test tears down with 0 GPU mesh or caption leaks");
}

void TestWave59SandboxNpcPoseBucketsGunCurvesAndCameraSpatialParity(
    const omega::runtime::RuntimeSettings& settings)
{
    constexpr float kDt = 1.0F / 60.0F;

    // Part A: 4-slot sandbox NPC pose buckets (downed isolation + reload-exit dirty fix),
    // sidecar .GUN curves + RecoilKickState + Pause EQMODIFY + checkpoint determinism,
    // player .SKA SelectActorClipIndex (crouch_reload / reload / run_aim), NPC muzzle flash,
    // and camera-forward ambient_emitters spatial audio.
    {
        auto cfg = omega::runtime::ParseConfigText("");
        Check(cfg.has_value(), "Wave 59 sandbox Part A config parses");
        if (!cfg)
            return;

        omega::runtime::RuntimeSettings sb_settings = settings;
        sb_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
        sb_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
        sb_settings.accessibility.audio_cue_captions = true;
        auto created = Access::CreateSandbox(std::move(*cfg), sb_settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
        Check(created.has_value(), "Wave 59 --3d-sandbox Part A boots cleanly");
        if (!created)
            return;

        auto app = std::move(*created);
        Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
            "Wave 59 --3d-sandbox enters DiagnosticPlay cleanly");

        Check(Access::InstallSyntheticWave59ActorsAndPoseSlots(app),
            "Wave 59 --3d-sandbox installs synthetic 8-clip player + 4-slot NPC variant cleanly");

        Check(Access::InstallSinglePlayerTexture(app),
            "synthetic player installs a single texture without a multipart table");
        // 1. 4-slot NPC pose buckets: alive NPC 0 (bucket 0) and downed NPC 1 (bucket 4) isolate cleanly.
        Check(app.StepSandbox3D({}, kDt).has_value(),
            "Wave 59 --3d-sandbox steps 4-slot NPC pose buckets cleanly");
        Check(Access::PlayerUsesSingleTexture(app),
            "pose replacement retains texture zero for an explicit single-texture range");
        Check(Access::PlayerDrawUsesExpectedTexture(app, true),
            "the actor draw uses the resident texture after pose replacement");
        const std::uint8_t alive_slot = Access::SandboxNpcVariantBucketSlot(app, 0U, 0U);
        const std::uint8_t downed_slot = Access::SandboxNpcVariantBucketSlot(app, 0U, 4U);
        Check(alive_slot != downed_slot &&
                  Access::SandboxNpcVariantSlotClipIndex(app, 0U, downed_slot) == 7U && // "dead"
                  Access::SandboxNpcVariantSlotClipIndex(app, 0U, alive_slot) != 7U,
            "Wave 59 --3d-sandbox isolates downed NPC into dedicated Downed pose slot without squashing alive sibling");

        // 2. Reload-exit dirty bug fix: finishing visual reload while stationary MUST mark npc_skin_dirty!
        Check(Access::SetSandboxNpcVisualReloadRemainingForTest(app, 0U, 0.010F) &&
                  app.StepSandbox3D({}, 0.005F).has_value(),
            "Wave 59 --3d-sandbox enters NPC visual reload bucket");
        const std::uint8_t reload_slot = Access::SandboxNpcVariantBucketSlot(app, 0U, 5U);
        Check(Access::SandboxNpcVariantSlotClipIndex(app, 0U, reload_slot) == 5U, // "reload"
            "Wave 59 --3d-sandbox routes reloading NPC into dedicated reload clip");
        // Now step simulation-only past reload completion: npc_skin_dirty MUST be raised on exit!
        Check(Access::StepSandboxSimOnlyForTest(app, {}, 0.020F).has_value() &&
                  Access::SandboxNpcVisualReloadRemaining(app, 0U) == 0.0F &&
                  Access::SandboxNpcSkinDirty(app),
            "Wave 59 --3d-sandbox marks npc_skin_dirty on visual reload exit (was_reloading && !now)");
        Check(app.StepSandbox3D({}, kDt).has_value() &&
                  Access::SandboxNpcVariantSlotClipIndex(
                      app, 0U, Access::SandboxNpcVariantBucketSlot(app, 0U, 0U)) != 5U,
            "Wave 59 --3d-sandbox transitions stationary NPC out of reload pose after exit");

        // 3. Sidecar .GUN curves do NOT mutate SandboxCheckpoint / loadout / player_weapon_params!
        const auto chk_before = Access::SnapshotSandboxCheckpointForTest(app);
        const auto wp_before = Access::SandboxPlayerWeaponParams(app);
        Access::SeedSandboxSidecarGunCurveForTest(app);
        const auto chk_after = Access::SnapshotSandboxCheckpointForTest(app);
        const auto wp_after = Access::SandboxPlayerWeaponParams(app);
        Check(chk_after.loadout == chk_before.loadout && wp_after == wp_before,
            "Wave 59 --3d-sandbox sidecar .GUN curves leave SandboxCheckpoint, loadout, and player_weapon_params bit-exact");

        // 4. Local shot triggers RecoilKickState + muzzle flash; reload uses sidecar .GUN duration
        //    and SelectActorClipIndex picks crouch_reload (6) vs standing reload (5) vs run_aim (4).
        Check(app.StepSandbox3D(omega::app::Sandbox3DInput{.fire_held = true}, kDt).has_value() &&
                  Access::SandboxRecoilKickState(app).pitch_radians > 0.0F &&
                  Access::SandboxMuzzleFlashRemaining(app) > 0.0F,
            "Wave 59 --3d-sandbox player shot applies sidecar .GUN RecoilKickState and 0.12s muzzle flash");
        const float peak_pitch = Access::SandboxRecoilKickState(app).pitch_radians;
        Check(app.StepSandbox3D({}, 0.10F).has_value() &&
                  Access::SandboxRecoilKickState(app).pitch_radians < peak_pitch,
            "Wave 59 --3d-sandbox RecoilKickState recovers smoothly over time");

        // Ramp crouch blend > 0.5F, then trigger reload -> selects crouch_reload (6).
        for (int s = 0; s < 5; ++s)
        {
            Check(app.StepSandbox3D(omega::app::Sandbox3DInput{.crouch_held = true}, 0.05F)
                      .has_value(),
                "Wave 59 --3d-sandbox ramps crouch blend before reload");
        }
        Check(app.StepSandbox3D(
                      omega::app::Sandbox3DInput{.reload_pressed = true, .crouch_held = true}, kDt)
                      .has_value() &&
                  Access::SandboxPlayerReloadAnimRemaining(app) > 1.50F &&
                  Access::SandboxActivePlayerClipIndex(app) == 6U, // "crouch_reload"
            "Wave 59 --3d-sandbox crouched reload uses sidecar .GUN duration and selects crouch_reload clip");
        // Release crouch while still reloading -> ramp crouch blend < 0.5F -> standing reload (5)!
        for (int s = 0; s < 6; ++s)
        {
            Check(app.StepSandbox3D({}, 0.05F).has_value(),
                "Wave 59 --3d-sandbox stands up during active reload");
        }
        Check(Access::SandboxPlayerReloadAnimRemaining(app) > 0.0F &&
                  Access::SandboxActivePlayerClipIndex(app) == 5U, // "reload"
            "Wave 59 --3d-sandbox standing reload selects standing reload clip over crouch_reload");
        // Wait out reload, then ramp move + aim -> selects moving-aim clip ("run_aim" = 4)!
        for (int s = 0; s < 12; ++s)
            static_cast<void>(app.StepSandbox3D({}, 0.20F));
        for (int s = 0; s < 6; ++s)
        {
            Check(app.StepSandbox3D(
                         omega::app::Sandbox3DInput{.move_forward = 1.0F, .aim_held = true}, 0.05F)
                      .has_value(),
                "Wave 59 --3d-sandbox ramps moving-aim stance");
        }
        Check(Access::SandboxPlayerReloadAnimRemaining(app) == 0.0F &&
                  Access::SandboxActivePlayerClipIndex(app) == 4U, // "run_aim"
            "Wave 59 --3d-sandbox moving + aiming selects moving-aim clip (run_aim)");

        // 5. Pause 3:LOADOUT EQMODIFY reflects sidecar .GUN telemetry in --3d-sandbox!
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        const auto tap_zero_sim = [&](const SDL_Scancode code) {
            if (!PushKey(code, true) || !PushKey(code, false))
                return false;
            Access::SetNextRunElapsedOverride(app, std::chrono::nanoseconds{0});
            return app.Run(1).has_value();
        };
        Check(tap_zero_sim(SDL_SCANCODE_P) && app.pause_menu_open() &&
                  tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
                  tap_zero_sim(SDL_SCANCODE_RIGHTBRACKET) &&
                  Access::SandboxPauseDossierTab(app) == 2U,
            "Wave 59 --3d-sandbox opens Pause Menu on Tab 2 (Loadout)");
        const auto px_sb_setup = [&]() {
            const auto sp = Access::SandboxPcPauseMenuPixels(app);
            return std::vector<std::uint8_t>(sp.begin(), sp.end());
        }();
        Check(tap_zero_sim(SDL_SCANCODE_R) && Access::SandboxPauseLoadoutModifySubview(app),
            "Wave 59 --3d-sandbox toggles Pause EQMODIFY with sidecar .GUN telemetry");
        const auto px_sb_mod = [&]() {
            const auto sp = Access::SandboxPcPauseMenuPixels(app);
            return std::vector<std::uint8_t>(sp.begin(), sp.end());
        }();
        Check(!px_sb_setup.empty() && px_sb_mod != px_sb_setup &&
                  tap_zero_sim(SDL_SCANCODE_P) && !app.pause_menu_open(),
            "Wave 59 --3d-sandbox Pause EQMODIFY renders distinct .GUN ballistics and closes cleanly");

        // 6. NPC return-fire emits 0.12s muzzle flash when local flash is inactive.
        Access::ClearSandboxMuzzleFlashForTest(app);
        Check(Access::PrepareSandboxNpcForReloadTest(app),
            "Wave 59 --3d-sandbox prepares NPC 0 for return-fire muzzle flash");
        bool saw_npc_flash = false;
        for (int s = 0; s < 30; ++s)
        {
            Check(app.StepSandbox3D({}, kDt).has_value(),
                "Wave 59 --3d-sandbox NPC return-fire step succeeds");
            if (Access::SandboxMuzzleFlashRemaining(app) > 0.0F)
            {
                saw_npc_flash = true;
                break;
            }
        }
        Check(saw_npc_flash,
            "Wave 59 --3d-sandbox NPC return-fire triggers 0.12s muzzle flash");

        // 7. ApplySandboxCheckpoint resets transient recoil, reload anim, and muzzle flash cleanly.
        Check(Access::ApplySandboxCheckpointForTest(app, chk_before).has_value() &&
                  Access::SandboxRecoilKickState(app).pitch_radians == 0.0F &&
                  Access::SandboxPlayerReloadAnimRemaining(app) == 0.0F &&
                  Access::SandboxMuzzleFlashRemaining(app) == 0.0F,
            "Wave 59 --3d-sandbox checkpoint restore resets transient recoil, reload anim, and muzzle flash");

        // 8. Camera-forward ambient_emitters spatial audio (FreeFly East vs player North, emitter South -> pan > 0.5).
        const bool seeded_emitter = Access::SeedSandboxCameraForwardSpatialEmitterForTest(app);
        Check(seeded_emitter,
            "Wave 59 --3d-sandbox seeds camera-forward ambient emitter cleanly");
        if (seeded_emitter)
        {
            Check(app.StepSandbox3D({}, kDt).has_value(),
                "Wave 59 --3d-sandbox steps camera-forward ambient emitter cleanly");
            const auto em = Access::SandboxAmbientEmitterTelemetry(app, 0U);
            Check(em.has_value() && em->gain > 0.0F && em->pan > 0.5F,
                "Wave 59 --3d-sandbox ambient_emitters pans using active camera horizontal forward");
        }

        Access::ReleaseDiagnosticScene(app);
        Check(!Access::SandboxHasCaptionStripTexture(app) &&
                  Access::HostMeshSnapshot(app).resident_slots == 0U,
            "Wave 59 --3d-sandbox Part A tears down with 0 GPU mesh or caption leaks");
    }

    // Part B: Remote Co-Op WeaponShot emits 0.12s muzzle flash in --3d-sandbox.
    {
        auto cfg = omega::runtime::ParseConfigText("");
        Check(cfg.has_value(), "Wave 59 sandbox Part B config parses");
        if (!cfg)
            return;
        auto created = Access::CreateSandbox(std::move(*cfg), settings,
            omega::runtime::ContentStartupState{}, false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics,
            false, std::nullopt, std::nullopt, std::nullopt, nullptr,
            std::uint16_t{0U}, std::nullopt, std::nullopt, std::string{"W59Host"});
        Check(created.has_value(), "Wave 59 sandbox co-op host creates cleanly");
        if (!created)
            return;
        auto host_app = std::move(*created);
        Access::SetFrontEndMode(host_app, omega::app::FrontEndMode::DiagnosticPlay);
        const auto snap = host_app.sandbox_3d_snapshot();
        Check(snap.has_value() && snap->mp_bound_port != 0U,
            "Wave 59 sandbox co-op host binds ephemeral UDP port");
        if (!snap || snap->mp_bound_port == 0U)
            return;

        omega::multiplayer_net::MpSessionRunner client;
        const omega::multiplayer_net::MpSessionRunnerClientConfig client_cfg{
            .host_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(snap->mp_bound_port),
            .bind_endpoint = omega::multiplayer_net::MpIpv4Endpoint::Loopback(0U),
            .player_name = "W59Peer",
            .client_nonce = 5901U,
            .auto_ready = true,
            .interpolation_delay_ms = 0U,
        };
        Check(client.StartClient(client_cfg, 0U).has_value() && client.IsRunning(),
            "Wave 59 sandbox loopback client starts cleanly");

        std::uint32_t tick = 0U;
        bool sent_shot = false;
        bool saw_remote_flash = false;
        Access::ClearSandboxMuzzleFlashForTest(host_app);
        for (int step = 0; step < 60; ++step)
        {
            const omega::multiplayer::SandboxActorPoseFrame pose{
                .peer_slot = 1U,
                .tick = ++tick,
                .pos = {4.0F, 8.0F, 1.6F},
                .yaw_radians = 0.0F,
                .anim_phase = static_cast<float>(step) * kDt,
                .hp = 100.0F,
                .flags = omega::multiplayer::kSandboxPoseFlagFiring,
                .objective_mask = 0U,
            };
            if (!sent_shot &&
                client.ViewModel().state == omega::multiplayer::MpSessionState::InMatch)
            {
                sent_shot = client.QueueLocalCoopEvent(omega::multiplayer::CoopGameplayEvent{
                    .kind = omega::multiplayer::CoopEventKind::WeaponShot,
                    .weapon_item_id = 1U,
                    .vec_a = {4.0F, 8.0F, 1.6F},
                    .vec_b = {0.0F, 1.0F, 0.0F},
                }).has_value();
            }
            static_cast<void>(client.Step(static_cast<double>(kDt), pose));
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            static_cast<void>(host_app.StepSandbox3D({}, kDt));
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            if (sent_shot && Access::SandboxMuzzleFlashRemaining(host_app) > 0.0F)
            {
                saw_remote_flash = true;
                break;
            }
        }
        client.Stop(client.current_time_ms());
        Check(sent_shot && saw_remote_flash,
            "Wave 59 --3d-sandbox remote Co-Op WeaponShot triggers 0.12s muzzle flash");

        Access::ReleaseDiagnosticScene(host_app);
        Check(Access::HostMeshSnapshot(host_app).resident_slots == 0U,
            "Wave 59 --3d-sandbox Part B tears down with 0 GPU mesh leaks");
    }
}

void TestWave62SandboxBindPoseCrouchGuardAndHudParity(
    const omega::runtime::RuntimeSettings& settings)
{
    constexpr float kDt = 1.0F / 60.0F;
    auto cfg = omega::runtime::ParseConfigText("");
    Check(cfg.has_value(), "Wave 62 sandbox config parses");
    if (!cfg)
        return;

    omega::runtime::RuntimeSettings sb_settings = settings;
    sb_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    sb_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    sb_settings.accessibility.audio_cue_captions = true;
    auto created = Access::CreateSandbox(std::move(*cfg), sb_settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
    Check(created.has_value(), "Wave 62 --3d-sandbox boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 62 --3d-sandbox enters DiagnosticPlay cleanly");
    Check(Access::InstallSyntheticWave59ActorsAndPoseSlots(app),
        "Wave 62 --3d-sandbox installs synthetic 8-clip actor bundle cleanly");

    const auto chk_before = Access::SnapshotSandboxCheckpointForTest(app);

    // 1. Standing clip clears active_clip_is_crouch; crouch_reload sets active_clip_is_crouch
    //    so procedural 0.68F crouch double-squash is skipped on native crouch clips.
    Check(app.StepSandbox3D({}, kDt).has_value() &&
              !Access::SandboxPlayerActiveClipIsCrouch(app),
        "Wave 62 --3d-sandbox standing clip sets active_clip_is_crouch=false");
    Check(Access::PlayerDrawUsesExpectedTexture(app, false),
        "an untextured actor draw stays flat instead of sampling the HUD atlas");

    // Spend one round so ReloadActiveWeapon accepts reload_pressed and enters crouch_reload.
    Check(app.StepSandbox3D(omega::app::Sandbox3DInput{.fire_held = true}, kDt).has_value(),
        "Wave 62 --3d-sandbox fires one round before crouch_reload test");
    for (int s = 0; s < 5; ++s)
    {
        Check(app.StepSandbox3D(omega::app::Sandbox3DInput{.crouch_held = true}, 0.05F)
                  .has_value(),
            "Wave 62 --3d-sandbox ramps crouch blend cleanly");
    }
    Check(app.StepSandbox3D(
                  omega::app::Sandbox3DInput{.reload_pressed = true, .crouch_held = true}, kDt)
                  .has_value() &&
              Access::SandboxPlayerReloadAnimRemaining(app) > 0.0F &&
              Access::SandboxPlayerActiveClipIsCrouch(app),
        "Wave 62 --3d-sandbox crouch_reload clip sets active_clip_is_crouch=true (no double-squash)");

    // 2. Sandbox Enhanced Tactical HUD wires crouching, reloading, reload_progress, and reticle_spread_px
    //    into FNV-1a dirty hash cleanly.
    Access::SetSandboxMountedHudFlagForTest(app, true);
    const auto capture_hud = [&]() {
        Access::RefreshSandboxEnhancedHudForTest(app);
        const auto sp = Access::SandboxEnhancedHudPixels(app);
        return std::vector<std::uint8_t>(sp.begin(), sp.end());
    };
    Access::SetSandboxHudTestStatesForTest(app, false, 0.0F, false, 0.0F);
    const auto hud_stand = capture_hud();
    Access::SetSandboxHudTestStatesForTest(app, true, 0.0F, false, 0.0F);
    const auto hud_crouch = capture_hud();
    Access::SetSandboxHudTestStatesForTest(app, true, 1.1F, false, 0.0F);
    const auto hud_reload_early = capture_hud();
    Access::SetSandboxHudTestStatesForTest(app, true, 0.3F, false, 0.0F);
    const auto hud_reload_late = capture_hud();
    Access::SetSandboxHudTestStatesForTest(app, false, 0.0F, true, 0.0F);
    const auto hud_aim_calm = capture_hud();
    Access::SetSandboxHudTestStatesForTest(app, false, 0.0F, true, 0.09F);
    const auto hud_aim_spread = capture_hud();
    Check(!hud_stand.empty() &&
              hud_crouch != hud_stand &&
              hud_reload_early != hud_crouch &&
              hud_reload_late != hud_reload_early &&
              hud_aim_spread != hud_aim_calm,
        "Wave 62 --3d-sandbox Enhanced HUD reflects crouch, reload progress, and recoil reticle spread via FNV-1a");
    Access::SetSandboxMountedHudFlagForTest(app, false);
    Access::RefreshSandboxEnhancedHudForTest(app);

    // 3. Checkpoint restore remains 100% deterministic.
    Check(Access::ApplySandboxCheckpointForTest(app, chk_before).has_value(),
        "Wave 62 --3d-sandbox checkpoint restore succeeds cleanly");
    const auto chk_after = Access::SnapshotSandboxCheckpointForTest(app);
    Check(chk_after.loadout == chk_before.loadout &&
              chk_after.player_crouching == chk_before.player_crouching &&
              chk_after.player_state.position.x == chk_before.player_state.position.x &&
              chk_after.player_state.position.y == chk_before.player_state.position.y,
        "Wave 62 --3d-sandbox SnapshotCheckpoint determinism is completely untouched");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::SandboxHasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 62 --3d-sandbox tears down with 0 GPU mesh or caption leaks");
}

void TestWave63SandboxWeaponAudioDryFireAndCoopPoseParity(
    const omega::runtime::RuntimeSettings& settings)
{
    constexpr float kDt = 1.0F / 60.0F;
    auto cfg = omega::runtime::ParseConfigText("");
    Check(cfg.has_value(), "Wave 63 sandbox config parses");
    if (!cfg)
        return;

    omega::runtime::RuntimeSettings sb_settings = settings;
    sb_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    sb_settings.graphics.ui_style = omega::runtime::UiThemeStyle::CustomIpca;
    sb_settings.accessibility.audio_cue_captions = true;
    auto created = Access::CreateSandbox(std::move(*cfg), sb_settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
    Check(created.has_value(), "Wave 63 --3d-sandbox boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 63 --3d-sandbox enters DiagnosticPlay cleanly");
    Check(Access::InstallSyntheticWave59ActorsAndPoseSlots(app),
        "Wave 63 --3d-sandbox installs synthetic 8-clip actor bundle cleanly");

    // 1. Weapon-switch audio fires ONLY on actual slot change.
    const auto s0 = app.sandbox_3d_snapshot();
    Check(s0.has_value(), "Wave 63 baseline sandbox snapshot succeeds");
    if (!s0)
        return;
    Check(app.StepSandbox3D(
                  omega::app::Sandbox3DInput{.select_slot = omega::gameplay::LoadoutSlot::Primary}, kDt)
                  .has_value(),
        "Wave 63 selecting already-active Primary succeeds");
    const auto s_same = app.sandbox_3d_snapshot();
    Check(s_same && s_same->audio_weapon_switch_cues_triggered == 0U &&
              s_same->audio_voices_triggered == s0->audio_voices_triggered,
        "Wave 63 --3d-sandbox emits 0 WeaponSwitch cues when re-selecting active slot");

    Check(app.StepSandbox3D(
                  omega::app::Sandbox3DInput{.select_slot = omega::gameplay::LoadoutSlot::Sidearm}, kDt)
                  .has_value(),
        "Wave 63 switching to Sidearm succeeds");
    const auto s_sw = app.sandbox_3d_snapshot();
    Check(s_sw && s_sw->audio_weapon_switch_cues_triggered == 1U &&
              s_sw->audio_voices_triggered > s_same->audio_voices_triggered,
        "Wave 63 --3d-sandbox emits WeaponSwitch cue and plays AudioMixer voice on slot change");

    // 2. Dry-fire audio & caption badge parity on EmptyMagazine, plus AudioMixer reload parity.
    Access::SandboxDrainActiveMagazineForTest(app);
    const auto s_pre_dry = app.sandbox_3d_snapshot();
    Check(app.StepSandbox3D(omega::app::Sandbox3DInput{.fire_held = true}, kDt).has_value(),
        "Wave 63 empty-magazine fire step succeeds");
    const auto s_dry = app.sandbox_3d_snapshot();
    Check(s_pre_dry && s_dry &&
              s_dry->blocked_empty_shots > s_pre_dry->blocked_empty_shots &&
              s_dry->audio_dry_fire_cues_triggered == 1U &&
              s_dry->audio_voices_triggered > s_pre_dry->audio_voices_triggered &&
              Access::SandboxAudioCaptionBadgeForTest(app) == "SFX:EMPTY",
        "Wave 63 --3d-sandbox plays dry-fire audio + SFX:EMPTY caption badge on EmptyMagazine");

    Check(app.StepSandbox3D(omega::app::Sandbox3DInput{.reload_pressed = true}, kDt).has_value(),
        "Wave 63 reload step succeeds");
    const auto s_reload = app.sandbox_3d_snapshot();
    Check(s_reload &&
              s_reload->reload_count > s_dry->reload_count &&
              s_reload->audio_voices_triggered > s_dry->audio_voices_triggered,
        "Wave 63 --3d-sandbox plays reload cue through AudioMixer in parity with non-sandbox");

    // 3. Co-op remote peer Aiming (0x40) and Reloading (0x80) flags drive SelectActorClipIndex.
    Check(Access::InjectSyntheticRemotePeerPoseForTest(app, 0U),
        "Wave 63 injects idle remote peer pose");
    const std::size_t clip_idle = Access::SandboxRemotePeerActiveClipIndexForTest(app);
    Check(Access::InjectSyntheticRemotePeerPoseForTest(
              app, omega::multiplayer::kSandboxPoseFlagAiming),
        "Wave 63 injects Aiming remote peer pose");
    const std::size_t clip_aim = Access::SandboxRemotePeerActiveClipIndexForTest(app);
    Check(Access::InjectSyntheticRemotePeerPoseForTest(
              app, omega::multiplayer::kSandboxPoseFlagReloading),
        "Wave 63 injects Reloading remote peer pose");
    const std::size_t clip_reload = Access::SandboxRemotePeerActiveClipIndexForTest(app);
    Check(clip_idle != 999U && clip_aim != clip_idle && clip_reload != clip_aim &&
              clip_reload != clip_idle,
        "Wave 63 remote peer OOPOSE01 Aiming (0x40) and Reloading (0x80) flags select distinct actor clips");

    Access::ReleaseDiagnosticScene(app);
    Check(!Access::SandboxHasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U,
        "Wave 63 --3d-sandbox tears down with 0 GPU mesh or caption leaks");
}

void TestWave64SandboxCrouchCueAndExactClipBudget(
    const omega::runtime::RuntimeSettings& settings)
{
    constexpr float kDt = 1.0F / 60.0F;
    auto cfg = omega::runtime::ParseConfigText("");
    Check(cfg.has_value(), "Wave 64 sandbox config parses");
    if (!cfg)
        return;

    omega::runtime::RuntimeSettings sb_settings = settings;
    sb_settings.graphics = omega::runtime::GraphicsSettings::MakeEnhancedPc();
    auto created = Access::CreateSandbox(std::move(*cfg), sb_settings,
        omega::runtime::ContentStartupState{}, false,
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
    Check(created.has_value(), "Wave 64 --3d-sandbox boots cleanly");
    if (!created)
        return;

    auto app = std::move(*created);
    const auto gpu_initial = Access::HostGpuSnapshot(app);
    Check(app.Run(1, -1, omega::app::OmegaAppStartMode::ProjectDiagnosticPlay).has_value(),
        "Wave 64 --3d-sandbox enters DiagnosticPlay cleanly");

    // 1. Exact 6/9 sandbox mixer clip budget is strictly preserved.
    const auto clip_counts = Access::SandboxAudioClipCounts(app);
    Check(clip_counts.first == 6U && clip_counts.second == 9U,
        "Wave 64 --3d-sandbox preserves exact 6/9 mixer/stream clip budget");

    // 2. Crouch enter & stand-up each emit a crouch cue via resident footstep clip.
    const auto s0 = app.sandbox_3d_snapshot();
    Check(s0.has_value() && !s0->player_crouching && s0->audio_crouch_cues_triggered == 0U,
        "Wave 64 --3d-sandbox starts standing with 0 crouch cues");
    if (!s0)
        return;

    Check(app.StepSandbox3D(omega::app::Sandbox3DInput{.crouch_held = true}, kDt).has_value(),
        "Wave 64 --3d-sandbox crouch-enter step succeeds");
    const auto s_crouch = app.sandbox_3d_snapshot();
    Check(s_crouch && s_crouch->player_crouching &&
              s_crouch->audio_crouch_cues_triggered == 1U &&
              s_crouch->audio_voices_triggered > s0->audio_voices_triggered,
        "Wave 64 --3d-sandbox emits crouch cue and AudioMixer voice on crouch enter");

    // Holding crouch across another frame does NOT re-trigger the toggle cue.
    Check(app.StepSandbox3D(omega::app::Sandbox3DInput{.crouch_held = true}, kDt).has_value(),
        "Wave 64 --3d-sandbox crouch-held steady step succeeds");
    const auto s_hold = app.sandbox_3d_snapshot();
    Check(s_hold && s_hold->player_crouching &&
              s_hold->audio_crouch_cues_triggered == 1U,
        "Wave 64 --3d-sandbox does not re-trigger crouch cue while stance is unchanged");

    // Standing back up emits the second crouch-toggle cue.
    Check(app.StepSandbox3D(omega::app::Sandbox3DInput{.crouch_held = false}, kDt).has_value(),
        "Wave 64 --3d-sandbox stand-up step succeeds");
    const auto s_stand = app.sandbox_3d_snapshot();
    Check(s_stand && !s_stand->player_crouching &&
              s_stand->audio_crouch_cues_triggered == 2U &&
              s_stand->audio_voices_triggered > s_hold->audio_voices_triggered,
        "Wave 64 --3d-sandbox emits crouch cue on stand-up toggle");

    Access::ReleaseDiagnosticScene(app);
    // MakeEnhancedPc allocates 3 sandbox-owned textures during CreateSandbox
    // (environment + sandbox HUD + sky_dome_texture), all 3 released on teardown.
    Check(!Access::SandboxHasCaptionStripTexture(app) &&
              Access::HostMeshSnapshot(app).resident_slots == 0U &&
              Access::HostGpuSnapshot(app).textures.resident_slots + 3U ==
                  gpu_initial.textures.resident_slots,
        "Wave 64 --3d-sandbox tears down with 0 GPU mesh/texture/caption leaks");
}

struct SyntheticSandboxSblkCueDef final
{
    std::string_view name;
    std::size_t block_count = 5U;
    std::uint8_t predictor = 1U;
    std::uint8_t shift = 3U;
    std::uint8_t nibble_pair = 0x5AU;
};

[[nodiscard]] std::vector<std::byte> MakeSyntheticSandboxSblkV3Bnk(
    const std::span<const SyntheticSandboxSblkCueDef> cues)
{
    std::vector<std::byte> payload;
    std::vector<std::uint32_t> adpcm_offsets(cues.size(), 0U);
    for (std::size_t i = 0U; i < cues.size(); ++i)
    {
        adpcm_offsets[i] = static_cast<std::uint32_t>(payload.size());
        const auto& c = cues[i];
        const auto header_byte =
            static_cast<std::byte>(((c.predictor & 0x0FU) << 4U) | (c.shift & 0x0FU));
        for (std::size_t b = 0U; b < c.block_count; ++b)
        {
            payload.push_back(header_byte);
            payload.push_back(static_cast<std::byte>((b + 1U == c.block_count) ? 0x01U : 0x00U));
            for (std::size_t k = 0U; k < 14U; ++k)
                payload.push_back(static_cast<std::byte>(c.nibble_pair));
        }
    }

    std::vector<std::byte> sblk(0x40U, std::byte{0U});
    sblk[0U] = std::byte{'S'};
    sblk[1U] = std::byte{'B'};
    sblk[2U] = std::byte{'l'};
    sblk[3U] = std::byte{'k'};
    WriteFixtureU32(sblk, 4U, 3U);
    WriteFixtureU32(sblk, 8U, 0x40U);
    WriteFixtureU16(sblk, 0x16U, static_cast<std::uint16_t>(cues.size()));

    const auto sound_table_off = static_cast<std::uint32_t>(sblk.size());
    sblk.resize(sblk.size() + cues.size() * 12U, std::byte{0U});

    const auto grain_table_off = static_cast<std::uint32_t>(sblk.size());
    std::vector<std::byte> grain_bytes;
    std::vector<std::byte> tone_bytes;
    for (std::size_t i = 0U; i < cues.size(); ++i)
    {
        const auto g_off = static_cast<std::uint32_t>(grain_bytes.size());
        const auto tone_rel = static_cast<std::uint32_t>(tone_bytes.size());
        const std::size_t tbase = tone_bytes.size();
        tone_bytes.resize(tbase + 24U, std::byte{0U});
        WriteFixtureU32(tone_bytes, tbase + 16U, adpcm_offsets[i]);
        AppendIsoU32(grain_bytes, (1U << 24U) | (tone_rel & 0x00FFFFFFU));
        AppendIsoU32(grain_bytes, 0U);
        const std::size_t snd_pos = sound_table_off + i * 12U;
        WriteFixtureU32(sblk, snd_pos + 4U, 1U);
        WriteFixtureU32(sblk, snd_pos + 8U, g_off);
    }

    sblk.insert(sblk.end(), grain_bytes.begin(), grain_bytes.end());
    const auto samp_table_off = static_cast<std::uint32_t>(sblk.size());
    sblk.insert(sblk.end(), tone_bytes.begin(), tone_bytes.end());

    const auto name_tbl_off = static_cast<std::uint32_t>(sblk.size());
    AppendIsoU32(sblk, 0U);
    AppendIsoU32(sblk, 0U);
    AppendIsoU32(sblk, 16U);
    AppendIsoU32(sblk, 0U);
    for (std::size_t i = 0U; i < cues.size(); ++i)
    {
        const std::size_t rec_pos = sblk.size();
        sblk.resize(rec_pos + 20U, std::byte{0U});
        const std::size_t copy_len = std::min<std::size_t>(cues[i].name.size(), 16U);
        for (std::size_t k = 0U; k < copy_len; ++k)
            sblk[rec_pos + k] = static_cast<std::byte>(cues[i].name[k]);
        WriteFixtureU32(sblk, rec_pos + 16U, static_cast<std::uint32_t>(i));
    }
    const auto name_tbl_end = static_cast<std::uint32_t>(sblk.size());

    WriteFixtureU32(sblk, 0x1CU, sound_table_off);
    WriteFixtureU32(sblk, 0x20U, grain_table_off);
    WriteFixtureU32(sblk, 0x34U, samp_table_off);
    WriteFixtureU32(sblk, 0x38U, name_tbl_off);
    WriteFixtureU32(sblk, 0x3CU, name_tbl_end);

    const auto table_bytes = static_cast<std::uint32_t>(sblk.size());
    const auto payload_bytes = static_cast<std::uint32_t>(payload.size());
    std::vector<std::byte> bnk;
    bnk.reserve(24U + table_bytes + payload_bytes + 32U);
    AppendIsoU32(bnk, 3U);
    AppendIsoU32(bnk, 2U);
    AppendIsoU32(bnk, 24U);
    AppendIsoU32(bnk, table_bytes);
    AppendIsoU32(bnk, 24U + table_bytes);
    AppendIsoU32(bnk, payload_bytes);
    bnk.insert(bnk.end(), sblk.begin(), sblk.end());
    bnk.insert(bnk.end(), payload.begin(), payload.end());
    bnk.resize(bnk.size() + 32U, std::byte{0U});
    return bnk;
}

void TestWave66SandboxSblkCombatBnkAudioAndBvhNpcLos(
    const omega::runtime::RuntimeSettings& settings)
{
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-w66-sandbox-bnk-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(work_dir, dir_ec);
    Check(!dir_ec, "Wave 66 sandbox SBlk .BNK temp directory creates cleanly");
    if (dir_ec)
        return;

    const std::vector<std::byte> col_floor = MakeIsoWalkableFloorCol(40.0F, 0.0F);
    const std::vector<std::byte> vum_visual = MakeIsoVumWithVisualGeometry("WALL.TDX");
    const std::array<IsoHogMember, 2U> cell_members{
        IsoHogMember{.name = "CELLA.VUM", .payload = vum_visual},
        IsoHogMember{.name = "FLOOR.COL", .payload = col_floor},
    };
    const std::vector<std::byte> cell_hog = MakeIsoMultiMemberHog(cell_members, 11U);
    const std::array<IsoHogMember, 1U> data_members{
        IsoHogMember{.name = "CELLA.HOG", .payload = cell_hog},
    };
    const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);

    // POP with 2 NPC records: 0x0801 player start (must be skipped from hostile NPCs) + 1 hostile guard.
    std::vector<std::byte> pop_bytes;
    AppendIsoU32(pop_bytes, 70U);
    AppendIsoText(pop_bytes, "TER:");
    AppendIsoU32(pop_bytes, 1U);
    AppendIsoU32(pop_bytes, 4U);
    AppendIsoU32(pop_bytes, 10U);
    AppendIsoText(pop_bytes, "CELLA.VUM");
    pop_bytes.push_back(std::byte{0U});
    while ((pop_bytes.size() % 4U) != 0U)
        pop_bytes.push_back(std::byte{0U});
    AppendIsoText(pop_bytes, "GOB:");
    AppendIsoText(pop_bytes, "NPC:");
    AppendIsoU32(pop_bytes, 2U);
    auto append_pop_npc = [&](const std::uint32_t id, const std::string_view model,
                              const float x, const float y) {
        const std::size_t rec_start = pop_bytes.size();
        AppendIsoU32(pop_bytes, 12U);
        AppendIsoU32(pop_bytes, id);
        AppendIsoText(pop_bytes, model);
        pop_bytes.push_back(std::byte{0U});
        while (((pop_bytes.size() - rec_start) % 4U) != 0U)
            pop_bytes.push_back(std::byte{0U});
        AppendIsoU32(pop_bytes, 0xFFFFFF00U);
        AppendIsoU32(pop_bytes, 200U);
        AppendIsoU32(pop_bytes, 100U);
        AppendIsoF32(pop_bytes, x);
        AppendIsoF32(pop_bytes, y);
        AppendIsoF32(pop_bytes, 0.0F);
        AppendIsoF32(pop_bytes, 0.0F);
        AppendIsoF32(pop_bytes, 0.0F);
        AppendIsoF32(pop_bytes, 0.0F);
        AppendIsoF32(pop_bytes, 1.0F);
    };
    append_pop_npc(0x0801U, "pc_start.mdl", 10.0F, 10.0F);
    append_pop_npc(0x1001U, "guard_a.mdl", 12.0F, 24.0F);
    AppendIsoText(pop_bytes, "WPN:");
    AppendIsoU32(pop_bytes, 0U);
    AppendIsoText(pop_bytes, "NOD:");
    AppendIsoU32(pop_bytes, 2U);
    auto append_nod = [&](const std::uint32_t id, const float x, const float y,
                          const std::uint32_t neighbor, const std::uint32_t weight) {
        AppendIsoU32(pop_bytes, 12U);
        AppendIsoU32(pop_bytes, id);
        AppendIsoU32(pop_bytes, 0U);
        AppendIsoU32(pop_bytes, 0U);
        AppendIsoF32(pop_bytes, x);
        AppendIsoF32(pop_bytes, y);
        AppendIsoF32(pop_bytes, 0.0F);
        for (int i = 0; i < 6; ++i)
            AppendIsoF32(pop_bytes, 0.0F);
        AppendIsoU32(pop_bytes, 1U);
        AppendIsoU32(pop_bytes, neighbor);
        AppendIsoU32(pop_bytes, weight);
    };
    append_nod(100U, 1.0F, 2.0F, 1U, 50U);
    append_nod(101U, 10.0F, 20.0F, 0U, 75U);
    AppendIsoText(pop_bytes, "GEN:");
    AppendIsoU32(pop_bytes, 0U);
    AppendIsoText(pop_bytes, "BOX:");
    AppendIsoU32(pop_bytes, 1U);

    const std::vector<std::byte> tdx_8x8 = MakeIsoDirect24Tdx8x8();
    const std::array<IsoHogMember, 1U> tex_members{
        IsoHogMember{.name = "WALL.TDX", .payload = tdx_8x8},
    };
    const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
    const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});

    const std::array<SyntheticSandboxSblkCueDef, 4U> sblk_cues{{
        {.name = "G_RIFLE_TEST", .block_count = 5U, .predictor = 1U, .shift = 3U, .nibble_pair = 0x5AU},
        {.name = "G_PISTOL_TEST", .block_count = 6U, .predictor = 2U, .shift = 3U, .nibble_pair = 0x3CU},
        {.name = "G_RIFLE_RELOAD", .block_count = 7U, .predictor = 1U, .shift = 4U, .nibble_pair = 0x69U},
        {.name = "T_FLESH_HIT", .block_count = 5U, .predictor = 3U, .shift = 3U, .nibble_pair = 0x73U},
    }};
    const std::vector<std::byte> weps_bnk = MakeSyntheticSandboxSblkV3Bnk(sblk_cues);

    const std::array<IsoHogMember, 2U> sfx_members{
        IsoHogMember{.name = "VOICE01.VAG", .payload = MakeIsoSyntheticVag(0x00U, 0x31U)},
        IsoHogMember{.name = "VOICE02.VAG", .payload = MakeIsoSyntheticVag(0x02U, 0x52U)},
    };
    const std::vector<std::byte> sfx_hog = MakeIsoMultiMemberHog(sfx_members);

    SyntheticIsoDir iso_root{
        .name = "",
        .files = {
            SyntheticIsoFile{
                .name = "SYSTEM.CNF",
                .payload = IsoBytes(
                    "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
            },
            SyntheticIsoFile{
                .name = "SCUS_972.64",
                .payload = IsoBytes("synthetic boot placeholder"),
            },
        },
        .subdirs = {
            SyntheticIsoDir{
                .name = "GAMEDATA",
                .files = {},
                .subdirs = {
                    SyntheticIsoDir{
                        .name = "SYNSBX01",
                        .files = {
                            SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                            SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                            SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                            SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                            SyntheticIsoFile{.name = "SFX.HOG", .payload = sfx_hog},
                            SyntheticIsoFile{.name = "WEPS.BNK", .payload = weps_bnk},
                        },
                        .subdirs = {},
                    },
                },
            },
        },
    };

    const std::filesystem::path iso_path = work_dir / "synthetic_synsbx01.iso";
    const std::vector<std::byte> iso_bytes = BuildSyntheticIso9660Image(iso_root);
    Check(WriteFixtureBytes(iso_path, iso_bytes),
        "Wave 66 synthetic ISO9660 with WEPS.BNK + SFX.HOG writes cleanly");

    omega::runtime::LaunchOptions start_opts{};
    start_opts.data_root = iso_path;
    start_opts.level_code = "SYNSBX01";
    auto started = omega::runtime::StartContent(start_opts);
    auto cfg = omega::runtime::ParseConfigText("");
    Check(started.has_value() && cfg.has_value(),
        "Wave 66 synthetic ISO mounts SYNSBX01 and config parses cleanly");
    if (started && cfg)
    {
        auto created = Access::CreateSandbox(std::move(*cfg), settings,
            std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
        Check(created.has_value(),
            "Wave 66 --3d-sandbox boots live from synthetic ISO with SBlk v3 WEPS.BNK");
        if (created)
        {
            auto app = std::move(*created);
            const auto gpu_before = Access::HostGpuSnapshot(app);
            const auto snap = app.sandbox_3d_snapshot();
            const auto clip_counts = Access::SandboxAudioClipCounts(app);
            Check(snap.has_value() &&
                      snap->uses_loaded_level_geometry &&
                      snap->uses_loaded_level_audio &&
                      snap->loaded_level_audio_clip_count == 3U &&
                      Access::SandboxCombatPrimaryFireCueName(app) == "G_RIFLE_TEST" &&
                      clip_counts.first == 6U &&
                      clip_counts.second == 9U,
                "Wave 66 --3d-sandbox prefers SBlk v3 WEPS.BNK gunfire/reload/hit over .VAG while preserving exact 6/9 clip budget");
            Check(snap.has_value() &&
                      snap->provisional_pop_npc_spawn_count == 2U &&
                      snap->active_pop_npc_count == 1U,
                "Wave 66 --3d-sandbox excludes 0x0801 player-start NPC from hostile POP NPC spawning");

            constexpr float kDt = 1.0F / 60.0F;
            Check(app.StepSandbox3D({.fire_held = true}, kDt).has_value() &&
                      app.StepSandbox3D({}, kDt).has_value() &&
                      app.StepSandbox3D({}, kDt).has_value(),
                "Wave 66 --3d-sandbox fires WEPS.BNK cue and steps BVH NPC LOS cleanly");
            const auto after_fire = app.sandbox_3d_snapshot();
            Check(after_fire.has_value() && snap.has_value() &&
                      after_fire->player_shots_fired >= 1U &&
                      after_fire->audio_voices_triggered > snap->audio_voices_triggered &&
                      after_fire->audio_nonzero_samples > 0U,
                "Wave 66 --3d-sandbox mixes nonzero audio from SBlk v3 primary fire cue");

            Access::ReleaseDiagnosticScene(app);
            const auto gpu_after = Access::HostGpuSnapshot(app);
            Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                      Access::HostMeshSnapshot(app).reserved_slots == 0U &&
                      gpu_after.textures.resident_slots + 2U ==
                          gpu_before.textures.resident_slots,
                "Wave 66 --3d-sandbox tears down with 0 GPU mesh or texture leaks");
        }
    }

    std::filesystem::remove_all(work_dir, dir_ec);
    Check(!dir_ec, "Wave 66 sandbox SBlk .BNK temp directory cleans up");
}

void TestPhaseBSandboxStringsBriefingAndCustomAgent(
    const omega::runtime::RuntimeSettings& settings)
{
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() /
        ("omega-phaseb-sandbox-" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(work_dir, dir_ec);
    Check(!dir_ec, "Phase B sandbox temp directory creates cleanly");
    if (dir_ec)
        return;

    const std::vector<std::byte> col_floor = MakeIsoWalkableFloorCol(40.0F, 0.0F);
    const std::vector<std::byte> vum_visual = MakeIsoVumWithVisualGeometry("WALL.TDX");
    const std::array<IsoHogMember, 2U> cell_members{
        IsoHogMember{.name = "CELLA.VUM", .payload = vum_visual},
        IsoHogMember{.name = "FLOOR.COL", .payload = col_floor},
    };
    const std::vector<std::byte> cell_hog = MakeIsoMultiMemberHog(cell_members, 11U);
    const std::array<IsoHogMember, 1U> data_members{
        IsoHogMember{.name = "CELLA.HOG", .payload = cell_hog},
    };
    const std::vector<std::byte> data_hog = MakeIsoMultiMemberHog(data_members);

    std::vector<std::byte> pop_bytes;
    AppendIsoU32(pop_bytes, 70U);
    AppendIsoText(pop_bytes, "TER:");
    AppendIsoU32(pop_bytes, 1U);
    AppendIsoU32(pop_bytes, 4U);
    AppendIsoU32(pop_bytes, 10U);
    AppendIsoText(pop_bytes, "CELLA.VUM");
    pop_bytes.push_back(std::byte{0U});
    while ((pop_bytes.size() % 4U) != 0U)
        pop_bytes.push_back(std::byte{0U});
    AppendIsoText(pop_bytes, "GOB:");
    AppendIsoText(pop_bytes, "NPC:");
    AppendIsoU32(pop_bytes, 0U);
    AppendIsoText(pop_bytes, "WPN:");
    AppendIsoU32(pop_bytes, 0U);
    AppendIsoText(pop_bytes, "NOD:");
    AppendIsoU32(pop_bytes, 0U);
    AppendIsoText(pop_bytes, "GEN:");
    AppendIsoU32(pop_bytes, 0U);
    AppendIsoText(pop_bytes, "BOX:");
    AppendIsoU32(pop_bytes, 1U);

    const std::vector<std::byte> tdx_8x8 = MakeIsoDirect24Tdx8x8();
    const std::array<IsoHogMember, 1U> tex_members{
        IsoHogMember{.name = "WALL.TDX", .payload = tdx_8x8},
    };
    const std::vector<std::byte> tex_hog = MakeIsoMultiMemberHog(tex_members);
    const std::vector<std::byte> maptex_hog = MakeIsoMultiMemberHog({});

    auto make_strings_dat =
        [](const std::initializer_list<std::pair<std::string_view, std::string_view>> entries) {
            std::vector<std::byte> out;
            AppendIsoU32(out, static_cast<std::uint32_t>(entries.size()));
            for (const auto& [key, val] : entries)
            {
                const std::size_t key_start = out.size();
                out.resize(key_start + 16U, std::byte{0U});
                const std::size_t klen = std::min<std::size_t>(key.size(), 15U);
                for (std::size_t i = 0U; i < klen; ++i)
                    out[key_start + i] = static_cast<std::byte>(static_cast<unsigned char>(key[i]));
                AppendIsoU32(out, static_cast<std::uint32_t>(val.size() + 1U));
                AppendIsoText(out, val);
                out.push_back(std::byte{0U});
                while ((out.size() % 4U) != 0U)
                    out.push_back(std::byte{0U});
            }
            return out;
        };

    auto push_u8 = [](std::vector<std::byte>& out, const std::uint8_t v) {
        out.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& out, const std::uint16_t v) {
        push_u8(out, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(out, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    auto push_vif = [&](std::vector<std::byte>& out, const std::uint8_t cmd,
                        const std::uint8_t num, const std::uint16_t imm) {
        AppendIsoU32(out, static_cast<std::uint32_t>(imm) |
                              (static_cast<std::uint32_t>(num) << 16U) |
                              (static_cast<std::uint32_t>(cmd) << 24U));
    };
    auto build_skel21 = [&]() {
        std::vector<std::byte> out;
        AppendIsoU32(out, 21U);
        AppendIsoU32(out, 0U);
        AppendIsoU32(out, 0U);
        AppendIsoU32(out, 0U);
        for (std::uint32_t i = 0U; i < 21U; ++i)
        {
            const std::int8_t parent =
                (i == 0U) ? static_cast<std::int8_t>(-1) : static_cast<std::int8_t>(i - 1U);
            push_u8(out, static_cast<std::uint8_t>(parent));
            push_u8(out, static_cast<std::uint8_t>(i));
            push_u8(out, 0U);
            push_u8(out, 0U);
            AppendIsoU32(out, 0U);
            AppendIsoF32(out, 0.0F);
            AppendIsoF32(out, 0.0F);
            AppendIsoF32(out, i == 0U ? 0.0F : 0.12F);
            AppendIsoF32(out, 0.0F);
            AppendIsoF32(out, 0.0F);
            AppendIsoF32(out, 0.0F);
        }
        return out;
    };
    auto build_bon = [&](const float scale_xyz) {
        std::vector<std::byte> out;
        out.reserve(21U * 16U);
        for (std::uint32_t i = 0U; i < 21U; ++i)
        {
            AppendIsoF32(out, scale_xyz);
            AppendIsoF32(out, scale_xyz);
            AppendIsoF32(out, scale_xyz);
            AppendIsoF32(out, 1.0F);
        }
        return out;
    };
    auto build_quad_skm = [&](const std::uint32_t bone_index, const float x0,
                              const float z0, const float z1) {
        const auto to_fp = [](const float v) -> std::int16_t {
            return static_cast<std::int16_t>(std::lround(v * 256.0F));
        };
        const std::array<std::array<std::int16_t, 3U>, 4U> pts{{
            {to_fp(x0), 0, to_fp(z0)},
            {to_fp(x0 + 0.4F), 0, to_fp(z0)},
            {to_fp(x0), 0, to_fp(z1)},
            {to_fp(x0 + 0.4F), 0, to_fp(z1)},
        }};
        const auto vu1_reg = static_cast<std::uint16_t>(133U + bone_index * 7U);
        std::vector<std::byte> chunk;
        push_vif(chunk, 0x6CU, 1U, 117U);
        AppendIsoF32(chunk, 0.0F);
        AppendIsoF32(chunk, 1.0F);
        AppendIsoF32(chunk, -1.0F);
        AppendIsoF32(chunk, 16.0F);
        push_vif(chunk, 0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
        push_u16(chunk, 0U);
        push_u16(chunk, 4U);
        push_u16(chunk, vu1_reg);
        push_u16(chunk, 0U);
        push_u16(chunk, 4U);
        push_u16(chunk, 4U);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);
        push_vif(chunk, 0x05U, 0U, 1U);
        push_vif(chunk, 0x6DU, 8U, 0x4004U);
        for (const auto& pt : pts)
        {
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(pt[0U]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(pt[1U]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(pt[2U]) + 32768));
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U + 256U);
        }
        push_vif(chunk, 0x05U, 0U, 0U);
        push_vif(chunk, 0x6EU, 1U, 80U);
        push_u8(chunk, 0x80U);
        push_u8(chunk, 0x81U);
        push_u8(chunk, 0x02U);
        push_u8(chunk, 0x03U);
        push_vif(chunk, 0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            AppendIsoU32(chunk, 0U);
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

    const std::vector<std::byte> male_skl = IsoBytes(
        "BONENOSCALE\r\nSHAPE_PCBASE\r\n1HARD_DEF_V99-0\r\nMALE.SKEL\r\n"
        "1BOOT_COM_B01-0\r\n_BOOT_COM_BLAC0\r\n"
        "1LEGS_PAN_L01-0\r\n_LEGS_PAN_BROW0\r\n"
        "1HAND1BAR_NONE0\r\n1HAND_BAR1----0\r\n"
        "1HAND2BAR_NONE0\r\n1HAND_BAR1----0\r\n"
        "1NECK_PLA_DEFA0\r\n1NECK_PLA1----0\r\n"
        "1EYE-_PLA_DEFA0\r\n1EYE-_PLA_DEFA0\r\n"
        "1HEAD_PLA_DEFA0\r\n1HEAD_PLA1PC010\r\n"
        "1HAIR_A01_HAIR0\r\n1HAIR_A01_BLAC0\r\n"
        "1SHIR_CRE_U03-0\r\n_SHIR_CRE_BLAC0\r\n\r\n_MAKE_BLA_NONE0\r\n");

    const std::array<IsoHogMember, 1U> skel_members{{
        IsoHogMember{.name = "MALE.SKEL", .payload = build_skel21()},
    }};
    const std::array<IsoHogMember, 10U> manskm_members{{
        IsoHogMember{.name = "PC_JACKED.BON", .payload = build_bon(1.4F)},
        IsoHogMember{.name = "1BOOT_COM_B01-0.SKM", .payload = build_quad_skm(12U, 0.0F, -2.9F, -2.2F)},
        IsoHogMember{.name = "1LEGS_PAN_L01-0.SKM", .payload = build_quad_skm(1U, 0.0F, -2.2F, 0.0F)},
        IsoHogMember{.name = "1HAND1BAR_NONE0.SKM", .payload = build_quad_skm(17U, -0.5F, 0.2F, 0.6F)},
        IsoHogMember{.name = "1HAND2BAR_NONE0.SKM", .payload = build_quad_skm(18U, 0.5F, 0.2F, 0.6F)},
        IsoHogMember{.name = "1NECK_PLA_DEFA0.SKM", .payload = build_quad_skm(9U, 0.0F, 1.5F, 1.8F)},
        IsoHogMember{.name = "1EYE-_PLA_DEFA0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.0F, 2.1F)},
        IsoHogMember{.name = "1HEAD_PLA_DEFA0.SKM", .payload = build_quad_skm(14U, 0.0F, 1.8F, 2.3F)},
        IsoHogMember{.name = "1HAIR_A01_HAIR0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.2F, 2.85F)},
        IsoHogMember{.name = "1SHIR_CRE_U03-0.SKM", .payload = build_quad_skm(5U, 0.0F, 0.0F, 1.5F)},
    }};
    const std::array<IsoHogMember, 12U> mantex_members{{
        IsoHogMember{.name = "1HEAD_PLA1PC010.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "1HEAD_PLA1PC020.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "1NECK_PLA1----0.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "1HAND_BAR1----0.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "1HAIR_A01_BLAC0.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "1EYE-_PLA_DEFA0.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "_EYE-_PLA_BLUE0.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "_MAKE_BLA_NONE0.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "_SHIR_CRE_BLAC0.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "_LEGS_PAN_BROW0.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "_BOOT_COM_BLAC0.TDX", .payload = tdx_8x8},
        IsoHogMember{.name = "1HAIR_A01_BROW0.TDX", .payload = tdx_8x8},
    }};
    const std::vector<std::byte> level_strings = make_strings_dat({
        {"level_name", "Sandbox Proving Grounds"},
        {"level_techname1", "Test Wing Bravo"},
        {"level_techname2", "Lower Hangar"},
        {"level_briefing", "Complete the synthetic tactical traversal drill inside the proving grounds."},
    });

    SyntheticIsoDir iso_root{
        .name = "",
        .files = {
            SyntheticIsoFile{
                .name = "SYSTEM.CNF",
                .payload = IsoBytes(
                    "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
            },
            SyntheticIsoFile{
                .name = "SCUS_972.64",
                .payload = IsoBytes("synthetic boot placeholder"),
            },
        },
        .subdirs = {
            SyntheticIsoDir{
                .name = "GAMEDATA",
                .files = {},
                .subdirs = {
                    SyntheticIsoDir{
                        .name = "FRONTEND",
                        .files = {
                            SyntheticIsoFile{.name = "MALE.SKL", .payload = male_skl},
                            SyntheticIsoFile{.name = "SKEL.HOG", .payload = MakeIsoMultiMemberHog(skel_members)},
                            SyntheticIsoFile{.name = "MANSKM.HOG", .payload = MakeIsoMultiMemberHog(manskm_members)},
                            SyntheticIsoFile{.name = "MANTEX.HOG", .payload = MakeIsoMultiMemberHog(mantex_members)},
                        },
                        .subdirs = {},
                    },
                    SyntheticIsoDir{
                        .name = "SYNSBX02",
                        .files = {
                            SyntheticIsoFile{.name = "DATA.POP", .payload = pop_bytes},
                            SyntheticIsoFile{.name = "DATA.HOG", .payload = data_hog},
                            SyntheticIsoFile{.name = "TEX.HOG", .payload = tex_hog},
                            SyntheticIsoFile{.name = "MAPTEX.HOG", .payload = maptex_hog},
                            SyntheticIsoFile{.name = "STRINGS.DAT", .payload = level_strings},
                        },
                        .subdirs = {},
                    },
                },
            },
        },
    };

    const std::filesystem::path iso_path = work_dir / "synthetic_phaseb_synsbx02.iso";
    Check(WriteFixtureBytes(iso_path, BuildSyntheticIso9660Image(iso_root)),
        "Phase B synthetic sandbox ISO with FRONTEND + STRINGS.DAT writes cleanly");

    omega::runtime::LaunchOptions start_opts{};
    start_opts.data_root = iso_path;
    start_opts.level_code = "SYNSBX02";
    auto started = omega::runtime::StartContent(start_opts);
    auto cfg = omega::runtime::ParseConfigText("");
    Check(started.has_value() && cfg.has_value(),
        "Phase B synthetic sandbox ISO mounts SYNSBX02 cleanly");
    if (started && cfg)
    {
        auto created = Access::CreateSandbox(std::move(*cfg), settings,
            std::move(*started), false,
            omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
        Check(created.has_value(),
            "Phase B --3d-sandbox boots with custom modular agent + STRINGS.DAT briefing");
        if (created)
        {
            auto app = std::move(*created);
            const auto* selected = app.briefing_room_session().selected_scene();
            const auto wrapped = app.briefing_room_session().FormatSelectedSceneBriefingLines(40U, 6U);
            Check(selected != nullptr &&
                      selected->display_label == "Sandbox Proving Grounds" &&
                      selected->location_line == "Test Wing Bravo" &&
                      selected->sublocation_line == "Lower Hangar" &&
                      !wrapped.empty(),
                "Phase B --3d-sandbox enriches BriefingRoomSession from mounted STRINGS.DAT");

            const auto initial_custom = Access::SandboxIsoPlayerCustomAppearanceForTest(app);
            Check(initial_custom.has_value(),
                "Phase B --3d-sandbox boots player actor via LoadCustomAgentBundle");

            omega::content::AgentAppearanceSpec updated{};
            updated.body_shape = omega::content::AgentBodyShape::Muscular;
            updated.face_index = 1U;
            updated.hair_color = 1U;
            updated.eye_color = 1U;
            Access::CommitCustomAgentAppearanceForTest(app, updated);
            Check(app.ApplyPlayerAgentVariantLive(app.active_agent_variant_index()) &&
                      Access::SandboxIsoPlayerCustomAppearanceForTest(app) ==
                          app.active_agent_appearance(),
                "Phase B --3d-sandbox ApplyPlayerAgentVariantLive swaps custom agent appearance cleanly");

            Access::ReleaseDiagnosticScene(app);
            Check(Access::HostMeshSnapshot(app).resident_slots == 0U &&
                      Access::HostMeshSnapshot(app).reserved_slots == 0U,
                "Phase B --3d-sandbox tears down with 0 GPU mesh leaks");
        }
    }

    std::filesystem::remove_all(work_dir, dir_ec);
    Check(!dir_ec, "Phase B sandbox temp directory cleans up");
}
} // namespace

int main(int argc, char** argv)
{
    const std::string_view group = argc == 2 ? argv[1] : "";
    if (argc > 2 || (argc == 2 && group != "--standard" && group != "--material-limits"))
        return 2;
    TestCliFlagGating();
    TestLevelAudioPreview();
    Check(Access::TestLocalModelCounts(),
        "local model counts reuse complete results only for the matching level and mount");
    TestSandboxStartView();
    TestBoxProjectedVerticalWallUvs();

    auto base_config = omega::runtime::ParseConfigText("");
    Check(base_config.has_value(), "empty runtime configuration parses");
    if (!base_config)
        return 1;
    auto resolved_settings = omega::runtime::ResolveRuntimeSettings(*base_config);
    Check(resolved_settings.has_value(), "runtime settings resolve");
    if (!resolved_settings)
        return 1;
    const omega::runtime::RuntimeSettings settings = *resolved_settings;

    if (group != "--standard")
    {
        TestMaterialResidencyLimits(settings);
        if (group == "--material-limits")
            return failures == 0 ? 0 : 1;
    }

    TestCreateRejectsRetailRequired(settings);
    TestCreateRejectsCanonicalOverlap(settings);
    TestFixedCaptureStep(settings);
    TestSyntheticSandboxLifecycle(settings);
    TestSandboxActorFacing(settings);
    TestLoadedLevelAndAdopt(settings);
    TestTightPoolRollback(settings);
    TestCookedPackageBoot(settings);
    TestCookedOversizedAudioFallback(settings);
    TestCookedEmptySceneRejected(settings);
    TestCookedZeroMeshSceneRejected(settings);
    TestSpatialBvhCameraWallClipAndSmartSpawn(settings);
    TestCookedPackageHotReloadAndCorruptPreservation(settings);
    TestSandboxCampaignProgressWideDb(settings);
    TestSandboxCampaignProgressNarrowDbFailSoft(settings);
    TestSpatialBvhCloseWallCameraNeverPushesBehind(settings);
    TestStealthAuditoryAlertAndThrowableBallistics(settings);
    TestLiveAudioMixStreamAttachEnqueueAndDetach(settings);
    TestMissionGraphCheckpointsAndTacticalClearColor(settings);
    TestLiveCoopUdpMultiplayerSandbox(settings);
    TestResearchFacilityManifestCoverAndCheckpoints(settings);
    TestInputProfileFileAutoLoadAndFailSoft(settings);
    TestWave9RegressionsTriggerReentryCrossFloorCoverAndSurviveNeutralize(settings);
    TestTacticalCrouchAimBlendingAndCheckpoints(settings);
    TestCookedAnimationClipsBootHotReloadAndFallback(settings);
    TestLiveTwoInstanceCoopEventsAndMissionConvergence(settings);
    TestLiveF3TelemetryHudOverlay(settings);
    TestLiveBriefingRoomAndInteractiveControlsEditor(settings);
    TestPcControlsModal(settings);
    TestBufferedPcPressEdges(settings);
    TestSandboxGamepadAxes(settings);
    TestRemoteThrowableDetonationDoesNotEcho(settings);
    TestSyntheticIsoAndCookedLevelLiveAssets(settings);
    TestWave13AllCellBatchingAndPsmct32IsoTextures(settings);
    TestWave14RawIsoDialogueAudioGuardAndVumMaterialRendering(settings);
    TestWave15JumpVertexLightingAndHighCapacityVum(settings);
    TestWave16MouseLookPopNpcsAndGsAlpha(settings);
    TestWave17LevelSwitcherAudioAndStancePolish(settings);
    TestWave18AtmosphereBriefingAndCombatFeel(settings);
    TestWave40SandboxCoopWeaponSlotSync(settings);
    TestWave56SandboxSpatialSndOcclusionAndMovieSubtitlesParity(settings);
    TestWave57SandboxThrowableBounceCueParity(settings);
    TestWave58SandboxPauseDossierAndNpcReloadParity(settings);
    TestWave59SandboxNpcPoseBucketsGunCurvesAndCameraSpatialParity(settings);
    TestWave62SandboxBindPoseCrouchGuardAndHudParity(settings);
    TestWave63SandboxWeaponAudioDryFireAndCoopPoseParity(settings);
    TestWave64SandboxCrouchCueAndExactClipBudget(settings);
    TestWave66SandboxSblkCombatBnkAudioAndBvhNpcLos(settings);
    TestPhaseBSandboxStringsBriefingAndCustomAgent(settings);

    if (failures != 0)
    {
        std::cerr << failures << " omega_3d_sandbox_app_tests check(s) failed\n";
        return 1;
    }
    std::cout << "omega_3d_sandbox_app_tests: all checks passed\n";
    return 0;
}
