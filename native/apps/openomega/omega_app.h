#pragma once

#include "boot_sequence.h"
#include "briefing_controls_panel.h"
#include "create_agent_framing.h"
#include "front_end.h"
#include "level_audio_preview.h"
#include "level_browser_view.h"
#include "level_scene_framing.h"
#include "mounted_camera_geometry.h"
#include "mounted_draw_budget.h"
#include "pop_level_objects.h"
#include "native_persistence.h"
#include "opening_movie_audio_clock.h"
#include "opening_movie_audio_fault.h"
#include "pc_agent_menu.h"
#include "pc_controls_view.h"
#include "pc_debrief_view.h"
#include "pc_movie_browser.h"
#include "pc_mp_lobby_view.h"
#include "pc_pause_menu_view.h"
#include "pc_save_slots_view.h"
#include "run_capture.h"
#include "sandbox_checkpoint.h"
#include "sdl_audio_service.h"
#include "sdl_gpu_host.h"
#include "agent_name.h"
#include "creation_start.h"
#include "sdl_input_service.h"
#include "sdl_platform_service.h"
#include "tactical_gameplay_session.h"
#include "tactical_mission_world.h"
#include "vanilla_fnt_text_renderer.h"
#include "waypoint_transition.h"

#include "omega/content/agent_appearance.h"
#include "omega/content/front_end_screen_bundle.h"
#include "omega/content/game_data_service.h"
#include "omega/content/model_member_source.h"
#include "omega/frontend_presentation/retail_front_end_nav.h"
#include "omega/content/actor_pose_blend.h"
#include "omega/gameplay/character_controller.h"
#include "omega/gameplay/combat.h"
#include "omega/gameplay/combat_audio_cues.h"
#include "omega/gameplay/debrief_objectives.h"
#include "omega/gameplay/diagnostic_mission_lifecycle.h"
#include "omega/gameplay/diagnostic_proximity_trigger.h"
#include "omega/gameplay/diagnostic_target_fire.h"
#include "omega/gameplay/inventory_loadout.h"
#include "omega/gameplay/mission_graph.h"
#include "omega/gameplay/npc_ai.h"
#include "omega/gameplay/spatial_bvh.h"
#include "omega/gameplay/stealth_cover.h"
#include "omega/multiplayer/mp_coop_events.h"
#include "omega/multiplayer/mp_sandbox_sync.h"
#include "omega/multiplayer_net/mp_session_runner.h"
#include "omega/persistence/pc_save_slot_store.h"
#include "omega/profiles/campaign_progress.h"
#include "omega/retail/pop_game_objects_decoder.h"
#include "omega/runtime/animated_actor_mesh.h"
#include "omega/runtime/asset_service.h"
#include "omega/runtime/audio_mix_stream.h"
#include "omega/runtime/audio_mixer.h"
#include "omega/runtime/canonical_level_viewer.h"
#include "omega/runtime/config_service.h"
#include "omega/runtime/content_startup.h"
#include "omega/runtime/cooked_asset_cache.h"
#include "omega/runtime/cooked_sandbox_loader.h"
#include "omega/runtime/frame_scheduler.h"
#include "omega/runtime/frame_time_tracker.h"
#include "omega/runtime/free_fly_camera.h"
#include "omega/runtime/front_end_presentation_gate.h"
#include "omega/runtime/input_bindings.h"
#include "omega/runtime/input_tracker.h"
#include "omega/runtime/job_service.h"
#include "omega/runtime/launch_options.h"
#include "omega/runtime/log_service.h"
#include "omega/runtime/render_draw_list.h"
#include "omega/runtime/render_frame_packet.h"
#include "omega/runtime/render_mesh_draw_list.h"
#include "omega/runtime/subtitle_queue.h"
#include "omega/runtime/render_texture.h"
#include "omega/runtime/runtime_settings.h"
#include "omega/runtime/scene_transform.h"
#include "omega/simulation/simulation_world.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::app
{
class OpeningMoviePlayback;

namespace detail
{
struct OmegaAppTestAccess;
}

enum class OmegaAppStartMode : std::uint8_t
{
    CurrentFrontEnd = 0U,
    ProjectDiagnosticPlay = 1U,
};

// Offline inspection has its own free camera and leaves the diagnostic scene paused.
enum class Sandbox3DViewMode : std::uint8_t
{
    Diagnostics,
    LevelInfo,
    Scenery,
};

// Per-step developer control input for the project-authored --3d-sandbox mode.
struct Sandbox3DInput
{
    float move_forward = 0.0F;
    float move_strafe = 0.0F;
    float camera_vertical = 0.0F;
    float yaw_delta = 0.0F;
    float pitch_delta = 0.0F;
    bool fire_held = false;
    bool toggle_camera_mode = false;
    bool reload_pressed = false;
    bool throw_pressed = false;
    bool toggle_cover_pressed = false;
    std::optional<gameplay::LoadoutSlot> select_slot{};
    bool jump_pressed = false;
    float mouse_delta_x = 0.0F;
    float mouse_delta_y = 0.0F;
    bool toggle_mouse_look_capture = false;
    bool release_mouse_look_capture = false;
    bool sprint_held = false;
    bool crouch_held = false;
    bool aim_held = false;
};

// Owned diagnostic snapshot of the project-authored --3d-sandbox simulation.
struct Sandbox3DSnapshot
{
    Sandbox3DCameraMode camera_mode = Sandbox3DCameraMode::ThirdPersonFollow;
    runtime::FreeFlyPose free_fly_pose{};
    float player_yaw = 0.0F;
    gameplay::CharacterState player_state{};
    gameplay::HealthState player_health{};
    gameplay::WeaponState player_weapon{};
    gameplay::LoadoutSlot active_loadout_slot = gameplay::LoadoutSlot::Primary;
    std::uint16_t active_weapon_item_id = 0U;
    std::uint16_t active_magazine_ammo = 0U;
    std::uint16_t active_reserve_ammo = 0U;
    std::uint32_t blocked_empty_shots = 0U;
    std::uint32_t reload_count = 0U;
    bool mission_graph_active = false;
    std::array<gameplay::MissionObjectiveState, 3U> objective_states{};
    std::uint32_t mission_graph_phase = 1U;
    std::uint32_t mission_graph_total_phases = 2U;
    std::uint32_t mission_graph_node_count = 0U;
    std::uint32_t mission_graph_completed_required = 0U;
    std::uint32_t mission_graph_total_required = 2U;
    std::uint32_t mission_graph_checkpoint_mask = 0U;
    bool mission_graph_bonus_completed = false;
    gameplay::MissionOutcome mission_outcome = gameplay::MissionOutcome::InProgress;
    gameplay::MissionFailureReason mission_failure_reason =
        gameplay::MissionFailureReason::None;
    bool checkpoint_saved = false;
    std::uint32_t checkpoint_capture_count = 0U;
    std::uint32_t checkpoint_restore_count = 0U;
    std::uint32_t total_triggers = 0U;
    std::uint32_t fired_triggers = 0U;
    std::uint32_t npc_count = 0U;
    std::uint32_t alive_npc_count = 0U;
    std::uint32_t alerted_or_chasing_npc_count = 0U;
    std::uint32_t player_shots_fired = 0U;
    std::uint32_t player_hits_landed = 0U;
    std::uint32_t npc_shots_fired = 0U;
    std::uint32_t level_mesh_count = 0U;
    std::size_t collision_triangle_count = 0U;
    bool bvh_active = false;
    std::size_t bvh_node_count = 0U;
    asset::Float3IR active_camera_eye{};
    bool follow_camera_clipped = false;
    float follow_pitch_offset = 0.0F;
    bool mouse_look_captured = false;
    bool player_crouching = false;
    bool player_sprinting = false;
    bool player_aiming = false;
    float camera_stance_height_offset = 0.0F;
    float camera_sprint_distance_offset = 0.0F;
    float camera_air_height_offset = 0.0F;
    float camera_aim_blend = 0.0F;
    bool uses_loaded_level_geometry = false;
    bool uses_cooked_package_geometry = false;
    bool uses_scene_manifest = false;
    bool uses_manifest_objectives = false;
    Sandbox3DViewMode view_mode = Sandbox3DViewMode::Diagnostics;
    bool level_details_open = false;
    bool level_browser_open = false;
    bool common_models_selected = false;
    bool model_inventory_available = false;
    std::uint32_t model_inventory_candidates = 0U;
    std::size_t cover_segment_count = 0U;
    bool player_in_cover = false;
    std::optional<gameplay::CoverHeight> active_cover_height{};
    std::uint32_t cover_blocked_shots = 0U;
    bool environment_textured = false;
    bool hud_active = false;
    std::uint64_t hud_update_count = 0U;
    std::string hud_text{};
    bool telemetry_hud_enabled = false;
    std::string telemetry_hud_summary{};
    bool input_profile_conflict_free = false;
    bool input_profile_loaded_from_file = false;
    std::uint32_t audio_active_voices = 0U;
    std::uint32_t audio_voices_triggered = 0U;
    std::uint64_t audio_mixed_frames = 0U;
    std::uint64_t audio_nonzero_samples = 0U;
    std::uint32_t audio_jump_cues_triggered = 0U;
    std::uint32_t audio_land_cues_triggered = 0U;
    std::uint32_t audio_footstep_cues_triggered = 0U;
    std::uint32_t audio_hit_cues_triggered = 0U;
    std::uint32_t audio_weapon_switch_cues_triggered = 0U;
    std::uint32_t audio_dry_fire_cues_triggered = 0U;
    std::uint32_t audio_crouch_cues_triggered = 0U;
    bool uses_cooked_audio_clip = false;
    bool realtime_audio_attached = false;
    std::uint64_t realtime_audio_enqueued = 0U;
    std::uint64_t realtime_audio_commands_processed = 0U;
    std::uint64_t realtime_audio_frames_pulled = 0U;
    runtime::CookedGenerationId cooked_cache_generation = 0U;
    std::uint32_t cooked_reload_count = 0U;
    std::uint32_t campaign_progress_saves = 0U;
    bool skinned_actors_active = false;
    float player_anim_time = 0.0F;
    float player_walk_blend = 0.0F;
    float player_crouch_blend = 0.0F;
    float player_aim_blend = 0.0F;
    bool uses_cooked_animation_clips = false;
    std::uint32_t cooked_animation_clip_count = 0U;
    asset::Float3IR player_skinned_sample_vertex{};
    std::uint64_t actor_skin_uploads = 0U;
    bool npc_alert_mesh_active = false;
    std::uint32_t stealth_noise_alerts_triggered = 0U;
    std::size_t active_projectile_count = 0U;
    std::uint32_t projectiles_spawned = 0U;
    std::uint32_t projectile_bounces = 0U;
    std::uint32_t projectile_detonations = 0U;
    std::uint32_t projectile_splash_hits = 0U;
    std::uint32_t active_tracer_count = 0U;
    std::uint32_t tracers_spawned = 0U;
    bool mp_session_active = false;
    bool mp_is_host = false;
    std::uint16_t mp_bound_port = 0U;
    std::string mp_local_player_name{};
    std::size_t mp_remote_peer_count = 0U;
    std::size_t mp_remote_peers_with_pose = 0U;
    std::array<asset::Float3IR, 3U> mp_remote_peer_positions{};
    std::uint64_t mp_pose_packets_sent = 0U;
    std::uint64_t mp_pose_packets_received = 0U;
    std::uint64_t mp_coop_events_sent = 0U;
    std::uint64_t mp_coop_events_received = 0U;
    std::uint32_t mp_shared_objective_mask = 0U;
    std::uint32_t mp_coop_objective_syncs = 0U;
    std::uint32_t mp_remote_projectiles_spawned = 0U;
    std::uint32_t mp_remote_npc_hits_applied = 0U;
    bool uses_loaded_level_texture = false;
    std::uint32_t loaded_level_texture_width = 0U;
    std::uint32_t loaded_level_texture_height = 0U;
    std::uint32_t loaded_level_cell_count = 0U;
    std::uint32_t loaded_level_rendered_cell_count = 0U;
    std::uint32_t loaded_level_shared_cell_count = 0U;
    std::uint32_t loaded_level_texture_count = 0U;
    std::uint32_t requested_texture_count = 0U;
    std::uint32_t mip_texture_count = 0U;
    std::uint32_t mip_level_count = 0U;
    std::uint64_t mip_logical_bytes = 0U;
    std::uint32_t mip_omitted_count = 0U;
    std::uint32_t fallback_visual_mesh_count = 0U;
    bool uses_loaded_level_audio = false;
    std::uint32_t loaded_level_audio_clip_count = 0U;
    std::uint32_t mounted_audio_examined = 0U;
    std::uint32_t mounted_audio_decoded = 0U;
    std::uint32_t mounted_audio_eligible = 0U;
    bool mounted_audio_truncated = false;
    bool mounted_audio_read_failed = false;
    std::uint32_t provisional_visual_mesh_count = 0U;
    std::uint32_t provisional_visual_decoded_cells = 0U;
    std::uint32_t provisional_visual_total_cells = 0U;
    bool uses_provisional_vum_visual_meshes = false;
    bool uses_vum_vertex_lighting = false;
    std::uint32_t provisional_pop_npc_spawn_count = 0U;
    std::uint32_t provisional_pop_nav_node_count = 0U;
    std::uint32_t active_pop_npc_count = 0U;
    std::uint32_t active_pop_patrol_waypoint_count = 0U;
    std::string active_level_code{};
    std::uint32_t active_level_index = 0U;
    std::uint32_t available_level_count = 0U;
    std::uint32_t level_switch_count = 0U;
    std::uint64_t completed_steps = 0U;
};

// Non-hot-reloadable native composition root. It is the sole owner of service lifetimes; SDL and
// service dependencies receive only non-owning references whose lifetime is guaranteed here.
class OmegaApp final
{
public:
    // [game/main thread, startup] Creates services in dependency order and the SDL/GPU host last.
    [[nodiscard]] static std::expected<OmegaApp, std::string> Create(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content, NativePersistence native_persistence,
        bool debug_device, runtime::FrontEndPresentationMode presentation_mode,
        std::optional<std::filesystem::path> opening_movie_path = std::nullopt,
        bool canonical_level_view = false, bool sandbox_3d = false,
        std::optional<runtime::CookedSandboxScene> cooked_sandbox_scene = std::nullopt,
        std::optional<std::filesystem::path> cooked_sandbox_path = std::nullopt,
        std::optional<std::uint16_t> mp_host_port = std::nullopt,
        std::optional<runtime::LaunchMpJoinTarget> mp_join_target = std::nullopt,
        std::optional<std::filesystem::path> input_profile_path = std::nullopt,
        std::optional<std::string> mp_player_name = std::nullopt,
        SdlGpuPresentationMode gpu_presentation_mode =
            SdlGpuPresentationMode::Windowed);
    [[nodiscard]] static std::expected<OmegaApp, std::string> Create(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content, NativePersistence native_persistence,
        bool debug_device, runtime::FrontEndPresentationMode presentation_mode,
        asset::OpeningMovieSource opening_movie_source,
        bool canonical_level_view = false, bool sandbox_3d = false,
        std::optional<runtime::CookedSandboxScene> cooked_sandbox_scene = std::nullopt,
        std::optional<std::filesystem::path> cooked_sandbox_path = std::nullopt,
        std::optional<std::uint16_t> mp_host_port = std::nullopt,
        std::optional<runtime::LaunchMpJoinTarget> mp_join_target = std::nullopt,
        std::optional<std::filesystem::path> input_profile_path = std::nullopt,
        std::optional<std::string> mp_player_name = std::nullopt,
        SdlGpuPresentationMode gpu_presentation_mode =
            SdlGpuPresentationMode::Windowed);

    // [game/main thread, after all worker clients have stopped]
    ~OmegaApp() noexcept;
    OmegaApp(OmegaApp&&) noexcept;
    OmegaApp& operator=(OmegaApp&&) noexcept = delete;
    OmegaApp(const OmegaApp&) = delete;
    OmegaApp& operator=(const OmegaApp&) = delete;

    // [game/main/render thread] screenshot_frame, when positive, writes one
    // headless BMP of the frame at that 1-based rendered index to the platform
    // screenshots directory, using the same capture path as the interactive
    // screenshot key. A non-positive value disables headless capture. start_mode
    // is an explicit, launch-local request; the default preserves the current
    // front-end and performs no startup transition. fixed_capture_step opts
    // into one configured simulation step per offline 3D screenshot frame.
    [[nodiscard]] std::expected<RunResult, std::string> Run(
        int frame_limit, int screenshot_frame = -1,
        OmegaAppStartMode start_mode = OmegaAppStartMode::CurrentFrontEnd,
        bool fixed_capture_step = false);

    // [game/main/render thread] Runs one finite diagnostic capture. Pre-loop validation and
    // backing-allocation failures return unexpected without mutating app services; operational
    // failures after loop entry are owned by the returned outcome and are not rolled back.
    [[nodiscard]] std::expected<RunCaptureOutcome, std::string> RunWithCapture(
        int frame_limit);
    [[nodiscard]] std::string_view driver_name() const noexcept;
    [[nodiscard]] bool headless() const noexcept;
    // [game/main thread; no concurrent use] Formats one bounded single-line JSON
    // object summarizing run, GPU residency/draw, screenshot, and camera/player
    // diagnostics. Never emits host paths, user directories, or raw retail strings.
    [[nodiscard]] std::string BuildDiagnosticSummaryJson(const RunResult& run) const;
    [[nodiscard]] std::string_view audio_driver_name() const noexcept;
    [[nodiscard]] int audio_sample_rate() const noexcept;
    [[nodiscard]] int audio_channel_count() const noexcept;
    // [game/main thread; no concurrent use] Owned session value selected from
    // the bounded front-end model. Null means no explicit selection has occurred.
    [[nodiscard]] std::optional<profiles::ProfileId> active_profile_id() const noexcept;
    [[nodiscard]] std::optional<profiles::CharacterId> active_character_id() const noexcept;
    // [game/main thread; no concurrent use] Returns an owned snapshot of the launch-local
    // project diagnostic target/fire reducer state for exact capture/replay validation.
    [[nodiscard]] gameplay::DiagnosticTargetFireState
    diagnostic_target_fire_state() const noexcept;
    // [game/main thread; no concurrent use] Owned launch-local diagnostic
    // mission snapshots used only for exact native capture/replay validation.
    [[nodiscard]] gameplay::DiagnosticMissionLifecycleState
    diagnostic_mission_lifecycle_state() const noexcept;
    [[nodiscard]] gameplay::DiagnosticProximityTriggerState
    diagnostic_proximity_trigger_state() const noexcept;
    [[nodiscard]] std::optional<simulation::Position3>
    diagnostic_actor_position() const noexcept;
    [[nodiscard]] FrontEndState front_end_state() const noexcept;

    // [game/main thread; no concurrent use] Developer-only canonical level viewer
    // state and controls. Always inactive under RetailRequired and whenever no
    // canonical level viewer session was requested.
    [[nodiscard]] bool canonical_level_viewer_active() const noexcept;
    [[nodiscard]] std::optional<runtime::CanonicalLevelViewerAccounting>
    canonical_level_viewer_accounting() const noexcept;
    [[nodiscard]] std::optional<runtime::CanonicalLevelViewerCameraControl>
    canonical_level_viewer_camera_control() const noexcept;
    // [game/main/render thread; no concurrent use] Transactionally builds and
    // uploads the target canonical render page completely before swapping and
    // releasing the prior page. On failure the prior page stays resident with
    // zero leaked GPU handles.
    [[nodiscard]] std::expected<void, std::string> SelectCanonicalLevelPage(
        std::size_t page_index);
    [[nodiscard]] std::expected<std::size_t, std::string> StepCanonicalLevelPage(
        std::ptrdiff_t delta);
    // [game/main/render thread; no concurrent use] Allocation-free per-frame
    // developer camera update for the active canonical level page.
    [[nodiscard]] std::expected<void, std::string>
    ApplyCanonicalLevelViewerCameraDelta(
        const runtime::CanonicalLevelViewerCameraDelta& delta);

    // [game/main thread; no concurrent use] Project-authored developer-only
    // --3d-sandbox inspection and controls. Always inactive under RetailRequired
    // and whenever --3d-sandbox was not requested.
    [[nodiscard]] bool sandbox_3d_active() const noexcept;
    // [game/main thread; no concurrent use] True while non-sandbox mounted level play
    // publishes a textured VUM+TDX level scene (outside --3d-sandbox and --canonical-level-view).
    [[nodiscard]] bool textured_level_scene_active() const noexcept;
    // [any thread; reentrant] Pure accessibility HUD scaling (clamped cleanly inside
    // [0, kNormalizedRenderExtent]) and edge-latched hold/toggle reducer.
    [[nodiscard]] static constexpr runtime::RenderTargetRectQ16 ScaleAccessibilityHudRect(
        const runtime::RenderTargetRectQ16 rect,
        const std::uint32_t ui_scale_percent) noexcept
    {
        if (ui_scale_percent <= runtime::kDefaultAccessibilityUiScalePercent)
            return rect;
        const std::uint32_t clamped_scale =
            ui_scale_percent > runtime::kMaxAccessibilityUiScalePercent
                ? runtime::kMaxAccessibilityUiScalePercent
                : ui_scale_percent;
        const auto scale_extent = [clamped_scale](const std::uint32_t origin,
                                                  const std::uint32_t end) noexcept -> std::uint32_t {
            if (end <= origin)
            {
                return end > runtime::kNormalizedRenderExtent
                    ? runtime::kNormalizedRenderExtent
                    : end;
            }
            const std::uint64_t extent = static_cast<std::uint64_t>(end - origin);
            const std::uint64_t scaled = (extent * clamped_scale) / 100ULL;
            const std::uint64_t next = static_cast<std::uint64_t>(origin) + scaled;
            return static_cast<std::uint32_t>(
                next > runtime::kNormalizedRenderExtent
                    ? runtime::kNormalizedRenderExtent
                    : next);
        };
        return runtime::RenderTargetRectQ16{
            .left = rect.left,
            .top = rect.top,
            .right = scale_extent(rect.left, rect.right),
            .bottom = scale_extent(rect.top, rect.bottom),
        };
    }

    [[nodiscard]] static constexpr bool ApplyAccessibilityToggleLatch(
        const bool toggle_enabled, const bool raw_held,
        bool& was_held, bool& latched) noexcept
    {
        if (!toggle_enabled)
        {
            was_held = raw_held;
            latched = false;
            return raw_held;
        }
        if (raw_held && !was_held)
            latched = !latched;
        was_held = raw_held;
        return latched;
    }
    [[nodiscard]] std::optional<Sandbox3DSnapshot> sandbox_3d_snapshot() const noexcept;
    [[nodiscard]] std::expected<void, std::string> SetSandbox3DCameraMode(
        Sandbox3DCameraMode mode);
    [[nodiscard]] std::expected<Sandbox3DCameraMode, std::string>
    ToggleSandbox3DCameraMode();
    [[nodiscard]] std::expected<void, std::string> StepSandbox3D(
        const Sandbox3DInput& input, float dt);
    // [game/main/render thread; no concurrent use] Captures an in-memory
    // transactional checkpoint (MissionGraphRuntime snapshot + player/NPC/
    // trigger/loadout state) for the active --3d-sandbox session (F6).
    [[nodiscard]] std::expected<void, std::string> CaptureSandbox3DCheckpoint();
    // [game/main/render thread; no concurrent use] Fail-closed transactional
    // restore of the last captured --3d-sandbox checkpoint (F7). Validates and
    // restores MissionGraphRuntime before mutating any sandbox state.
    [[nodiscard]] std::expected<void, std::string> RestoreSandbox3DCheckpoint();
    // [game/main/render thread; no concurrent use] Transactionally reloads the
    // active --cooked-package OOCOOK01 file through CookedAssetCache::PublishFile,
    // swapping the live 3D sandbox presentation only on full success and leaving
    // the active scene untouched on corruption or error.
    [[nodiscard]] std::expected<runtime::CookedGenerationId, std::string>
    ReloadCookedSandboxPackage();
    // [game/main/render thread; no concurrent use] Transactionally loads, stages,
    // and uploads the requested mounted-content level before swapping out the
    // live --3d-sandbox presentation and releasing prior GPU/audio/asset state.
    // On any failure the active level remains intact with zero leaked GPU slots.
    [[nodiscard]] std::expected<std::string, std::string> SwitchSandbox3DLevel(
        std::string_view level_code);
    // [game/main/render thread; no concurrent use] Cycles through the sorted
    // complete level catalog exposed by the mounted GameDataService (F8/F9) with
    // overflow-safe wraparound, delegating to SwitchSandbox3DLevel.
    [[nodiscard]] std::expected<std::string, std::string> CycleSandbox3DLevel(
        int step_delta);
    // [game/main thread; no concurrent use] Reports whether an optional
    // platform-local or explicit input_bindings.cfg profile was loaded into
    // SdlInputService on startup, and returns the active validated profile.
    [[nodiscard]] bool input_profile_loaded_from_file() const noexcept;
    [[nodiscard]] runtime::InputBindingProfile active_input_binding_profile() const noexcept;
    [[nodiscard]] const runtime::AccessibilitySettings&
    active_accessibility_settings() const noexcept
    {
        return accessibility_settings_;
    }
    [[nodiscard]] const runtime::GraphicsSettings&
    active_graphics_settings() const noexcept
    {
        return graphics_settings_;
    }
    [[nodiscard]] static constexpr std::uint32_t NormalizePackedAgentVariant(
        const std::uint32_t packed) noexcept
    {
        const std::uint32_t body =
            content::UnpackAgentBodyVariant(packed) % content::kMaxAgentBodyVariants;
        const std::uint32_t head =
            content::UnpackAgentHeadVariant(packed) % content::kMaxAgentHeadVariants;
        return content::PackAgentVariant(body, head);
    }
    [[nodiscard]] static constexpr std::uint32_t StepPackedAgentBodyVariant(
        const std::uint32_t packed, const int delta) noexcept
    {
        const std::uint32_t head =
            content::UnpackAgentHeadVariant(packed) % content::kMaxAgentHeadVariants;
        const std::uint32_t cur_body =
            content::UnpackAgentBodyVariant(packed) % content::kMaxAgentBodyVariants;
        constexpr int kMod = static_cast<int>(content::kMaxAgentBodyVariants);
        const int stepped = ((static_cast<int>(cur_body) + (delta % kMod)) + kMod) % kMod;
        return content::PackAgentVariant(static_cast<std::uint32_t>(stepped), head);
    }
    [[nodiscard]] static constexpr std::uint32_t StepPackedAgentHeadVariant(
        const std::uint32_t packed, const int delta) noexcept
    {
        const std::uint32_t body =
            content::UnpackAgentBodyVariant(packed) % content::kMaxAgentBodyVariants;
        const std::uint32_t cur_head =
            content::UnpackAgentHeadVariant(packed) % content::kMaxAgentHeadVariants;
        constexpr int kMod = static_cast<int>(content::kMaxAgentHeadVariants);
        const int stepped = ((static_cast<int>(cur_head) + (delta % kMod)) + kMod) % kMod;
        return content::PackAgentVariant(body, static_cast<std::uint32_t>(stepped));
    }
    [[nodiscard]] static constexpr std::uint32_t StepPackedAgentRandomVariant(
        const std::uint32_t packed, const bool reverse = false) noexcept
    {
        const auto body = StepPackedAgentBodyVariant(packed, reverse ? -5 : 5);
        return StepPackedAgentHeadVariant(body, reverse ? -7 : 7);
    }
    [[nodiscard]] static constexpr std::optional<std::uint32_t>
    CycleCreateAgentControlIdentifier(
        const std::uint32_t packed, const std::string_view identifier,
        const int direction = 1) noexcept
    {
        if (direction != -1 && direction != 1)
            return std::nullopt;
        const auto contains_ci = [](const std::string_view hay,
                                    const std::string_view needle) constexpr noexcept -> bool {
            if (needle.empty() || hay.size() < needle.size())
                return false;
            const auto lower = [](const char c) constexpr noexcept -> unsigned char {
                const auto u = static_cast<unsigned char>(c);
                return (u >= 'A' && u <= 'Z') ? static_cast<unsigned char>(u + 32U) : u;
            };
            for (std::size_t i = 0U; i + needle.size() <= hay.size(); ++i)
            {
                bool ok = true;
                for (std::size_t j = 0U; j < needle.size(); ++j)
                {
                    if (lower(hay[i + j]) != lower(needle[j]))
                    {
                        ok = false;
                        break;
                    }
                }
                if (ok)
                    return true;
            }
            return false;
        };
        if (contains_ci(identifier, "gender"))
        {
            // This row selects between the two creation presets. A shared
            // model has no preset identity, so start at the first one.
            const auto body = content::UnpackAgentBodyVariant(packed);
            const auto head = content::UnpackAgentHeadVariant(packed) %
                content::kMaxAgentHeadVariants;
            return content::PackAgentVariant(body == 0U ? 1U : 0U, head);
        }
        if (contains_ci(identifier, "head") || contains_ci(identifier, "hair") ||
            contains_ci(identifier, "face") || contains_ci(identifier, "goggles"))
        {
            return StepPackedAgentHeadVariant(packed, direction);
        }
        if (contains_ci(identifier, "body") || contains_ci(identifier, "suit") ||
            contains_ci(identifier, "armor") || contains_ci(identifier, "gear") ||
            contains_ci(identifier, "style") || contains_ci(identifier, "model"))
        {
            return StepPackedAgentBodyVariant(packed, direction);
        }
        if (contains_ci(identifier, "random"))
        {
            return StepPackedAgentRandomVariant(packed, direction < 0);
        }
        return std::nullopt;
    }
    [[nodiscard]] static constexpr std::optional<std::uint32_t>
    ParsePackedAgentVariantSpec(std::string_view spec) noexcept
    {
        while (!spec.empty() && (spec.front() == ' ' || spec.front() == '\t'))
            spec.remove_prefix(1U);
        while (!spec.empty() && (spec.back() == ' ' || spec.back() == '\t'))
            spec.remove_suffix(1U);
        if (spec.empty() || spec.size() > 16U)
            return std::nullopt;
        const auto parse_u32 = [](const std::string_view part) constexpr noexcept
            -> std::optional<std::uint32_t> {
            if (part.empty() || part.size() > 8U)
                return std::nullopt;
            std::uint64_t acc = 0ULL;
            for (const char c : part)
            {
                if (c < '0' || c > '9')
                    return std::nullopt;
                acc = acc * 10ULL + static_cast<std::uint64_t>(c - '0');
                if (acc > 0xFFFFULL)
                    return std::nullopt;
            }
            return static_cast<std::uint32_t>(acc);
        };
        const std::size_t sep = spec.find_first_of(":,");
        if (sep != std::string_view::npos)
        {
            const auto body = parse_u32(spec.substr(0U, sep));
            const auto head = parse_u32(spec.substr(sep + 1U));
            if (!body || !head)
                return std::nullopt;
            return NormalizePackedAgentVariant(content::PackAgentVariant(*body, *head));
        }
        const auto raw = parse_u32(spec);
        if (!raw)
            return std::nullopt;
        return NormalizePackedAgentVariant(*raw);
    }
    enum class IpcaPreviewViewMode : std::uint8_t
    {
        None = 0U,
        TacticalTitle,
        TacticalBriefing,
        BriefingSub,
        BriefingMedals,
        BriefingRanks,
        BriefingDossier,
        Debrief,
        DebriefFailed,
        LevelDetails,
        Movies,
        Pause,
        PauseLoadout,
        PauseEqModify,
        Controls,
        ControlsPage2,
        ControlsPage3,
        ControlsPage4,
        SaveSlots,
        MpLobby,
        HudDynamic,
        HudGadget,
        HudCaptions,
    };
    [[nodiscard]] static constexpr bool IsPausePreviewMode(
        const IpcaPreviewViewMode mode) noexcept
    {
        return mode == IpcaPreviewViewMode::Pause ||
            mode == IpcaPreviewViewMode::PauseLoadout ||
            mode == IpcaPreviewViewMode::PauseEqModify;
    }
    [[nodiscard]] static constexpr bool IsControlsPreviewMode(
        const IpcaPreviewViewMode mode) noexcept
    {
        return mode == IpcaPreviewViewMode::Controls ||
            mode == IpcaPreviewViewMode::ControlsPage2 ||
            mode == IpcaPreviewViewMode::ControlsPage3 ||
            mode == IpcaPreviewViewMode::ControlsPage4;
    }
    [[nodiscard]] static constexpr std::uint8_t ControlsPreviewPageIndex(
        const IpcaPreviewViewMode mode) noexcept
    {
        switch (mode)
        {
        case IpcaPreviewViewMode::ControlsPage2: return 1U;
        case IpcaPreviewViewMode::ControlsPage3: return 2U;
        case IpcaPreviewViewMode::ControlsPage4: return 3U;
        default: return 0U;
        }
    }
    [[nodiscard]] static constexpr bool IsBriefingPreviewMode(
        const IpcaPreviewViewMode mode) noexcept
    {
        return mode == IpcaPreviewViewMode::TacticalBriefing ||
            mode == IpcaPreviewViewMode::BriefingSub ||
            mode == IpcaPreviewViewMode::BriefingMedals ||
            mode == IpcaPreviewViewMode::BriefingRanks ||
            mode == IpcaPreviewViewMode::BriefingDossier;
    }
    [[nodiscard]] static constexpr IpcaPreviewViewMode ParseIpcaPreviewViewSpec(
        std::string_view spec) noexcept
    {
        while (!spec.empty() && (spec.front() == ' ' || spec.front() == '\t'))
            spec.remove_prefix(1U);
        while (!spec.empty() && (spec.back() == ' ' || spec.back() == '\t'))
            spec.remove_suffix(1U);
        const auto eq_ci = [](const std::string_view a,
                              const std::string_view b) constexpr noexcept -> bool {
            if (a.size() != b.size())
                return false;
            const auto lower = [](const char c) constexpr noexcept -> unsigned char {
                const auto u = static_cast<unsigned char>(c);
                return (u >= 'A' && u <= 'Z') ? static_cast<unsigned char>(u + 32U) : u;
            };
            for (std::size_t i = 0U; i < a.size(); ++i)
            {
                if (lower(a[i]) != lower(b[i]))
                    return false;
            }
            return true;
        };
        if (eq_ci(spec, "tactical_title") || eq_ci(spec, "title"))
            return IpcaPreviewViewMode::TacticalTitle;
        if (eq_ci(spec, "tactical_briefing") || eq_ci(spec, "briefing"))
            return IpcaPreviewViewMode::TacticalBriefing;
        if (eq_ci(spec, "briefing_sub") || eq_ci(spec, "briefing-sub"))
            return IpcaPreviewViewMode::BriefingSub;
        if (eq_ci(spec, "briefing_medals") || eq_ci(spec, "briefing-medals"))
            return IpcaPreviewViewMode::BriefingMedals;
        if (eq_ci(spec, "briefing_ranks") || eq_ci(spec, "briefing-ranks"))
            return IpcaPreviewViewMode::BriefingRanks;
        if (eq_ci(spec, "briefing_dossier") || eq_ci(spec, "briefing-dossier"))
            return IpcaPreviewViewMode::BriefingDossier;
        if (eq_ci(spec, "debrief"))
            return IpcaPreviewViewMode::Debrief;
        if (eq_ci(spec, "debrief_failed") || eq_ci(spec, "debrief-failed"))
            return IpcaPreviewViewMode::DebriefFailed;
        if (eq_ci(spec, "level_details"))
            return IpcaPreviewViewMode::LevelDetails;
        if (eq_ci(spec, "movies") || eq_ci(spec, "movie_browser") ||
            eq_ci(spec, "movie-browser"))
            return IpcaPreviewViewMode::Movies;
        if (eq_ci(spec, "pause") || eq_ci(spec, "pause_menu"))
            return IpcaPreviewViewMode::Pause;
        if (eq_ci(spec, "pause_loadout") || eq_ci(spec, "pause-loadout"))
            return IpcaPreviewViewMode::PauseLoadout;
        if (eq_ci(spec, "pause_eqmodify") || eq_ci(spec, "pause-eqmodify"))
            return IpcaPreviewViewMode::PauseEqModify;
        if (eq_ci(spec, "controls") || eq_ci(spec, "settings"))
            return IpcaPreviewViewMode::Controls;
        if (eq_ci(spec, "controls_page2") || eq_ci(spec, "controls-page2") ||
            eq_ci(spec, "controls_p2") || eq_ci(spec, "controls-p2"))
            return IpcaPreviewViewMode::ControlsPage2;
        if (eq_ci(spec, "controls_page3") || eq_ci(spec, "controls-page3") ||
            eq_ci(spec, "controls_p3") || eq_ci(spec, "controls-p3"))
            return IpcaPreviewViewMode::ControlsPage3;
        if (eq_ci(spec, "controls_page4") || eq_ci(spec, "controls-page4") ||
            eq_ci(spec, "controls_p4") || eq_ci(spec, "controls-p4"))
            return IpcaPreviewViewMode::ControlsPage4;
        if (eq_ci(spec, "save_slots") || eq_ci(spec, "saves"))
            return IpcaPreviewViewMode::SaveSlots;
        if (eq_ci(spec, "mp_lobby") || eq_ci(spec, "lobby"))
            return IpcaPreviewViewMode::MpLobby;
        if (eq_ci(spec, "hud_dynamic") || eq_ci(spec, "hud-dynamic"))
            return IpcaPreviewViewMode::HudDynamic;
        if (eq_ci(spec, "hud_gadget") || eq_ci(spec, "hud-gadget"))
            return IpcaPreviewViewMode::HudGadget;
        if (eq_ci(spec, "hud_captions") || eq_ci(spec, "hud-captions"))
            return IpcaPreviewViewMode::HudCaptions;
        return IpcaPreviewViewMode::None;
    }
    [[nodiscard]] bool ipca_preview_panel_active() const noexcept;
    [[nodiscard]] std::uint32_t active_agent_variant_index() const noexcept
    {
        return active_agent_variant_index_;
    }
    [[nodiscard]] const content::AgentAppearanceSpec& active_agent_appearance() const noexcept
    {
        return active_agent_appearance_;
    }
    [[nodiscard]] bool custom_agent_appearance_active() const noexcept
    {
        return custom_agent_appearance_active_;
    }
    [[nodiscard]] bool ApplyPlayerAgentVariantLive(
        std::uint32_t variant_index) noexcept;
    [[nodiscard]] bool flashlight_enabled() const noexcept
    {
        return flashlight_enabled_;
    }
    void ToggleFlashlightLive() noexcept;
    [[nodiscard]] runtime::UiThemeStyle active_ui_theme_style() const noexcept
    {
        return graphics_settings_.ui_style;
    }
    [[nodiscard]] bool vanilla_ui_font_loaded() const noexcept;
    [[nodiscard]] bool vanilla_command_center_active() const noexcept;
    [[nodiscard]] bool command_center_panel_active() const noexcept;
    [[nodiscard]] gameplay::CommandCenterSubViewTab command_center_sub_view_tab() const noexcept;
    enum class CommandCenterHitKind : std::uint8_t
    {
        None = 0U,
        Tab,
        Deploy,
        Return,
        PrevSector,
        NextSector,
        ToggleRanks,
        OpenSaves,
        OpenOptions,
        ToggleTheme,
    };
    struct CommandCenterHitResult final
    {
        CommandCenterHitKind kind = CommandCenterHitKind::None;
        gameplay::CommandCenterSubViewTab tab = gameplay::CommandCenterSubViewTab::Hub;

        [[nodiscard]] constexpr bool operator==(const CommandCenterHitResult&) const = default;
    };
    [[nodiscard]] static CommandCenterHitResult CommandCenterHitAt(
        double x, double y, bool vanilla_disc_layout,
        gameplay::CommandCenterSubViewTab active_tab) noexcept;
    [[nodiscard]] static std::optional<gameplay::CommandCenterSubViewTab>
    CommandCenterTabHitAt(double x, double y, bool vanilla_disc_layout) noexcept;
    [[nodiscard]] static int CreateAgentPillHitAt(double x, double y) noexcept;
    [[nodiscard]] static bool CreateAgentTurntableRectContains(double x, double y) noexcept;
    [[nodiscard]] bool command_center_show_ranks() const noexcept;
    void StepCommandCenterSubViewTabLive(int delta) noexcept;
    void ToggleCommandCenterRanksViewLive() noexcept;
    void ResetCommandCenterSubViewTab() noexcept;
    void ToggleUiThemeLive() noexcept;
    [[nodiscard]] bool non_sandbox_debrief_open() const noexcept;
    [[nodiscard]] bool non_sandbox_level_details_open() const noexcept;
    [[nodiscard]] bool pc_debrief_panel_active() const noexcept;
    [[nodiscard]] bool pause_menu_open() const noexcept;
    [[nodiscard]] bool enhanced_hud_active() const noexcept;
    [[nodiscard]] std::size_t LoadedPlayerWeaponCount() const noexcept;
    [[nodiscard]] std::size_t LoadedLevelSubtitleCount() const noexcept;
    [[nodiscard]] bool CreateAgentTurntableActive() const noexcept;
    [[nodiscard]] std::size_t NonSandboxPopCoverBoxCount() const noexcept;
    [[nodiscard]] std::uint32_t NonSandboxTracersSpawned() const noexcept;
    [[nodiscard]] std::uint32_t NonSandboxFootstepsPlayed() const noexcept;
    [[nodiscard]] std::uint32_t NonSandboxPlayerArmorPercent() const noexcept;
    [[nodiscard]] float NonSandboxDangerLevel() const noexcept;
    [[nodiscard]] std::uint32_t NonSandboxBnkAudioCuesLoaded() const noexcept;
    [[nodiscard]] bool NonSandboxWeaponCurvesApplied() const noexcept;
    [[nodiscard]] bool objective_banner_active() const noexcept
    {
        return objective_banner_remaining_seconds_ > 0.0F;
    }
    [[nodiscard]] bool hit_marker_active() const noexcept
    {
        return hit_marker_remaining_seconds_ > 0.0F;
    }

    // [game/main/render thread; no concurrent use] Live M8 rolling frame-time
    // telemetry and F3 HUD overlay controls (off by default).
    void SetTelemetryHudEnabled(bool enabled) noexcept;
    [[nodiscard]] bool ToggleTelemetryHud() noexcept;
    [[nodiscard]] bool telemetry_hud_enabled() const noexcept;
    [[nodiscard]] runtime::FrameTimeSnapshot frame_time_snapshot() const noexcept;

    // [game/main thread; no concurrent use] Live M6/M8 Briefing Room campaign
    // session and interactive input-binding controls editor.
    [[nodiscard]] const BriefingRoomSession& briefing_room_session() const noexcept;
    [[nodiscard]] const InteractiveControlsEditor& controls_editor() const noexcept;
    void SelectNextBriefingScene() noexcept;
    void SelectPreviousBriefingScene() noexcept;
    // [game/main/render thread; no concurrent use] Deploys the currently
    // selected BriefingRoomSession scene into the live --3d-sandbox (via
    // SwitchSandbox3DLevel) or an active non-sandbox mounted textured level
    // scene when the selected scene is unlocked and matches an available
    // mounted level code.
    [[nodiscard]] std::expected<std::string, std::string> DeploySelectedBriefingLevel();
    // [game/main thread; no concurrent use] Persists completion for the active
    // non-sandbox mounted textured level into native CampaignProgressStore
    // (when confirmed profile/character persistence is active) and refreshes
    // the BriefingRoomSession summary.
    [[nodiscard]] std::expected<void, std::string> CompleteCurrentNonSandboxMission(
        std::uint32_t checkpoint_mask = 0x1U);
    // [game/main thread; no concurrent use] Captures / restores a deterministic
    // in-memory tactical checkpoint (F6/F7) for the active non-sandbox mounted
    // textured level scene.
    [[nodiscard]] std::expected<void, std::string> CaptureNonSandboxCheckpoint();
    [[nodiscard]] std::expected<void, std::string> RestoreNonSandboxCheckpoint();
    void SelectNextControlsAction() noexcept;
    void SelectPreviousControlsAction() noexcept;
    [[nodiscard]] std::expected<void, std::string> CycleActiveControlsBinding();
    [[nodiscard]] std::expected<void, std::string> SaveActiveControlsProfile(
        std::optional<std::filesystem::path> explicit_path = std::nullopt);
    // [game/main/render thread; no concurrent use] Lazy-allocated multiplayer
    // menu & live UDP lobby modal (Shift+F2 in offline DeveloperDiagnostics
    // play, or direct API). Allocates its 640x448 RGBA8 texture only while
    // open and fails closed in RetailRequired or during boot movies.
    [[nodiscard]] bool OpenMpLobby() noexcept;
    void CloseMpLobby(bool stop_runner = true) noexcept;
    [[nodiscard]] bool mp_lobby_open() const noexcept;
    // [game/main/render thread; no concurrent use] Lazy-allocated 8-slot Native
    // PC Save Slots modal (F8 in non-sandbox textured play, Shift+F8 in
    // --3d-sandbox, or direct API). Zero startup GPU allocation; fails closed in
    // RetailRequired or during boot movies.
    [[nodiscard]] bool OpenSaveSlotsPanel() noexcept;
    void CloseSaveSlotsPanel(bool refresh_hud = true) noexcept;
    [[nodiscard]] bool save_slots_panel_open() const noexcept;
    [[nodiscard]] std::expected<void, std::string> SaveToPcSlot(
        std::uint8_t slot_index, std::string_view label = {});
    [[nodiscard]] std::expected<void, std::string> LoadFromPcSlot(
        std::uint8_t slot_index);
    [[nodiscard]] std::expected<void, std::string> DeletePcSlot(
        std::uint8_t slot_index);
    [[nodiscard]] std::size_t NonSandboxIsoActorPartCount() const noexcept;
    [[nodiscard]] std::size_t NonSandboxIsoActorTextureCount() const noexcept;
    [[nodiscard]] runtime::RenderSceneAtmosphere ActiveRenderAtmosphere() const noexcept;
    [[nodiscard]] std::size_t PopCameraCount() const noexcept;
    [[nodiscard]] std::optional<std::size_t> ActivePopCameraPresetIndex() const noexcept;
    [[nodiscard]] std::size_t PopPointLightCount() const noexcept;
    [[nodiscard]] bool NonSandboxUsedPopPlayerSpawn() const noexcept;
    [[nodiscard]] std::size_t NonSandboxPickupCount() const noexcept;
    [[nodiscard]] std::size_t NonSandboxNavLinkedNpcCount() const noexcept;
    [[nodiscard]] bool non_sandbox_cooked_active() const noexcept;
    [[nodiscard]] std::uint32_t non_sandbox_cooked_reload_count() const noexcept;
    [[nodiscard]] std::expected<runtime::CookedGenerationId, std::string>
    ReloadCookedNonSandboxPackage();
    [[nodiscard]] bool NonSandboxIsoActorLoaded() const noexcept;
    [[nodiscard]] std::uint32_t NonSandboxIsoActorTriangles() const noexcept;
    [[nodiscard]] std::uint32_t NonSandboxVumBlendedBatchCount() const noexcept;
    [[nodiscard]] std::uint32_t NonSandboxVumFogDisabledBatchCount() const noexcept;
    [[nodiscard]] std::uint32_t NonSandboxVumMicroDetailBatchCount() const noexcept;
    [[nodiscard]] std::uint32_t NonSandboxSpatialEmitterTriggerCount() const noexcept;
    [[nodiscard]] std::size_t NonSandboxNpcVariantCount() const noexcept;
    [[nodiscard]] std::size_t NonSandboxActiveActorClipIndex() const noexcept;

    struct UploadedIsoActorPart final
    {
        runtime::RenderMeshHandle mesh{};
        std::size_t texture_index = static_cast<std::size_t>(-1);
        runtime::RenderMeshBlendMode blend_mode = runtime::RenderMeshBlendMode::OpaqueCutout;
        std::uint32_t position_count = 0U;
        std::uint32_t index_count = 0U;
        TexturedMeshLighting lighting = TexturedMeshLighting::Directional;
    };

    struct ActorUpperBounds final
    {
        asset::Float3IR minimum{};
        asset::Float3IR maximum{};
    };

    struct UploadedIsoActorGpu final
    {
        std::vector<UploadedIsoActorPart> parts{};
        std::vector<runtime::RenderTextureHandle> textures{};
        std::uint32_t total_triangles = 0U;
        std::optional<asset::Matrix4x4IR> hand_grip_transform{};
        // Menu edits can change the selected variant before replacing live geometry.
        std::optional<std::uint32_t> player_variant;
        std::optional<content::AgentAppearanceSpec> player_appearance{};
        bool player_custom_appearance = false;
        ActorUpperBounds upper_body_bounds{};
        mounted_draw::BatchBounds pose_bounds{};
        bool active_clip_is_crouch = false;
        float hand_unit_scale = 1.0F;
        // Signed sine of the active obstruction turn, reset on a clear pose.
        float rifle_turn = 0.0F;

        [[nodiscard]] bool valid() const noexcept { return !parts.empty(); }
        [[nodiscard]] asset::Matrix4x4IR GripFor(bool wrist_local) const noexcept;
    };

    struct UploadedIsoWeaponGpu final
    {
        runtime::RenderMeshHandle mesh{};
        runtime::RenderTextureHandle texture{};
        bool procedural = false;
        bool wrist_local = false;
        std::optional<asset::Float3IR> fore_end;
        std::optional<asset::Float3IR> rifle_tip;
        float rifle_tip_radius = 0.0F;
        mounted_draw::BatchBounds mesh_bounds{};
        [[nodiscard]] static bool UsesWristSpace(bool standalone_exact_rig,
            const asset::Float3IR& low, const asset::Float3IR& high) noexcept;
        content::WeaponMeshArchetype archetype = content::WeaponMeshArchetype::Unknown;

        [[nodiscard]] bool valid() const noexcept { return mesh.valid(); }
    };

private:
    friend struct detail::OmegaAppTestAccess;

    [[nodiscard]] static std::optional<std::vector<std::byte>>
    EncodeTacticalWorldSnapshotBlobForTest(const TacticalWorldSnapshot& snap) noexcept;
    [[nodiscard]] static bool ApplyTacticalWorldSnapshotBlobForTest(
        std::span<const std::byte> blob, TacticalWorldSnapshot& snap) noexcept;

    static constexpr std::uint32_t kQuitAction = 1U;
    static constexpr std::uint32_t kCanonicalViewerPreviousPageAction = 10U;
    static constexpr std::uint32_t kCanonicalViewerNextPageAction = 11U;
    static constexpr std::uint32_t kCanonicalViewerYawLeftAction = 12U;
    static constexpr std::uint32_t kCanonicalViewerYawRightAction = 13U;
    static constexpr std::uint32_t kCanonicalViewerPitchUpAction = 14U;
    static constexpr std::uint32_t kCanonicalViewerPitchDownAction = 15U;
    static constexpr std::uint32_t kCanonicalViewerZoomInAction = 16U;
    static constexpr std::uint32_t kCanonicalViewerZoomOutAction = 17U;
    static constexpr std::uint32_t kCanonicalViewerToggleRasterModeAction = 18U;
    static constexpr std::uint32_t kCanonicalViewerResetCameraAction = 19U;
    static constexpr std::uint32_t kSandboxToggleCameraAction = 20U;
    static constexpr std::uint32_t kSandboxCameraUpAction = 21U;
    static constexpr std::uint32_t kSandboxCameraDownAction = 22U;
    static constexpr std::uint32_t kSandboxYawLeftAction = 23U;
    static constexpr std::uint32_t kSandboxYawRightAction = 24U;
    static constexpr std::uint32_t kSandboxPitchUpAction = 25U;
    static constexpr std::uint32_t kSandboxPitchDownAction = 26U;
    static constexpr std::uint32_t kSandboxReloadAction = 27U;
    static constexpr std::uint32_t kSandboxSelectPrimaryAction = 28U;
    static constexpr std::uint32_t kSandboxSelectSidearmAction = 29U;
    static constexpr std::uint32_t kSandboxReloadCookedPackageAction = 30U;
    static constexpr std::uint32_t kSandboxThrowProjectileAction = 31U;
    static constexpr std::uint32_t kSandboxCaptureCheckpointAction = 32U;
    static constexpr std::uint32_t kSandboxRestoreCheckpointAction = 33U;
    static constexpr std::uint32_t kSandboxToggleCoverAction = 34U;
    static constexpr std::uint32_t kToggleTelemetryHudAction = 35U;
    static constexpr std::uint32_t kSandboxJumpAction = 36U;
    static constexpr std::uint32_t kSandboxMouseLookToggleAction = 37U;
    static constexpr std::uint32_t kSandboxNextLevelAction = 38U;
    static constexpr std::uint32_t kSandboxPrevLevelAction = 39U;
    static constexpr std::uint32_t kSandboxSprintAction = 40U;
    static constexpr std::uint32_t kSandboxCrouchAction = 41U;
    static constexpr std::uint32_t kSandboxAimAction = 42U;
    static constexpr std::uint32_t kSandboxBriefingPrevAction = 43U;
    static constexpr std::uint32_t kSandboxBriefingNextAction = 44U;
    static constexpr std::uint32_t kSandboxBriefingDeployAction = 45U;
    static constexpr std::uint32_t kSandboxCycleViewAction = 46U;
    static constexpr std::uint32_t kSandboxPadPreviousLevelAction = 47U;
    static constexpr std::uint32_t kSandboxPadNextLevelAction = 48U;
    static constexpr std::uint32_t kSaveSlotsToggleAction = 49U;
    static constexpr std::uint32_t kSaveSlotsLoadAction = 50U;
    static constexpr std::uint32_t kSaveSlotsDeleteAction = 51U;
    static constexpr std::uint32_t kToggleGraphicsPresetAction = 52U;
    static constexpr std::uint32_t kToggleFlashlightAction = 53U;
    static constexpr std::uint32_t kTogglePauseMenuAction = 54U;
    static constexpr std::uint32_t kSandboxSelectGadgetAction = 55U;
    static constexpr std::uint32_t kToggleUiThemeAction = 56U;
    static constexpr std::uint32_t kTacticalInteractAction = 57U;

    // Test-only seams for exercising renderer-pool policy and generated playback. Production
    // Create always supplies the default pool configuration and accepts exactly one explicit path
    // or one already-owned archive member source.
    [[nodiscard]] static std::expected<OmegaApp, std::string> CreateWithTextureConfig(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content,
        std::unique_ptr<NativePersistence> native_persistence, bool debug_device,
        runtime::RenderTexturePoolConfig texture_config,
        std::optional<std::filesystem::path> opening_movie_path = std::nullopt,
        runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        bool canonical_level_view = false,
        std::optional<runtime::RenderMeshPoolConfig> mesh_config = std::nullopt,
        bool sandbox_3d = false,
        std::optional<runtime::CookedSandboxScene> cooked_sandbox_scene = std::nullopt,
        std::optional<std::filesystem::path> cooked_sandbox_path = std::nullopt,
        std::optional<std::uint16_t> mp_host_port = std::nullopt,
        std::optional<runtime::LaunchMpJoinTarget> mp_join_target = std::nullopt,
        std::optional<std::filesystem::path> input_profile_path = std::nullopt,
        std::optional<std::string> mp_player_name = std::nullopt,
        SdlGpuPresentationMode gpu_presentation_mode =
            SdlGpuPresentationMode::Windowed);
    [[nodiscard]] static std::expected<OmegaApp, std::string>
    CreateWithTextureConfigAndOpeningMoviePlayback(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        runtime::ContentStartupState content,
        std::unique_ptr<NativePersistence> native_persistence, bool debug_device,
        runtime::RenderTexturePoolConfig texture_config,
        std::optional<std::filesystem::path> opening_movie_path,
        std::optional<asset::OpeningMovieSource> opening_movie_source,
        std::unique_ptr<OpeningMoviePlayback> opening_movie_playback,
        runtime::FrontEndPresentationMode presentation_mode =
            runtime::FrontEndPresentationMode::DeveloperDiagnostics,
        bool canonical_level_view = false,
        std::optional<runtime::RenderMeshPoolConfig> mesh_config = std::nullopt,
        bool sandbox_3d = false,
        std::optional<runtime::CookedSandboxScene> cooked_sandbox_scene = std::nullopt,
        std::optional<std::filesystem::path> cooked_sandbox_path = std::nullopt,
        std::optional<std::uint16_t> mp_host_port = std::nullopt,
        std::optional<runtime::LaunchMpJoinTarget> mp_join_target = std::nullopt,
        std::optional<std::filesystem::path> input_profile_path = std::nullopt,
        std::optional<std::string> mp_player_name = std::nullopt,
        SdlGpuPresentationMode gpu_presentation_mode =
            SdlGpuPresentationMode::Windowed);

    struct RunLoopResult
    {
        RunResult result;
        std::optional<std::string> operational_error;
        std::optional<runtime::RunCaptureSessionError> capture_error;
    };

    enum class FrontEndCommandPreparation : std::uint8_t
    {
        PersistenceBacked = 0U,
        ProjectDiagnosticLaunch = 1U,
    };

    [[nodiscard]] RunLoopResult RunLoop(
        int frame_limit, runtime::RunCaptureSession* capture_session,
        std::optional<std::chrono::nanoseconds> first_elapsed_override,
        int screenshot_frame, OmegaAppStartMode start_mode, bool fixed_capture_step = false);
    // [game/main thread, before frame input] Transactionally prepares the one
    // explicit project diagnostic launch. It publishes neither mode nor launch
    // authorization until typed command preparation succeeds.
    [[nodiscard]] std::expected<void, std::string> PrepareRunStart(
        OmegaAppStartMode start_mode);
    // [game/main thread; no concurrent use] Consumes the launch-only gameplay
    // authorization as soon as a transition leaves DiagnosticPlay.
    void ConsumeProjectDiagnosticLaunchIfInactive() noexcept;
    [[nodiscard]] bool ContainOpeningMovieAudio() noexcept;
    [[nodiscard]] static OpeningMovieAudioFaultCounters OpeningMovieAudioFaultCountersOf(
        const AudioServiceSnapshot& snapshot) noexcept;
    // [game/main thread] Completes the front-end transition after attempting
    // audio containment. This is intentionally not noexcept: logging and GPU
    // release are ordinary operational calls and must never terminate the process.
    [[nodiscard]] bool FinishOpeningMovieFrontEndTransition(
        AudioServiceSnapshot& audio_fault_baseline,
        BootSequenceCompletionCause completion = BootSequenceCompletionCause::None);
    // [game/main thread] Releases CPU/GPU movie state after audio has already
    // been contained or the run has become fatal.
    void ReleaseOpeningMovieForFrontEnd();
    // [game/main thread; no concurrent use] Applies a bounded menu command before
    // its projected reducer state is published. Profile creation, explicit
    // active-profile confirmation, and persistence-backed diagnostic-start
    // preparation may touch persistence; the explicit project diagnostic launch
    // context does not. None mutates GPU state. A failed command leaves the prior
    // front-end state and session activation unpublished.
    [[nodiscard]] std::expected<void, std::string> ApplyFrontEndCommand(
        FrontEndCommand command,
        FrontEndCommandPreparation preparation =
            FrontEndCommandPreparation::PersistenceBacked);
    [[nodiscard]] std::expected<void, std::string> DeployDiagnosticMission();
    [[nodiscard]] std::expected<void, std::string> CreateFirstProfile();
    [[nodiscard]] std::expected<void, std::string> CreateFirstCharacter();
    // [game/main thread; no concurrent use] Explicit capability inputs for the
    // bounded front-end reducer. No allocation, I/O, or persistence work occurs.
    [[nodiscard]] FrontEndCapabilities CurrentFrontEndCapabilities() const noexcept;
    // [game/main thread; no concurrent use] True when the confirmation
    // ConfirmActiveProfile published still resolves against the current bounded
    // model. This is the only diagnostic-play authorization input; the app holds
    // no second selection value that could satisfy the gate on its own. No
    // allocation, I/O, or persistence work occurs.
    [[nodiscard]] bool ActiveProfileIsConfirmed() const noexcept;
    [[nodiscard]] bool ActiveCharacterIsConfirmed() const noexcept;
    // [game/main thread; no concurrent use] DeveloperDiagnostics authorizes the
    // project-authored UI and the explicitly enabled decoded-data preview on the
    // same developer capability: both are arranged by PROJECT policy.
    // RetailRequired remains unconditionally unavailable until the presentation
    // rules themselves, not merely their decoded inputs, are evidence-backed.
    [[nodiscard]] std::expected<void,
        runtime::FrontEndPresentationGateError>
    AuthorizeCurrentFrontEndPresentation() const noexcept;
    // [any thread; reentrant] The decoded-data compositor is an explicit
    // DeveloperDiagnostics-only preview. Its DFS ordering, text interleave,
    // submission depth, and animation cadence are PROJECT experimental
    // policy, not observed retail presentation behavior.
    [[nodiscard]] bool IsRetailPreviewMode() const noexcept
    {
        return presentation_mode_ ==
            runtime::FrontEndPresentationMode::DeveloperDiagnostics;
    }
    // [any thread; reentrant] True only when the preview is coherent and ready,
    // and the current state permits it to replace the project UI. Bundle
    // presence alone is intentionally insufficient: navigation, pixels,
    // texture, and draw list must describe the same successfully published frame.
    [[nodiscard]] bool RetailPreviewActive() const noexcept
    {
        return IsRetailPreviewMode() &&
               !retail_front_end_suppressed_ &&
               front_end_state_.mode != FrontEndMode::DiagnosticPlay &&
               front_end_state_.mode != FrontEndMode::BriefingRoom &&
               retail_front_end_ready_ &&
               retail_front_end_texture_valid_ &&
               retail_front_end_texture_.valid() &&
               !retail_front_end_draw_list_.empty() &&
               retail_composed_nav_.has_value() &&
               *retail_composed_nav_ == retail_nav_;
    }
    void EnsureVanillaUiFontLoaded() noexcept;
    [[nodiscard]] VanillaBitmapFontView GetVanillaUiFontView() const noexcept;
    [[nodiscard]] bool EnsureRetailFrontEndPreviewActive() noexcept;
    // [game/main thread; no concurrent use] One-time developer-preview startup.
    // OPENOMEGA_ENABLE_RETAIL_FRONT_END is an explicit per-run opt-in; it never
    // changes RetailRequired authorization. Never throws.
    void LoadRetailFrontEndBundleIfEnabled() noexcept;
    // [game/main thread; no concurrent use] Startup-only transactional adoption:
    // load, compose, and publish first; commit navigation/tick/animation only
    // after the complete operation succeeds.
    void CommitPublishedRetailNavigation(
        const frontend::presentation::RetailFrontEndNavState& next) noexcept;
    [[nodiscard]] bool TryAdoptRetailScreen(
        content::FrontEndScreenKey screen) noexcept;
    // [game/main thread; no concurrent use] Stages an optional resolved startup
    // override. Unknown, unloadable, uncomposable, and unpublishable requests all
    // warn without identity and fall back through the same Title transaction.
    void BeginRetailFrontEndPresentation(
        std::optional<content::FrontEndScreenKey> requested,
        bool override_requested) noexcept;
    // [game/main thread; no concurrent use] Applies the experimental PROJECT
    // layout policy, then publishes the result. The animation output is written
    // only on Published so callers can keep all candidate state local.
    [[nodiscard]] frontend::presentation::RetailFrontEndPresentOutcome
    ComposeRetailScreenPresentation(
        const content::FrontEndScreenBundle& bundle,
        std::string_view selected_identifier, std::uint32_t animation_tick,
        bool& out_has_animation, const PcAgentMenu* candidate_page = nullptr,
        const AgentNameEditor* name = nullptr,
        CreationStart start = CreationStart::Closed) noexcept;
    // Separate PC commands are available only in the opt-in offline viewer.
    // The decoded navigation reducer stays independent of native persistence.
    [[nodiscard]] bool HandlePcAgentInput(
        const frontend::presentation::RetailFrontEndNavInput& input,
        const PreviewPointerSample* pointer) noexcept;
    [[nodiscard]] bool PublishPcAgentMenu(const PcAgentMenu& page,
        std::uint32_t selection);
    // [game/main thread] Validate a disk slot for the displayed owner,
    // character and level without changing active IDs or applying the save.
    [[nodiscard]] std::optional<SandboxCheckpoint> ReadPcAgentCheckpoint(
        const PcAgentMenu& page) const;
    [[nodiscard]] bool StartPcAgent(const PcAgentMenu& confirmed, bool resume);
    [[nodiscard]] bool ResetPcAgentScene(std::string_view level);
    // [game/main thread; no concurrent use] Publishes fixed-size compositor
    // pixels. The first call creates the texture/draw list; later calls update
    // the resident texture without replacing either resource. True means the
    // candidate pixels reached the live presentation.
    [[nodiscard]] bool PublishRetailFrontEndFrame(
        runtime::Rgba8TextureUploadView upload) noexcept;
    // [game/main thread] Cached-only lookup used by the per-frame path.
    [[nodiscard]] const content::FrontEndScreenBundle* CachedRetailBundleForScreen(
        content::FrontEndScreenKey screen) noexcept;
    // [game/main thread] Returns a cached bundle or performs one load attempt.
    // Only successes are cached, so a later explicit Accept retries a failure.
    [[nodiscard]] const content::FrontEndScreenBundle* LoadRetailBundleForScreen(
        content::FrontEndScreenKey screen) noexcept;
    [[nodiscard]] std::optional<content::FrontEndScreenBundle>*
    RetailBundleSlotForScreen(content::FrontEndScreenKey screen) noexcept;
    // A missing screen target may still have a local action, e.g. PC controls.
    struct RetailFrontEndButton
    {
        std::string identifier;
        std::optional<content::FrontEndScreenKey> target;
        asset::FrontendWidgetRectangleIR rectangle;
    };
    // [game/main thread] Visible, enabled Button widgets in depth-first preorder.
    [[nodiscard]] static std::vector<RetailFrontEndButton>
    RetailScreenSelectableButtons(const content::FrontEndScreenBundle& bundle);
    [[nodiscard]] static std::optional<std::uint32_t> RetailButtonAtPointer(
        std::span<const RetailFrontEndButton> buttons,
        const PreviewPointerSample& pointer) noexcept;
    // [game/main thread; no concurrent use] Phase 3: steps the retail navigation
    // from resolved input edges (select move / accept-switch-screen / back) and
    // recomposes the retail draw list when the navigation state changes. Never
    // throws. Returns true for an accepted Options button only when the title
    // selection is published. The live host decides whether to open a panel.
    bool UpdateRetailFrontEndPresentation(
        const frontend::presentation::RetailFrontEndNavInput& input,
        const PreviewPointerSample* pointer = nullptr,
        std::optional<std::chrono::nanoseconds> elapsed = std::nullopt,
        int creation_step = 0, const AgentNameInput* name_input = nullptr) noexcept;
    // [game/main/render thread; no concurrent use] Atomically rebuilds fixed CPU
    // texture fallback/overlay commands and, when a scene is resident, the
    // environment-plus-actor mesh commands for the final post-step position.
    // Target/fire cues use the current normalized host pointer sample, with a
    // deterministic center fallback. All texture and mesh resources remain
    // immutable and resident.
    [[nodiscard]] std::expected<void, std::string>
    RefreshDiagnosticActorDrawList(
        const std::optional<runtime::PointerPositionQ16>& pointer_position);
    [[nodiscard]] const runtime::RenderDrawList& CurrentFrontEndDrawList() const noexcept;
    [[nodiscard]] const runtime::RenderMeshDrawList& CurrentFrontEndMeshDrawList() const noexcept;
    [[nodiscard]] runtime::RenderClearColorRgba8 CurrentRenderClearColor() const noexcept;
    [[nodiscard]] runtime::RenderSceneAtmosphere CurrentRenderAtmosphere() const noexcept;
    struct DiagnosticScenePresentation;
    [[nodiscard]] static std::optional<asset::SceneCameraIR> MountedFollowCamera(
        const DiagnosticScenePresentation& scene, bool for_sight = false) noexcept;
    [[nodiscard]] bool CycleNonSandboxPopCameraPreset() noexcept;
    [[nodiscard]] std::expected<void, std::string> ApplyTexturedLevelSceneCamera(
        const asset::SceneCameraIR& updated_camera);
    [[nodiscard]] std::expected<void, std::string> ApplyTexturedLevelSceneCameraTo(
        DiagnosticScenePresentation& presentation,
        const asset::SceneCameraIR& updated_camera);

    using ProfileActiveDrawListMatrix =
        std::array<std::array<runtime::RenderDrawList, kFrontEndVisibleProfiles>,
            kFrontEndVisibleProfiles>;

    struct FrontEndPresentation
    {
        [[no_unique_address]]
        runtime::DeveloperDiagnosticFrontEndPresentationCapability provenance =
            runtime::DeveloperDiagnosticFrontEndPresentationCapability::
                CreateForExplicitDeveloperMode();
        runtime::RenderTextureHandle main_texture;
        runtime::RenderTextureHandle profiles_texture;
        std::array<runtime::RenderDrawList, kFrontEndMainRowCount> main_draw_lists;
        runtime::RenderDrawList profiles_draw_list;
        std::array<runtime::RenderDrawList, kFrontEndVisibleProfiles>
            profile_selection_draw_lists;
        // [selected position][confirmed active position]. Each list is the
        // selection list for its row plus the project-owned active-row cue, so
        // the cue is chosen by the position the confirmed identifier resolves to
        // and never by a separately stored second identity.
        // Startup-owned immutable presentation data. Indirection keeps the
        // complete selected-by-active matrix out of OmegaApp value/expected
        // stack storage; construction and all allocation finish before Run.
        std::unique_ptr<ProfileActiveDrawListMatrix> profile_active_draw_lists;
    };

    struct CharacterPresentation
    {
        runtime::RenderTextureHandle texture;
        runtime::RenderDrawList draw_list;
        std::array<runtime::RenderDrawList, kFrontEndVisibleCharacters>
            selection_draw_lists;
    };

    using Sandbox3DNpcRuntime = SandboxCheckpointNpc;

    struct RemotePeerPoseSlot final
    {
        UploadedIsoActorGpu actor_gpu{};
        std::size_t active_clip_index = 0U;
        float last_eval_time = -1.0F;
        gameplay::ActorPoseBlendState pose_blend{};
    };

    struct Sandbox3DState
    {
        static constexpr std::size_t kMaximumSandboxNpcs = SandboxCheckpoint::kMaximumSandboxNpcs;
        static constexpr std::size_t kMaximumSandboxTriggers = SandboxCheckpoint::kMaximumSandboxTriggers;
        static constexpr std::size_t kMaxVisibleSandboxProjectiles = 8U;
        static constexpr std::size_t kMaximumSandboxRemotePeers = 3U;
        static constexpr std::size_t kSandboxDynamicMeshReserve =
            1U + kMaximumSandboxNpcs + kMaximumSandboxTriggers +
            kMaxVisibleSandboxProjectiles + kMaximumSandboxRemotePeers;
        static constexpr std::size_t kMaximumSandboxEnvironmentMeshes =
            runtime::kMaximumRenderMeshDrawsPerFrame - kSandboxDynamicMeshReserve;
        // Keep four spare environment draws for mesh splitting or unmapped UVs.
        static constexpr std::size_t kMaximumSandboxLevelTextures =
            kMaximumSandboxEnvironmentMeshes - 4U;
        static_assert(kMaximumSandboxLevelTextures <= 65535U);
        static_assert(kMaximumSandboxLevelTextures >= 715U);

        Sandbox3DCameraMode camera_mode = Sandbox3DCameraMode::ThirdPersonFollow;
        runtime::FreeFlyPose free_fly_pose{};
        float free_fly_move_speed = 18.0F;
        float follow_distance = 16.0F;
        float follow_height = 8.0F;
        float follow_pitch_offset = 0.0F;
        float smoothed_mouse_dx = 0.0F;
        float smoothed_mouse_dy = 0.0F;
        bool mouse_look_captured = false;
        bool player_crouching = false;
        bool player_sprinting = false;
        bool player_aiming = false;
        bool aim_toggle_latched = false;
        bool aim_button_was_held = false;
        bool crouch_toggle_latched = false;
        bool crouch_button_was_held = false;
        bool sprint_toggle_latched = false;
        bool sprint_button_was_held = false;
        void ResetInputToggleLatches() noexcept
        {
            aim_toggle_latched = false;
            aim_button_was_held = false;
            crouch_toggle_latched = false;
            crouch_button_was_held = false;
            sprint_toggle_latched = false;
            sprint_button_was_held = false;
        }
        float camera_stance_height_offset = 0.0F;
        float camera_sprint_distance_offset = 0.0F;
        float camera_air_height_offset = 0.0F;
        float camera_aim_blend = 0.0F;
        float aspect_ratio = 640.0F / 448.0F;
        float fov_radians = 1.0471976F;
        float near_plane = 0.25F;
        float far_plane = 400.0F;

        float player_yaw = 0.0F;
        gameplay::CharacterState player_state{};
        gameplay::CharacterControllerParams player_params{};
        gameplay::HealthState player_health{};
        gameplay::WeaponParams player_weapon_params{};
        gameplay::WeaponState player_weapon{};
        gameplay::InventoryLoadout loadout{};
        std::uint32_t blocked_empty_shots = 0U;
        std::uint32_t reload_count = 0U;

        runtime::InputBindingProfile input_profile{};
        bool input_profile_conflict_free = false;
        // Coalesce taps between fixed simulation steps. These belong to this
        // presentation only and never travel in a checkpoint or level switch.
        struct PendingPresses
        {
            bool jump = false;
            bool cover = false;
            bool throw_item = false;
            bool fire = false;
        } pending_presses{};

        std::optional<runtime::AudioMixer> audio_mixer{};
        runtime::AudioClipHandle fire_cue_clip{};
        runtime::AudioClipHandle objective_cue_clip{};
        runtime::AudioClipHandle jump_cue_clip{};
        runtime::AudioClipHandle land_cue_clip{};
        runtime::AudioClipHandle footstep_cue_clip{};
        runtime::AudioClipHandle hit_cue_clip{};
        std::array<std::int16_t, 2048U> audio_mix_scratch{};
        std::uint32_t audio_voices_triggered = 0U;
        std::uint64_t audio_mixed_frames = 0U;
        std::uint64_t audio_nonzero_samples = 0U;
        std::uint32_t audio_jump_cues_triggered = 0U;
        std::uint32_t audio_land_cues_triggered = 0U;
        std::uint32_t audio_footstep_cues_triggered = 0U;
        std::uint32_t audio_hit_cues_triggered = 0U;
        std::uint32_t audio_weapon_switch_cues_triggered = 0U;
        std::uint32_t audio_dry_fire_cues_triggered = 0U;
        std::uint32_t audio_crouch_cues_triggered = 0U;
        bool prev_player_crouching = false;
        float footstep_distance_accum = 0.0F;
        bool footstep_left_next = true;
        bool uses_cooked_audio_clip = false;

        // Live lock-free SPSC hardware playback stream attached to SdlAudioService
        // during --3d-sandbox play and detached cleanly before destruction/swap.
        std::unique_ptr<runtime::AudioMixStream> realtime_audio_stream{};
        runtime::AudioClipHandle rt_fire_cue_clip{};
        runtime::AudioClipHandle rt_reload_cue_clip{};
        runtime::AudioClipHandle rt_throw_cue_clip{};
        runtime::AudioClipHandle rt_detonate_cue_clip{};
        runtime::AudioClipHandle rt_objective_cue_clip{};
        runtime::AudioClipHandle rt_jump_cue_clip{};
        runtime::AudioClipHandle rt_land_cue_clip{};
        runtime::AudioClipHandle rt_footstep_cue_clip{};
        runtime::AudioClipHandle rt_hit_cue_clip{};
        bool realtime_audio_attached = false;
        std::uint64_t realtime_audio_enqueued = 0U;
        LevelAudioPreview audio_preview{};
        LevelAudioAction level_details_hover_action = LevelAudioAction::None;
        // Directory-only references bound to the mount that made them. Rebuilt with the
        // scene on every level switch; the service rejects a foreign or re-mounted source.
        std::optional<content::LevelAudioIndex> audio_index{};
        struct SpatialAmbientEmitter final
        {
            asset::Float3IR position{};
            runtime::AudioClipHandle mixer_clip{};
            runtime::AudioClipHandle rt_clip{};
            float cooldown_remaining_seconds = 0.0F;
            float last_gain = 0.0F;
            float last_pan = 0.0F;
            bool last_occluded = false;
        };
        std::vector<SpatialAmbientEmitter> ambient_emitters{};
        std::uint32_t spatial_emitter_triggers = 0U;
        std::uint32_t spatial_emitter_occluded_triggers = 0U;

        using ZoneTrigger = SandboxCheckpointTrigger;
        using Checkpoint = SandboxCheckpoint;

        std::optional<gameplay::MissionGraphRuntime> mission_graph{};
        bool uses_manifest_objectives = false;
        Sandbox3DViewMode view_mode = Sandbox3DViewMode::Diagnostics;
        bool level_details_open = false;
        bool level_browser_open = false;
        bool level_browser_dirty = false;
        bool level_view_requested = false;
        std::array<BrowserBookmark, kMaxBriefingScenes> level_bookmarks{};
        bool level_deploy_failed = false;
        float level_preview_seconds = 0.0F;
        bool common_models_selected = false;
        bool common_inventory_attempted = false;
        std::optional<content::MountedModelInventory> common_inventory{};
        bool model_inventory_attempted = false;
        std::optional<content::MountedModelInventory> model_inventory{};
        // Counts only. The entries travel with the same ordered level list
        // on a successful switch, never to a newly mounted source.
        std::array<std::optional<content::MountedModelInventory>, kMaxBriefingScenes>
            level_model_counts{};
        template <class Inspect>
        [[nodiscard]] std::optional<content::MountedModelInventory> InspectLocalModels(Inspect inspect)
        {
            // A failed index lookup also returns zero. Require an exact
            // code match before touching even the first slot.
            const bool indexed = active_level_index < level_model_counts.size() &&
                active_level_index < available_level_codes.size() && !active_level_code.empty() &&
                available_level_codes[active_level_index] == active_level_code;
            if (indexed && level_model_counts[active_level_index])
                return level_model_counts[active_level_index];

            const auto result = inspect(std::string_view{active_level_code});
            if (!result)
                return std::nullopt;
            // Only complete scans survive a switch. A return visit can
            // retry a read failure or a partial result.
            if (indexed && !result->truncated && result->failed == 0U &&
                result->archive_failures == 0U && result->archive_skipped == 0U)
                level_model_counts[active_level_index] = *result;
            return *result;
        }
        [[nodiscard]] const std::optional<content::MountedModelInventory>& SelectedModels() const noexcept
        {
            return common_models_selected ? common_inventory : model_inventory;
        }
        runtime::RenderTextureHandle details_texture{};
        runtime::RenderDrawList details_draw_list{};
        runtime::FreeFlyPose inspection_pose{};
        // The status borrows a static message and expires in inspection time.
        std::string_view bookmark_status{};
        float bookmark_seconds = 0.0F;
        gameplay::MissionGraphDefinition mission_graph_definition{};
        std::uint32_t last_published_objective_mask = 0U;
        std::uint32_t mission_total_phases = 2U;
        std::array<std::uint32_t, gameplay::kMaxMissionObjectives> mission_node_phases{};
        std::array<bool, gameplay::kMaxMissionObjectives> mission_node_required{};
        std::array<std::uint32_t, gameplay::kMaxMissionObjectives>
            mission_node_trigger_zone_ids{};
        std::uint32_t mission_optional_node_id = 3U;
        std::optional<Checkpoint> saved_checkpoint{};
        std::optional<SandboxSceneId> checkpoint_scene{};
        std::optional<SandboxStartLayout> alternate_start{};
        std::optional<SandboxCheckpointOwner> checkpoint_owner{};
        bool checkpoint_prompt_open = false;
        bool checkpoint_shortcut_visible = false;
        std::string_view checkpoint_status{};
        float checkpoint_seconds = 0.0F;
        std::uint32_t checkpoint_capture_count = 0U;
        std::uint32_t checkpoint_restore_count = 0U;
        std::array<ZoneTrigger, kMaximumSandboxTriggers> triggers{};
        std::uint32_t trigger_count = 0U;

        std::vector<gameplay::CoverSegment> cover_segments{};
        std::vector<gameplay::CoverSegment> floor_cover_scratch{};
        bool player_in_cover = false;
        std::optional<std::uint32_t> active_cover_segment_index{};
        gameplay::CoverHeight active_cover_height = gameplay::CoverHeight::LowCover;
        std::uint32_t cover_blocked_shots = 0U;
        bool uses_scene_manifest = false;

        std::array<Sandbox3DNpcRuntime, kMaximumSandboxNpcs> npcs{};
        std::uint32_t npc_count = 0U;

        std::vector<gameplay::CollisionTriangle> collision_triangles{};
        gameplay::SpatialBvh collision_bvh{};
        MountedCameraGeometry camera_geometry{};
        // Retained per-step broadphase scratch buffers so player, NPC, and hitscan
        // steps do not reallocate collision candidate vectors every frame.
        std::vector<std::uint32_t> bvh_query_scratch{};
        std::vector<gameplay::CollisionTriangle> player_nearby_scratch{};
        std::vector<gameplay::CollisionTriangle> npc_nearby_scratch{};
        std::vector<gameplay::CollisionTriangle> hitscan_occluder_scratch{};
        asset::Float3IR active_camera_eye{};
        bool follow_camera_clipped = false;

        std::array<runtime::RenderMeshHandle,
            runtime::kMaximumRenderMeshDrawsPerFrame>
            environment_mesh_handles{};
        std::array<asset::Matrix4x4IR,
            runtime::kMaximumRenderMeshDrawsPerFrame>
            environment_local_to_world{};
        std::array<runtime::RenderMeshColorRgba8,
            runtime::kMaximumRenderMeshDrawsPerFrame>
            environment_colors{};
        std::array<std::uint16_t, runtime::kMaximumRenderMeshDrawsPerFrame>
            environment_texture_indices{};
        std::array<runtime::RenderMeshBlendMode, runtime::kMaximumRenderMeshDrawsPerFrame>
            environment_blend_modes{};
        std::array<bool, runtime::kMaximumRenderMeshDrawsPerFrame>
            environment_fog_enabled{};
        std::array<bool, runtime::kMaximumRenderMeshDrawsPerFrame>
            environment_spherical_reflection{};
        std::size_t environment_mesh_count = 0U;
        // Retained per-frame draw-command scratch pre-reserved to
        // kMaximumRenderMeshDrawsPerFrame at scene creation so draw-list
        // rebuilds avoid 60+ KB stack frames and perform zero per-frame allocations.
        std::vector<runtime::RenderMeshDrawCommand> draw_command_scratch{};

        runtime::RenderTextureHandle environment_texture_handle{};
        std::array<runtime::RenderTextureHandle, kMaximumSandboxLevelTextures>
            extra_environment_texture_handles{};
        std::size_t extra_environment_texture_count = 0U;
        runtime::RenderTextureHandle hud_texture_handle{};
        std::optional<content::LoadedSkinnedActorBundle> iso_actor_bundle{};
        std::optional<content::LoadedSkinnedActorBundle> iso_npc_bundle{};
        runtime::RenderTextureHandle iso_actor_texture_handle{};
        UploadedIsoActorGpu iso_player_gpu{};
        UploadedIsoActorGpu iso_npc_gpu{};
        struct SandboxIsoNpcVariant final
        {
            static constexpr std::size_t kMaxExtraPoseSlots = 3U;
            std::string model_stem{};
            std::optional<content::LoadedSkinnedActorBundle> bundle{};
            UploadedIsoActorGpu actor_gpu{};
            std::array<UploadedIsoActorGpu, kMaxExtraPoseSlots> extra_pose_gpus{};
            std::size_t pose_slot_count = 1U;
            std::array<std::uint8_t, 6U> bucket_to_slot{0U, 0U, 0U, 0U, 0U, 0U};
            std::array<std::size_t, 4U> slot_clip_indices{0U, 0U, 0U, 0U};
            std::array<float, 4U> slot_eval_times{-1.0F, -1.0F, -1.0F, -1.0F};
            std::array<gameplay::ActorPoseBlendState, 4U> slot_pose_blends{};
            float anim_time = 0.0F;
            std::size_t active_clip_index = 0U;
        };
        static constexpr std::size_t kMaxSandboxNpcActorVariants = 4U;
        std::array<SandboxIsoNpcVariant, kMaxSandboxNpcActorVariants> npc_actor_variants{};
        std::size_t npc_actor_variant_count = 0U;
        std::array<std::string, kMaximumSandboxNpcs> npc_model_stems{};
        std::array<std::uint8_t, kMaximumSandboxNpcs> npc_variant_indices{};
        std::array<gameplay::NpcVisualReloadState, kMaximumSandboxNpcs> npc_visual_reload_states{};
        std::uint32_t npc_reload_pose_transitions = 0U;
        // Transient player .SKA blend & sidecar .GUN telemetry strictly outside
        // SandboxCheckpoint / ComputeSandboxSceneId so checkpoint determinism is untouched.
        gameplay::ActorPoseBlendState iso_player_pose_blend{};
        gameplay::PlayerTravel player_travel{};
        gameplay::ActorPoseBlendState leg_pose_blend{};
        std::size_t active_player_clip_index = 0U;
        float last_step_dt_seconds = 1.0F / 60.0F;
        float player_reload_anim_remaining_seconds = 0.0F;
        gameplay::RecoilKickState recoil_kick_state{};
        std::uint32_t recoil_shot_sequence = 0U;
        bool weapon_curves_loaded = false;
        std::array<content::WeaponMeshArchetype, 3U> sidecar_slot_weapon_archetypes{
            content::WeaponMeshArchetype::Carbine,
            content::WeaponMeshArchetype::Sidearm,
            content::WeaponMeshArchetype::Gadget,
        };
        std::array<bool, 3U> sidecar_slot_weapon_from_gun{false, false, false};
        std::array<float, 3U> sidecar_slot_weapon_reload_durations{0.0F, 0.0F, 0.0F};
        std::array<float, 3U> sidecar_slot_weapon_spread_radians{0.0F, 0.0F, 0.0F};
        std::array<float, 3U> sidecar_slot_weapon_recoil_kick_radians{0.0F, 0.0F, 0.0F};
        std::array<float, 3U> sidecar_slot_weapon_effective_range{0.0F, 0.0F, 0.0F};
        std::array<float, 3U> sidecar_slot_weapon_base_damage{0.0F, 0.0F, 0.0F};
        std::array<float, 3U> sidecar_slot_weapon_fire_interval{0.0F, 0.0F, 0.0F};
        runtime::RenderDrawList hud_draw_list{};
        std::vector<std::byte> hud_pixels{};
        std::string hud_last_text{};
        std::uint64_t hud_update_count = 0U;
        // Static-literal audio caption badge (e.g. "SFX:FIRE", "SFX:HIT", "SFX:ALERT", "SFX:CLIP")
        // shown inside the existing 448x64 sandbox HUD strip when audio_cue_captions is enabled.
        std::string_view audio_caption_badge{};
        float audio_caption_seconds = 0.0F;
        runtime::RenderMeshHandle player_mesh_handle{};
        std::size_t player_mesh_slot_index = 0U;
        std::uint32_t player_mesh_palette_band = 0U;
        runtime::RenderMeshHandle npc_mesh_handle{};
        std::size_t npc_mesh_slot_index = 0U;
        std::uint32_t npc_mesh_palette_band = 1U;
        // Distinct combat-ready alert/chasing NPC mesh posed with raised weapon
        // (aim_blend = 1.0F) in Band 2 (crimson), lazily allocated while any
        // living NPC is Alerted or Chasing and re-posed at a capped ~15 Hz rate
        // while moving (static when standing still).
        runtime::RenderMeshHandle npc_alert_mesh_handle{};
        float npc_alert_mesh_last_anim_time = -1.0F;
        float npc_alert_mesh_last_walk_blend = -1.0F;
        // Distinct neutralized NPC mesh shaded in Band 3 (slate) so neutralized
        // and living NPCs never share the wrong albedo band simultaneously.
        runtime::RenderMeshHandle npc_neutralized_mesh_handle{};
        runtime::RenderMeshHandle trigger_mesh_handle{};
        runtime::RenderMeshHandle projectile_mesh_handle{};
        struct RemotePeerSkinCache
        {
            bool valid = false;
            float anim_phase = 0.0F;
            std::uint8_t flags = 0U;
            std::uint32_t palette_band = 4U;
        };
        std::array<runtime::RenderMeshHandle, kMaximumSandboxRemotePeers>
            mp_remote_peer_mesh_handles{};
        std::array<RemotePeerSkinCache, kMaximumSandboxRemotePeers>
            mp_remote_peer_skin_cache{};
        std::array<RemotePeerPoseSlot, kMaximumSandboxRemotePeers>
            mp_remote_peer_pose_slots{};

        // Live UDP co-op session runner (M7, strictly clean-room OOPOSE01/OOMP0001).
        std::unique_ptr<multiplayer_net::MpSessionRunner> mp_session{};
        std::array<multiplayer_net::RemotePeerPoseSnapshot, kMaximumSandboxRemotePeers>
            mp_remote_peers{};
        std::size_t mp_remote_peer_count = 0U;
        std::uint32_t mp_local_pose_tick = 0U;
        bool mp_host_mode = false;
        bool mp_client_mode = false;
        std::uint16_t mp_bound_port = 0U;
        std::uint64_t mp_coop_events_sent = 0U;
        std::uint64_t mp_coop_events_received = 0U;
        std::uint32_t mp_shared_objective_mask = 0U;
        std::uint32_t mp_coop_objective_syncs = 0U;
        std::uint32_t mp_remote_projectiles_spawned = 0U;
        std::uint32_t mp_remote_npc_hits_applied = 0U;

        runtime::DiagnosticActorAsset humanoid_actor{};
        runtime::AnimationClip humanoid_idle_clip{};
        runtime::AnimationClip humanoid_walk_clip{};
        runtime::AnimationClip humanoid_crouch_clip{};
        runtime::AnimationClip humanoid_aim_clip{};
        bool skinned_actors_active = false;
        float player_anim_time = 0.0F;
        float player_walk_blend = 0.0F;
        float player_crouch_blend = 0.0F;
        float player_aim_blend = 0.0F;
        bool uses_cooked_animation_clips = false;
        std::uint32_t cooked_animation_clip_count = 0U;
        asset::Float3IR player_skinned_sample_vertex{};
        bool player_skin_dirty = false;
        bool npc_skin_dirty = false;
        std::uint64_t actor_skin_uploads = 0U;

        gameplay::BallisticProjectilePool projectiles{};
        std::array<gameplay::ProjectileHandle, kMaxVisibleSandboxProjectiles>
            tracked_projectiles{};
        std::size_t tracked_projectile_count = 0U;
        std::uint32_t stealth_noise_alerts_triggered = 0U;
        std::uint32_t projectiles_spawned = 0U;
        std::uint32_t projectile_bounces = 0U;
        std::uint32_t throwable_bounce_cues = 0U;
        std::uint32_t projectile_detonations = 0U;
        std::uint32_t projectile_splash_hits = 0U;

        struct SandboxTracerBeam
        {
            asset::Float3IR start{};
            asset::Float3IR end{};
            float remaining_seconds = 0.0F;
            bool hit_target = false;
        };
        static constexpr std::size_t kMaximumSandboxTracers = 4U;
        std::array<SandboxTracerBeam, kMaximumSandboxTracers> tracers{};
        std::uint32_t tracer_count = 0U;
        std::uint32_t tracers_spawned = 0U;

        std::uint32_t player_shots_fired = 0U;
        std::uint32_t player_hits_landed = 0U;
        std::uint32_t npc_shots_fired = 0U;
        bool uses_loaded_level_geometry = false;
        bool uses_cooked_package_geometry = false;
        bool uses_loaded_level_texture = false;
        std::uint32_t loaded_level_texture_width = 0U;
        std::uint32_t loaded_level_texture_height = 0U;
        std::uint32_t loaded_level_cell_count = 0U;
        std::uint32_t loaded_level_rendered_cell_count = 0U;
        std::uint32_t loaded_level_shared_cell_count = 0U;
        std::uint32_t loaded_level_texture_count = 0U;
        std::uint32_t requested_texture_count = 0U;
        std::uint32_t mip_texture_count = 0U;
        std::uint32_t mip_level_count = 0U;
        std::uint64_t mip_logical_bytes = 0U;
        std::uint32_t mip_omitted_count = 0U;
        std::uint32_t fallback_visual_mesh_count = 0U;
        bool uses_loaded_level_audio = false;
        std::uint32_t loaded_level_audio_clip_count = 0U;
        std::string combat_primary_fire_cue_name{};
        std::uint32_t mounted_audio_examined = 0U;
        std::uint32_t mounted_audio_decoded = 0U;
        std::uint32_t mounted_audio_eligible = 0U;
        bool mounted_audio_truncated = false;
        bool mounted_audio_read_failed = false;
        std::uint32_t provisional_visual_mesh_count = 0U;
        std::uint32_t provisional_visual_decoded_cells = 0U;
        std::uint32_t provisional_visual_total_cells = 0U;
        bool uses_provisional_vum_visual_meshes = false;
        bool uses_vum_vertex_lighting = false;
        std::uint32_t provisional_pop_npc_spawn_count = 0U;
        std::uint32_t provisional_pop_nav_node_count = 0U;
        std::uint32_t active_pop_npc_count = 0U;
        std::uint32_t active_pop_patrol_waypoint_count = 0U;
        std::string active_level_code{};
        [[nodiscard]] bool HasMountedGeometry() const noexcept
        {
            return uses_loaded_level_geometry && !uses_cooked_package_geometry &&
                !active_level_code.empty();
        }

        // The mounted visual layer uses +X to the right when facing +Y.
        // Generic left-handed LookAt uses -X for that same Z-up camera.
        [[nodiscard]] float ViewRightSign() const noexcept
        {
            return HasMountedGeometry() && uses_provisional_vum_visual_meshes ? -1.0F : 1.0F;
        }

        [[nodiscard]] asset::Matrix4x4IR OrientView(asset::Matrix4x4IR view) const noexcept
        {
            if (ViewRightSign() < 0.0F)
            {
                // Reflect the full view-space X row, including translation.
                // Source positions, UVs, view depth and overlay blits stay intact.
                for (std::size_t i = 0; i < 4U; ++i)
                    view.row_major[i] = -view.row_major[i];
            }
            return view;
        }
        std::vector<std::string> available_level_codes{};
        std::uint32_t active_level_index = 0U;
        std::uint32_t level_switch_count = 0U;
        runtime::CookedGenerationId cooked_cache_generation = 0U;
        std::uint32_t cooked_reload_count = 0U;
        std::uint32_t campaign_progress_saves = 0U;
        std::uint64_t completed_steps = 0U;
    };

    enum class MountedShooter : std::uint8_t { Player, Npc };

    struct DiagnosticScenePresentation
    {
        std::array<runtime::RenderMeshHandle,
            runtime::kMaximumRenderMeshDrawsPerFrame> mesh_handles{};
        std::size_t mesh_count = 0U;
        std::size_t environment_command_count = 0U;
        runtime::RenderMeshHandle actor_mesh_handle;
        asset::SceneCameraIR camera;
        runtime::RenderMeshDrawList environment_draw_list;
        runtime::RenderMeshDrawList draw_list;
        // Heap-owned staging draw list used by transactional canonical-viewer
        // camera updates so two 60+ KB RenderMeshDrawList values never stack on
        // the caller's frame.
        runtime::RenderMeshDrawList staged_draw_list_scratch;
        runtime::RenderDrawList overlay_draw_list;
        // Non-sandbox mounted-level scene (BuildTexturedLevelScenePresentation). The
        // environment draw list is the whole scene: there is no actor marker, no sandbox
        // state and no overlay. The textures below are owned here and released with the scene.
        bool textured_level_scene = false;
        std::vector<runtime::RenderTextureHandle> level_texture_handles{};
        LevelSceneBounds level_scene_bounds{};
        // Present only when the current draw list includes the local player.
        std::optional<asset::Matrix4x4IR> local_player_clip;
        simulation::Position3 level_scene_last_locomotion{};
        std::uint32_t textured_draw_count = 0U;
        std::uint32_t level_mip_texture_count = 0U;
        std::uint32_t level_mip_level_count = 0U;
        std::uint32_t level_omitted_mip_count = 0U;
        std::uint32_t level_fallback_batch_count = 0U;
        std::uint32_t level_rendered_cell_count = 0U;
        std::uint32_t level_requested_texture_count = 0U;
        std::uint32_t level_total_visual_meshes = 0U;
        std::uint32_t vum_blended_batch_count = 0U;
        std::uint32_t vum_fog_disabled_batch_count = 0U;
        std::uint32_t vum_reflection_batch_count = 0U;
        std::uint32_t vum_micro_detail_batch_count = 0U;
        runtime::RenderSceneAtmosphere scene_atmosphere{};
        std::optional<runtime::RenderClearColorRgba8> scene_clear_color{};
        std::vector<retail::PopCameraPlacement> pop_cameras{};
        std::vector<retail::PopPointLight> pop_point_lights{};
        std::optional<std::size_t> active_pop_camera_index{};
        MountedCameraGeometry camera_geometry{};
        std::vector<std::uint16_t> environment_texture_slots{};
        std::vector<mounted_draw::BatchBounds> environment_bounds{};
        std::vector<std::uint32_t> environment_portal_ids{};
        std::vector<pop_objects::FramedCellPortalSpec> framed_cell_portals{};
        struct PlacedLevelObjectGpuSubmesh final
        {
            runtime::RenderMeshHandle mesh{};
            std::size_t texture_slot = static_cast<std::size_t>(-1);
            runtime::RenderMeshBlendMode blend_mode =
                runtime::RenderMeshBlendMode::OpaqueCutout;
            bool fog_enabled = true;
            std::uint8_t opacity_alpha = 255U;
        };
        struct PlacedLevelObjectGpuMesh final
        {
            std::vector<PlacedLevelObjectGpuSubmesh> submeshes{};
        };
        pop_objects::PopAclPvsIndex pop_acl_pvs{};
        pop_objects::PopPvsQueryScratch pop_pvs_scratch{};
        std::vector<PlacedLevelObjectGpuMesh> level_object_gpu_meshes{};
        std::vector<runtime::RenderTextureHandle> level_object_texture_handles{};
        std::vector<pop_objects::PlacedLevelObjectInstance> level_object_instances{};
        std::uint32_t level_objects_loaded_count = 0U;
        std::uint32_t level_objects_placed_count = 0U;
        std::uint32_t level_objects_pvs_culled_count = 0U;
        // Heap-owned command scratch pre-sized in BuildDiagnosticScenePresentation
        // so canonical camera/actor draw-list rebuilds avoid 60+ KB stack frames
        // and stay allocation-free in steady state.
        std::vector<runtime::RenderMeshDrawCommand> draw_command_scratch{};
        // Heap-owned tactical session, procedural real-time audio stream, and
        // multi-level campaign tracking for non-sandbox mounted textured level
        // scenes. Null for empty-manifest, RetailRequired, canonical viewer,
        // and --3d-sandbox modes.
        struct NonSandboxTacticalRuntime final
        {
            TacticalGameplaySession session{};
            std::unique_ptr<TacticalMissionWorld> mission_world;
            std::optional<TacticalWorldSnapshot> session_checkpoint;
            std::unique_ptr<runtime::AudioMixStream> audio_stream;
            runtime::AudioClipHandle fire_clip{};
            runtime::AudioClipHandle sidearm_fire_clip{};
            runtime::AudioClipHandle dry_fire_clip{};
            runtime::AudioClipHandle reload_clip{};
            runtime::AudioClipHandle hit_clip{};
            runtime::AudioClipHandle alert_clip{};
            runtime::AudioClipHandle footstep_clip{};
            runtime::AudioClipHandle ui_switch_clip{};
            runtime::AudioClipHandle objective_clip{};
            runtime::AudioClipHandle explosion_clip{};
            runtime::AudioClipHandle npc_death_clip{};
            runtime::AudioClipHandle npc_hit_clip{};
            std::string primary_fire_cue_name{};
            std::string sidearm_fire_cue_name{};
            std::string primary_weapon_display_name{};
            std::string sidearm_weapon_display_name{};
            float footstep_cooldown_seconds = 0.0F;
            bool footstep_left_next = false;
            std::uint32_t footsteps_played = 0U;
            std::uint32_t jumps_played = 0U;
            std::uint32_t lands_played = 0U;
            bool audio_attached = false;
            std::uint64_t audio_enqueued = 0U;
            std::uint32_t mounted_audio_clips_loaded = 0U;
            std::uint32_t bnk_audio_cues_loaded = 0U;
            bool weapon_curves_applied = false;
            std::array<content::WeaponMeshArchetype, 3U> slot_weapon_archetypes{
                content::WeaponMeshArchetype::Carbine,
                content::WeaponMeshArchetype::Sidearm,
                content::WeaponMeshArchetype::Gadget,
            };
            std::array<bool, 3U> slot_weapon_from_gun{false, false, false};
            std::array<float, 3U> slot_weapon_reload_durations{0.0F, 0.0F, 0.0F};
            std::uint32_t checkpoint_captures = 0U;
            std::uint32_t checkpoint_restores = 0U;
            bool checkpoint_prompt_open = false;
            bool checkpoint_shortcut_visible = false;
            bool level_details_open = false;
            bool common_models_selected = false;
            bool details_dirty = false;
            bool audio_index_truncated = false;
            bool audio_index_read_failed = false;
            std::unique_ptr<content::LevelAudioIndex> level_audio_index{};
            LevelAudioPreview audio_preview{};
            LevelAudioAction level_details_hover_action = LevelAudioAction::None;
            bool model_inventory_attempted = false;
            std::optional<content::MountedModelInventory> local_model_inventory{};
            bool common_inventory_attempted = false;
            std::optional<content::MountedModelInventory> common_model_inventory{};
            runtime::RenderTextureHandle details_texture{};
            runtime::RenderDrawList details_draw_list{};
            std::array<float, 3> aim_forward{0.0F, 1.0F, 0.0F};
            std::array<float, 3> spawn_aim_forward{0.0F, 1.0F, 0.0F};
            bool mouse_look_captured = false;
            float pending_mouse_dx = 0.0F;
            float pending_mouse_dy = 0.0F;
            bool player_aiming = false;
            float aim_camera_blend = 0.0F;
            float camera_stance_height_offset = 0.0F;
            float cover_peek_shoulder_blend = 0.0F;
            float opposite_shoulder_blend = 0.0F;
            std::optional<std::size_t> locked_npc_index{};
            WaypointTransition waypoint_transition{};
            std::string active_level_code{};
            std::vector<std::string> available_level_codes{};
            std::uint32_t level_switch_count = 0U;
            std::uint32_t campaign_progress_saves = 0U;
            std::unique_ptr<multiplayer_net::MpSessionRunner> mp_session;
            bool mp_is_host = false;
            std::uint16_t mp_bound_port = 0U;
            std::uint32_t mp_local_pose_tick = 0U;
            std::size_t mp_remote_peer_count = 0U;
            std::uint64_t mp_coop_events_sent = 0U;
            std::uint64_t mp_coop_events_received = 0U;
            std::uint32_t mp_last_published_objective_mask = 0U;
            std::uint64_t mp_remote_npc_hits_applied = 0ULL;
            std::uint64_t mp_coop_objective_syncs = 0ULL;
            std::array<RemotePeerPoseSlot, Sandbox3DState::kMaximumSandboxRemotePeers>
                mp_remote_peer_pose_slots{};
            bool uses_cooked_package = false;
            runtime::CookedGenerationId cooked_cache_generation = 0U;
            std::uint32_t cooked_reload_count = 0U;
            std::optional<content::LoadedSkinnedActorBundle> iso_actor_bundle{};
            runtime::RenderMeshHandle iso_actor_mesh_handle{};
            runtime::RenderTextureHandle iso_actor_texture_handle{};
            UploadedIsoActorGpu iso_actor_gpu{};
            float iso_actor_anim_time = 0.0F;
            std::uint32_t iso_actor_triangle_count = 0U;
            std::size_t active_actor_clip_index = 0U;
            gameplay::ActorPoseBlendState iso_actor_pose_blend{};
            gameplay::ActorPoseBlendState leg_pose_blend{};
            float player_reload_anim_remaining_seconds = 0.0F;
            gameplay::RecoilKickState recoil_kick_state{};
            std::uint32_t recoil_shot_sequence = 0U;
            gameplay::CombatAudioCooldownGate combat_audio_gate{};
            bool prev_player_crouching = false;
            struct IsoNpcModelVariant final
            {
                static constexpr std::size_t kMaxExtraPoseSlots = 3U;
                std::string model_stem{};
                std::optional<content::LoadedSkinnedActorBundle> bundle{};
                runtime::RenderMeshHandle mesh_handle{};
                runtime::RenderTextureHandle texture_handle{};
                UploadedIsoActorGpu actor_gpu{};
                std::array<UploadedIsoActorGpu, kMaxExtraPoseSlots> extra_pose_gpus{};
                std::size_t pose_slot_count = 1U;
                std::array<std::uint8_t, 7U> bucket_to_slot{};
                std::array<std::size_t, 4U> slot_clip_indices{0U, 0U, 0U, 0U};
                std::array<float, 4U> slot_eval_times{-1.0F, -1.0F, -1.0F, -1.0F};
                std::array<gameplay::ActorPoseBlendState, 4U> slot_pose_blends{};
                float anim_time = 0.0F;
                std::size_t active_clip_index = 0U;
            };
            static constexpr std::size_t kMaxNpcActorVariants = 4U;
            std::array<IsoNpcModelVariant, kMaxNpcActorVariants> npc_actor_variants{};
            std::size_t npc_actor_variant_count = 0U;
            std::vector<std::uint8_t> npc_variant_indices{};
            std::vector<gameplay::NpcVisualReloadState> npc_visual_reload_states{};
            std::vector<float> npc_last_weapon_cooldowns{};
            std::uint32_t npc_reload_pose_transitions = 0U;
            struct SpatialAmbientEmitter
            {
                asset::Float3IR position{};
                runtime::AudioClipHandle clip{};
                float cooldown_remaining_seconds = 0.0F;
                float last_gain = 0.0F;
                float last_pan = 0.0F;
                bool last_occluded = false;
            };
            std::vector<SpatialAmbientEmitter> ambient_emitters{};
            std::uint32_t spatial_emitter_triggers = 0U;
            std::uint32_t spatial_emitter_occluded_triggers = 0U;
            // Lazy 3D world pickup mesh (uploaded only when mission_world has INV: pickups).
            runtime::RenderMeshHandle pickup_mesh_handle{};
            // Lazy 8-slot tracer beam ring buffer + mesh (uploaded only on first shot).
            struct NonSandboxTracerBeam final
            {
                asset::Float3IR start{};
                asset::Float3IR end{};
                float remaining_seconds = 0.0F;
                bool hit_target = false;
                MountedShooter shooter = MountedShooter::Player;
                // Follows this beam through compaction until the first rendered pose.
                bool pending_rifle_muzzle = false;
                std::optional<std::size_t> pending_npc_index{};
                bool pending_npc_flash = false;
            };
            MountedShooter flash_shooter = MountedShooter::Player;
            static constexpr std::size_t kMaxNonSandboxTracers = 8U;
            std::array<NonSandboxTracerBeam, kMaxNonSandboxTracers> tracers{};
            std::size_t tracer_count = 0U;
            std::uint32_t tracers_spawned = 0U;
            runtime::RenderMeshHandle tracer_mesh_handle{};
            struct NonSandboxVisualThrowable final
            {
                gameplay::ProjectileHandle handle{};
                asset::Float3IR position{};
                asset::Float3IR velocity{};
                float fuse_remaining_seconds = 0.0F;
                bool is_remote = false;
            };
            static constexpr std::size_t kMaxNonSandboxVisualThrowables = 8U;
            std::array<NonSandboxVisualThrowable, kMaxNonSandboxVisualThrowables>
                visual_throwables{};
            std::size_t visual_throwable_count = 0U;
            std::uint32_t throwable_bounce_cues = 0U;
            // Lazy 448x16 live HUD strip (uploaded only when F3 HUD or mission debrief is open).
            runtime::RenderTextureHandle hud_texture_handle{};
            std::vector<std::byte> hud_pixels{};
            runtime::RenderDrawList hud_draw_list{};
            std::string hud_last_text{};
            bool mission_debrief_open = false;
            bool debrief_preview_seeded = false;
            gameplay::DebriefTab debrief_tab = gameplay::DebriefTab::Completed;
            bool hud_dynamic_preview_seeded = false;
            bool hud_gadget_preview_seeded = false;
            bool hud_captions_preview_seeded = false;
            // Timed .SUB cues for this level fed into SubtitleQueue as mission clock advances.
            std::vector<retail::SubCueIR> level_subtitles{};
            std::size_t next_subtitle_index = 0U;
        };
        std::unique_ptr<NonSandboxTacticalRuntime> tactical_runtime;
        std::optional<Sandbox3DState> sandbox;
        // Lazily uploaded ONLY when GraphicsSettings::actor_contact_shadows is enabled
        // (zero startup GPU overhead in PS2 Classic mode; released on disable or teardown).
        runtime::RenderMeshHandle contact_shadow_mesh{};
        runtime::RenderTextureHandle contact_shadow_texture{};
        // Lazily uploaded ONLY when Enhanced PC enhanced_lighting is active on a mounted level.
        runtime::RenderMeshHandle sky_dome_mesh{};
        runtime::RenderTextureHandle sky_dome_texture{};
        // Lazily uploaded ONLY when a shot fires (additive crossed-quad starburst).
        runtime::RenderMeshHandle muzzle_flash_mesh{};
        runtime::RenderTextureHandle muzzle_flash_texture{};
        // Up to 3 ISO weapon meshes (Primary/Sidearm/Gadget) attached to the player hand bone.
        std::array<UploadedIsoWeaponGpu, 3U> player_weapons{};
        std::size_t player_weapon_count = 0U;
        // CPU-retained weapon meshes + textures from the mounted disc for genuine HUD 3D preview.
        std::vector<content::LoadedWeaponMesh> weapon_cpu_meshes{};
    };

    using OpeningMovieAudioScratch = std::array<std::int16_t,
        static_cast<std::size_t>(SdlAudioService::kOpeningMovieQueueCapacityFrames) *
            SdlAudioService::kChannelCount>;

    // Heap-owned fixed producer scratch for one complete native audio-ring refill.
    // Wraps std::unique_ptr<OpeningMovieAudioScratch> (pointer-sized inline) so the
    // 16 KB PCM buffer stays out of OmegaApp value/expected stack storage while
    // keeping zero-allocation playback and range accessors (begin/end/data/size).
    struct OpeningMovieAudioScratchBuffer final
    {
        std::unique_ptr<OpeningMovieAudioScratch> storage;

        OpeningMovieAudioScratchBuffer() noexcept = default;
        explicit OpeningMovieAudioScratchBuffer(
            std::unique_ptr<OpeningMovieAudioScratch> allocated) noexcept
            : storage(std::move(allocated))
        {
        }
        OpeningMovieAudioScratchBuffer(OpeningMovieAudioScratchBuffer&&) noexcept = default;
        OpeningMovieAudioScratchBuffer& operator=(
            OpeningMovieAudioScratchBuffer&&) noexcept = default;
        OpeningMovieAudioScratchBuffer(const OpeningMovieAudioScratchBuffer&) = delete;
        OpeningMovieAudioScratchBuffer& operator=(
            const OpeningMovieAudioScratchBuffer&) = delete;
        ~OpeningMovieAudioScratchBuffer() noexcept = default;

        [[nodiscard]] bool valid() const noexcept { return storage != nullptr; }
        [[nodiscard]] std::int16_t* data() noexcept
        {
            return storage ? storage->data() : nullptr;
        }
        [[nodiscard]] const std::int16_t* data() const noexcept
        {
            return storage ? storage->data() : nullptr;
        }
        [[nodiscard]] std::size_t size() const noexcept
        {
            return storage ? storage->size() : 0U;
        }
        [[nodiscard]] std::int16_t* begin() noexcept { return data(); }
        [[nodiscard]] std::int16_t* end() noexcept
        {
            return storage ? (storage->data() + storage->size()) : nullptr;
        }
        [[nodiscard]] const std::int16_t* begin() const noexcept { return data(); }
        [[nodiscard]] const std::int16_t* end() const noexcept
        {
            return storage ? (storage->data() + storage->size()) : nullptr;
        }
    };

    // Allocated only while the editor is open. A draft keeps failed saves and
    // discarded changes separate from the live SDL bindings.
    struct PcControlsPanel final
    {
        runtime::InputBindingProfile draft{};
        runtime::AccessibilitySettings a11y_draft{};
        runtime::GraphicsSettings graphics_draft{};
        std::size_t page = 0U;
        std::size_t selected = 0U;
        bool secondary = false;
        bool capturing = false;
        PcControlHit hover{};
        bool movies_available = false;
        std::optional<PcMovieBrowser> movies;
        std::string status;
        std::vector<std::byte> pixels;
        runtime::RenderTextureHandle texture{};
        runtime::RenderDrawList draw_list{};
    };

    // Allocated only while the multiplayer lobby panel is open (0 startup GPU
    // overhead). Owns menu state, optional live MpSessionRunner, and modal texture.
    struct PcMpLobbyPanel final
    {
        struct DiscoveredServerRow final
        {
            multiplayer_net::MpIpv4Endpoint endpoint{};
            std::string name{};
            std::string address{};
            std::uint8_t players = 0U;
            std::uint8_t max_players = 4U;
            bool in_match = false;
        };
        static constexpr std::size_t kMaxDiscoveredServers = 4U;

        multiplayer::MpMenuState menu{};
        std::unique_ptr<multiplayer_net::MpSessionRunner> runner;
        bool is_host = false;
        bool local_ready = false;
        std::uint16_t bound_port = 0U;
        PcMpLobbyRegion hover = PcMpLobbyRegion::None;
        std::string status{};
        std::vector<DiscoveredServerRow> discovered_servers{};
        std::size_t selected_server_index = 0U;
        std::vector<std::byte> pixels;
        runtime::RenderTextureHandle texture{};
        runtime::RenderDrawList draw_list{};
        bool dirty = true;
    };

    // Allocated lazily ONLY while the 8-slot Native PC Save Slots panel is open
    // (0 startup GPU overhead; texture released immediately on close or teardown).
    struct PcSaveSlotsPanel final
    {
        std::array<persistence::PcSaveSlotSummary, persistence::kMaxPcSaveSlots> slots{};
        std::size_t selected_slot = 0U;
        PcSaveSlotsHitResult hover{};
        std::string status{};
        std::vector<std::byte> pixels;
        runtime::RenderTextureHandle texture{};
        runtime::RenderDrawList draw_list{};
        bool dirty = true;
    };

    // Allocated lazily ONLY while audio_cue_captions is enabled and
    // subtitle_queue is non-empty (0 startup GPU overhead; released immediately
    // on expiry, disable, or teardown). Never touches hud_pixels 448x64 atlas.
    struct CaptionStripState final
    {
        std::vector<std::byte> pixels;
        runtime::RenderTextureHandle texture{};
        std::string last_line{};
        runtime::SubtitlePriority last_priority = runtime::SubtitlePriority::Action;
        bool last_high_contrast = false;
        std::uint32_t last_ui_scale_percent = runtime::kDefaultAccessibilityUiScalePercent;
    };

    // Allocated lazily ONLY while the Retail Front-End is on the CreateAgent screen
    // with mounted content (0 startup GPU overhead; released immediately on screen leave
    // or shutdown). Renders a rotating 3D ISO agent inside the right-side spotlight window.
    struct CreateAgentTurntableState final
    {
        std::optional<content::LoadedSkinnedActorBundle> bundle{};
        runtime::RenderMeshHandle backdrop_mesh{};
        UploadedIsoActorGpu actor_gpu{};
        std::uint32_t loaded_variant = 0xFFFFFFFFU;
        content::AgentAppearanceSpec loaded_appearance{};
        bool loaded_custom_appearance = false;
        asset::Matrix4x4IR preview_projection = asset::kIdentityMatrix4x4IR;
        float yaw_radians = 3.14159265F - 0.25F;
        float anim_time = 0.0F;
        bool drag_active = false;
        double last_drag_x = 0.0;
        int pill_hover_half = -1;
        int pill_rendered_hover_half = -1;
        runtime::RenderTextureHandle pill_texture{};
        std::uint32_t pill_variant = 0xFFFFFFFFU;
        std::string pill_last_label{};
        bool pill_high_contrast = false;
        std::vector<std::uint8_t> pill_pixels{};
        content::AgentCameraZone current_camera_zone = content::AgentCameraZone::FullBody;
        float current_cam_distance = CreateAgentFraming::kDistance;
        float current_cam_eye_z = CreateAgentFraming::kEyeHeight;
        bool cam_framing_initialized = false;
        runtime::RenderDrawList border_draw_list{};
        runtime::RenderMeshDrawList mesh_draw_list{};
    };

    // Heap-owned telemetry, canonical-viewer HUD scratch, briefing-room session,
    // and interactive-controls editor state. Indirection keeps FrameTimeTracker
    // and panel models out of OmegaApp value/expected stack storage; allocated
    // once at startup before Run.
    struct AppTelemetryAndPanelState final
    {
        runtime::FrameTimeTracker frame_time_tracker{};
        bool telemetry_hud_enabled = false;
        bool ps2_classic_enhanced_hud_enabled = false;
        std::string canonical_viewer_hud_last_text{};
        std::vector<std::byte> canonical_viewer_hud_pixels{};
        BriefingRoomSession briefing_room_session{};
        gameplay::CommandCenterSubViewTab command_center_sub_view_tab =
            gameplay::CommandCenterSubViewTab::Hub;
        bool command_center_show_ranks = false;
        CommandCenterHitResult command_center_hover{};
        InteractiveControlsEditor controls_editor{};
        std::unique_ptr<PcControlsPanel> pc_controls;
        std::unique_ptr<PcMpLobbyPanel> pc_mp_lobby;
        std::unique_ptr<PcSaveSlotsPanel> pc_save_slots;
        struct PcPauseMenuPanel final
        {
            std::uint8_t mode = 0U; // PcPauseMenuMode (0=Main, 1=MissionSelect)
            std::size_t selected_main_index = 0U;
            std::size_t selected_mission_index = 0U;
            std::uint8_t dossier_tab = 0U; // PauseDossierTab (0=Obj, 1=Brief, 2=Loadout, 3=Agency)
            bool loadout_modify_subview = false; // Loadout tab: false=EQSETUP, true=EQMODIFY
            std::optional<std::uint8_t> loadout_preview_slot{}; // Read-only slot preview (0..2)
            PcPauseMenuHitResult hover{};
            struct MissionRow final
            {
                std::string code{};
                bool completed = false;
                std::uint32_t best_time_ms = 0U;
            };
            std::vector<MissionRow> missions{};
            profiles::CampaignSummary campaign_summary{};
            bool has_campaign_summary = false;
            std::vector<std::uint8_t> pixels;
            runtime::RenderTextureHandle texture{};
            runtime::RenderDrawList draw_list{};
            std::uint64_t last_state_hash = 0ULL;
            bool has_hash = false;
            bool last_disc_composed = false;
            bool dirty = true;
        };
        std::unique_ptr<PcPauseMenuPanel> pc_pause_menu;
        struct PcDebriefPanel final
        {
            std::vector<std::uint8_t> pixels;
            runtime::RenderTextureHandle texture{};
            runtime::RenderDrawList draw_list{};
            PcDebriefHitResult hover{};
            std::uint64_t last_state_hash = 0ULL;
            bool has_hash = false;
        };
        std::unique_ptr<PcDebriefPanel> pc_debrief;
        struct IpcaPreviewPanel final
        {
            std::vector<std::byte> pixels;
            runtime::RenderTextureHandle texture{};
            runtime::RenderDrawList draw_list{};
            std::uint32_t width = 0U;
            std::uint32_t height = 0U;
            IpcaPreviewViewMode built_mode = IpcaPreviewViewMode::None;
            std::string built_level_code{};
            runtime::UiThemeStyle built_ui_style = runtime::UiThemeStyle::CustomIpca;
            bool built_high_contrast = false;
            bool built_vanilla_font_valid = false;
            std::size_t built_selected_mission_index = 0U;
            std::uint64_t built_campaign_hash = 0ULL;
            gameplay::CommandCenterSubViewTab built_command_center_tab =
                gameplay::CommandCenterSubViewTab::Hub;
            bool built_command_center_show_ranks = false;
        };
        std::unique_ptr<IpcaPreviewPanel> ipca_preview;
        struct VanillaCommandCenterPanel final
        {
            std::vector<std::uint8_t> pixels{};
            runtime::RenderTextureHandle texture{};
            runtime::RenderDrawList draw_list{};
            std::uint32_t width = 0U;
            std::uint32_t height = 0U;
            std::uint64_t last_state_hash = 0ULL;
            bool has_hash = false;
        };
        std::unique_ptr<VanillaCommandCenterPanel> vanilla_command_center;
        IpcaPreviewViewMode ipca_preview_mode = IpcaPreviewViewMode::None;
        bool pause_preview_opened = false;
        bool modal_preview_opened = false;
        struct EnhancedHudOverlayState final
        {
            std::vector<std::uint8_t> pixels;
            runtime::RenderTextureHandle texture{};
            runtime::RenderDrawList draw_list{};
            std::uint64_t last_state_hash = 0ULL;
            bool has_hash = false;
        };
        std::unique_ptr<EnhancedHudOverlayState> enhanced_hud;
        struct CachedVanillaUiFont final
        {
            std::vector<VanillaGlyphUvRect> glyphs{};
            float space_advance_px = 0.0F;
            std::vector<std::uint8_t> atlas_rgba8{};
            std::uint32_t atlas_width = 0U;
            std::uint32_t atlas_height = 0U;
            bool loaded = false;
            bool attempted = false;
            bool disk_load_attempted = false;
        };
        std::unique_ptr<CachedVanillaUiFont> vanilla_ui_font;
        struct CachedVanillaDiscUiBundles final
        {
            std::optional<content::FrontEndScreenBundle> command_center{};
            std::optional<content::FrontEndScreenBundle> in_game_base{};
            std::optional<content::FrontEndScreenBundle> in_game_pause{};
            std::optional<content::FrontEndScreenBundle> mission_summary{};
            std::optional<content::RetailArcadeHudBundle> arcade_hud{};
            std::optional<content::FrontEndScreenBundle> options_menu{};
            std::optional<content::FrontEndScreenBundle> options_advanced{};
            std::optional<content::FrontEndScreenBundle> agent_menu{};
            std::optional<content::FrontEndScreenBundle> shell_modal{};
            std::optional<content::FrontEndScreenBundle> mp_join_lobby{};
            std::optional<content::FrontEndScreenBundle> briefing_screen{};
            std::optional<content::FrontEndScreenBundle> equip_setup_screen{};
            std::optional<content::FrontEndScreenBundle> equip_modify_screen{};
            std::optional<content::FrontEndScreenBundle> stats_screen{};
            std::optional<content::FrontEndScreenBundle> medals_screen{};
            std::optional<content::FrontEndScreenBundle> dossiers_screen{};
            std::optional<content::FrontEndScreenBundle> ranks_screen{};
            std::vector<std::uint8_t> options_backdrop_rgba8{};
            std::uint32_t options_backdrop_w = 0U;
            std::uint32_t options_backdrop_h = 0U;
            std::vector<std::uint8_t> options_advanced_backdrop_rgba8{};
            std::uint32_t options_advanced_backdrop_w = 0U;
            std::uint32_t options_advanced_backdrop_h = 0U;
            std::vector<std::uint8_t> agent_backdrop_rgba8{};
            std::uint32_t agent_backdrop_w = 0U;
            std::uint32_t agent_backdrop_h = 0U;
            std::vector<std::uint8_t> shell_backdrop_rgba8{};
            std::uint32_t shell_backdrop_w = 0U;
            std::uint32_t shell_backdrop_h = 0U;
            std::vector<std::uint8_t> mp_lobby_backdrop_rgba8{};
            std::uint32_t mp_lobby_backdrop_w = 0U;
            std::uint32_t mp_lobby_backdrop_h = 0U;
            bool disk_load_attempted = false;
            bool arcade_hud_load_attempted = false;
            bool in_game_pause_load_attempted = false;
            bool options_load_attempted = false;
            bool options_advanced_load_attempted = false;
            bool agent_load_attempted = false;
            bool shell_load_attempted = false;
            bool mp_lobby_load_attempted = false;
            bool briefing_load_attempted = false;
            bool equip_setup_load_attempted = false;
            bool equip_modify_load_attempted = false;
            bool stats_load_attempted = false;
            bool medals_load_attempted = false;
            bool dossiers_load_attempted = false;
            bool ranks_load_attempted = false;
        };
        std::unique_ptr<CachedVanillaDiscUiBundles> vanilla_disc_ui;
        std::unique_ptr<CreateAgentTurntableState> create_agent_turntable;
        std::vector<multiplayer_net::MpIpv4Endpoint> mp_discovery_probe_targets{};
        std::uint16_t mp_discovery_broadcast_port = 0U;
        runtime::SubtitleQueue subtitle_queue{};
        std::unique_ptr<CaptionStripState> caption_strip;
        runtime::RenderDrawList caption_overlay_draw_list{};
        std::vector<retail::SubCueIR> movie_subtitles{};
        std::size_t next_movie_subtitle_index = 0U;
        std::uint64_t movie_subtitle_elapsed_ms = 0ULL;
        std::optional<std::filesystem::path> resolved_input_profile_path{};
        std::optional<std::filesystem::path> resolved_runtime_config_path{};
        // Heap-owned per-frame packet scratch allocated once at startup so
        // RunLoop keeps the 60+ KB RenderFramePacket off the call stack while
        // preserving zero per-frame heap allocations.
        runtime::RenderFramePacket render_frame_packet_scratch{};
    };

    // [game/main/render thread, startup] Validates the complete scene-to-command projection before
    // publishing any app-owned presentation. Every successfully uploaded prefix is released if a
    // later upload or draw-list validation fails.
    struct LoadedLevelSandboxAssets;

    // [game/main/render thread, startup] Uploads the mounted level's matched VUM batches and
    // textures (the same assets the 3D sandbox shows) as a plain scene, with a camera framed
    // from the batch bounds. Returns a null presentation when the level has no textured batches
    // (the caller then keeps the untextured .COL scene). Every uploaded texture and mesh is
    // released when any later step fails.
    [[nodiscard]] static std::expected<std::unique_ptr<DiagnosticScenePresentation>,
        std::string>
    BuildTexturedLevelScenePresentation(
        SdlGpuHost& host, const LoadedLevelSandboxAssets& assets, runtime::LogService* log);
    [[nodiscard]] static std::expected<std::unique_ptr<DiagnosticScenePresentation>,
        std::string>
    BuildCookedNonSandboxPresentation(
        SdlGpuHost& host, const runtime::CookedSandboxScene& cooked_scene,
        const LoadedLevelSandboxAssets* loaded_assets, runtime::LogService* log);
    [[nodiscard]] static std::expected<std::unique_ptr<DiagnosticScenePresentation>,
        std::string>
    BuildDiagnosticScenePresentation(
        SdlGpuHost& host, const asset::SceneIR& scene,
        runtime::RenderMeshRasterMode raster_mode =
            runtime::RenderMeshRasterMode::Fill,
        bool box_project_uvs = false,
        runtime::RenderTextureHandle surface_texture = {});
    struct SandboxBoxProjectedMesh
    {
        std::vector<asset::Float3IR> positions;
        std::vector<std::array<float, 2>> uvs;
        std::vector<std::uint32_t> triangle_indices;
    };

    // [any thread; reentrant] Unindexes triangle geometry and projects each
    // face along the two non-dominant axes of its face normal so vertical walls
    // and horizontal floors receive square checker UVs.
    [[nodiscard]] static std::expected<SandboxBoxProjectedMesh, std::string>
    BuildSandboxBoxProjectedMesh(
        std::span<const asset::Float3IR> positions,
        std::span<const std::uint32_t> triangle_indices,
        float uv_scale = 0.125F);

    struct LoadedLevelSandboxAssets;

    // [game/main thread; no concurrent use] Fail-soft extraction of optional
    // expanded level/cooked environment texture, decoded level audio clips, and
    // provisional VUM/POP diagnostic counts into heap-owned storage.
    [[nodiscard]] static std::unique_ptr<LoadedLevelSandboxAssets>
    BuildLoadedLevelSandboxAssetsFromParts(
        const content::GameDataService* game_data,
        const asset::LevelManifestIR* manifest,
        const content::LevelTextureStore* tex_store,
        const runtime::CookedSandboxScene* cooked_scene,
        runtime::LogService* log,
        const asset::CookedAssetPackage* cooked_package = nullptr,
        const asset::LevelContentIR* level_content = nullptr,
        bool preview_audio = false, bool visual_only = false,
        std::uint32_t agent_variant_index = 0U,
        const content::AgentAppearanceSpec* custom_agent_appearance = nullptr,
        const content::AgentCustomizationCatalog* cached_agent_catalog = nullptr);
    // [game/main/render thread] Replaces the untextured .COL scene with the textured one
    // when the adopted level has textured batches. False (and nothing published) when it
    // does not or when any step fails; failure leaves no uploaded handle behind.
    [[nodiscard]] bool TryAdoptTexturedLevelScene() noexcept;
    [[nodiscard]] static std::unique_ptr<LoadedLevelSandboxAssets>
    BuildLoadedLevelSandboxAssets(
        const runtime::ContentStartupState* content,
        const runtime::CookedSandboxScene* cooked_scene,
        runtime::LogService* log,
        const asset::CookedAssetPackage* cooked_package = nullptr,
        bool preview_audio = false,
        std::uint32_t agent_variant_index = 0U,
        const content::AgentAppearanceSpec* custom_agent_appearance = nullptr,
        const content::AgentCustomizationCatalog* cached_agent_catalog = nullptr);

    struct SandboxFollowCameraRig
    {
        asset::Float3IR eye{};
        asset::Float3IR target{};
        bool clipped = false;
    };

    // [any thread; reentrant] Shared ThirdPersonFollow effective camera offsets
    // and unified BVH-clipped rig used identically across initial build,
    // camera-mode toggle, simulation, and draw-list refresh so Tab
    // Follow->FreeFly continuity stays <= 1e-4F in all stances and under wall
    // clipping while remaining bit-identical when standing, grounded, and un-aimed.
    [[nodiscard]] static float EffectiveSandboxFollowDistance(
        const Sandbox3DState& sb) noexcept;
    [[nodiscard]] static float EffectiveSandboxFollowHeight(
        const Sandbox3DState& sb) noexcept;
    [[nodiscard]] static float EffectiveSandboxFollowLateralOffset(
        const Sandbox3DState& sb) noexcept;
    [[nodiscard]] static SandboxFollowCameraRig ComputeClippedSandboxFollowRig(
        const Sandbox3DState& sb, std::optional<float> start_yaw = std::nullopt) noexcept;
    // [game thread, initialization] Settle one spawn, probing bounded alternatives
    // only when a mounted diagnostic level starts with a severely clipped camera.
    // A budgeted floor trial settles its one candidate without further retries.
    static void SettleSandboxPlayer(Sandbox3DState& sandbox,
        const asset::Float3IR& spawn_origin, float settle_dt,
        std::size_t* trial_budget = nullptr);

    // [game/main/render thread; no concurrent use] Builds the developer-only
    // project-authored --3d-sandbox presentation over loaded spatial geometry or
    // synthetic walkable arena geometry. Rolls back partial GPU uploads on failure.
    [[nodiscard]] static std::expected<std::unique_ptr<DiagnosticScenePresentation>,
        std::string>
    BuildSandbox3DScenePresentation(
        SdlGpuHost& host, const asset::LevelSpatialIR* spatial,
        const runtime::CookedSandboxScene* cooked_scene,
        runtime::LogService* log,
        const LoadedLevelSandboxAssets* loaded_assets, bool offline,
        runtime::AccessibilitySettings accessibility = {});
    // [game/main/render thread; no concurrent use] Takes ownership of one complete
    // content-startup state and builds every level-derived scene presentation from
    // it (canonical level viewer, 3D developer sandbox, or spatial diagnostic
    // scene). Releases any prior presentation first so no GPU generation is leaked.
    // Moving the owning unique_ptr preserves pointee stability for AssetService on
    // initial adoption; subsequent re-adoptions rebuild AssetService cleanly.
    [[nodiscard]] std::expected<void, std::string> AdoptLevelContent(
        std::unique_ptr<runtime::ContentStartupState> content,
        runtime::RenderDrawList scene_overlay_draw_list = {},
        std::optional<runtime::CookedSandboxScene> cooked_sandbox_scene = std::nullopt);
    // [game/main/render thread; no concurrent use] Advances one fixed step of the
    // project-authored --3d-sandbox simulation (camera, locomotion, triggers,
    // objectives, NPC AI, combat) without allocating per step on the hot path.
    [[nodiscard]] std::expected<void, std::string> StepSandbox3DSimulationOnly(
        const Sandbox3DInput& input, float dt);
    // [game/main/render thread; no concurrent use] Recomputes 3D sandbox camera
    // matrices, in-place 2D HUD texture updates, and mesh draw commands without
    // re-uploading any GPU meshes.
    [[nodiscard]] std::expected<void, std::string> RefreshSandbox3DDrawList();
    // [game/render thread] The mounted level owns its cached descriptor counts.
    // The full-frame texture lives only while the panel is visible.
    [[nodiscard]] bool ShowLevelDetails(Sandbox3DState& sandbox);
    [[nodiscard]] bool PublishLevelPanel(Sandbox3DState& sandbox,
        std::span<const std::byte> pixels);
    void HandleInspectionBookmark(Sandbox3DState& sandbox, bool save) noexcept;
    // [game thread] Snapshot only in-memory values. Disk access is confined to
    // the guarded input path for local offline mounted scenes.
    [[nodiscard]] static SandboxCheckpoint SnapshotCheckpoint(const Sandbox3DState& sandbox);
    [[nodiscard]] std::optional<SandboxCheckpointOwner> CurrentCheckpointOwner() const noexcept;
    void DiscardOtherOwnerCheckpoint() noexcept;
    void HandleMountedCheckpoint(bool save);
    [[nodiscard]] std::expected<void, std::string> ApplySandboxCheckpoint(
        Sandbox3DState& sandbox, const SandboxCheckpoint& checkpoint);
    // [game thread] Cache only availability per browser visit. Re-read the
    // selected row before switching, returning an owned and validated pose.
    [[nodiscard]] std::optional<runtime::FreeFlyPose> ReadBrowserView(
        Sandbox3DState& sandbox, std::size_t row) noexcept;
    [[nodiscard]] std::expected<std::string, std::string> DeployBriefingTarget(
        bool require_mounted_view);
    [[nodiscard]] std::expected<std::string, std::string> SwitchSandboxLevel(
        std::string_view level_code, bool require_mounted_view, bool require_player = false);
    void HideLevelDetails(Sandbox3DState& sandbox) noexcept;
    // [game/main thread; no concurrent use] Fail-soft persistence of project-owned
    // sandbox objective progress when a confirmed profile+character exists and the
    // database supports kCampaignProgressKeyBytes. Never fails sandbox play.
    void TryPersistSandboxCampaignProgress() noexcept;
    // [game/main thread; no concurrent use] Fail-soft refresh of the live
    // BriefingRoomSession from CampaignProgressStore when an active confirmed
    // profile+character exists on a wide-key database.
    struct CampaignReadOwner final
    {
        profiles::ProfileId profile_id;
        profiles::CharacterId character_id;
    };
    [[nodiscard]] std::optional<CampaignReadOwner> ResolveCampaignReadOwner(
        bool allow_diagnostic_persisted_fallback) const noexcept;
    void TryRefreshBriefingRoomFromPersistence() noexcept;
    // [game/main thread; no concurrent use] Fail-soft synchronization of the
    // live BriefingRoomSession scene roster to mounted GameDataService level
    // codes (keeping DefaultProjectBriefingScenes intact when empty) and
    // selection sync to the active level code.
    [[nodiscard]] std::string_view RetailFrontEndBundleMissionTitle(
        std::string_view code) const noexcept;
    [[nodiscard]] std::string_view MountedMissionTitle(std::string_view code) const noexcept;
    [[nodiscard]] std::vector<std::string> FormatMissionBriefingLinesForCode(
        std::string_view code, std::size_t max_columns, std::size_t max_lines) const;
    void SyncBriefingRoomToMountedLevels(
        std::span<const std::string> level_codes,
        std::string_view active_level_code) noexcept;
    void SyncBriefingRoomSelectionToLevelCode(
        std::string_view level_code) noexcept;
    // [game/main thread; no concurrent use] Queues one clean-room OOCOOP01
    // gameplay event when the sandbox MP session is running and InMatch.
    [[nodiscard]] static bool QueueCoopEventIfInMatch(
        Sandbox3DState& sandbox, multiplayer::CoopGameplayEvent ev) noexcept;
    [[nodiscard]] static bool QueueNonSandboxCoopEventIfInMatch(
        DiagnosticScenePresentation::NonSandboxTacticalRuntime& rt,
        multiplayer::CoopGameplayEvent ev) noexcept;
    // [game/main thread; no concurrent use] Attaches the active sandbox's
    // lock-free AudioMixStream to SdlAudioService (fail-soft if unavailable).
    void AttachSandbox3DRealtimeAudio() noexcept;
    // [game/main thread; no concurrent use] Inspector preview only. Decodes ONE indexed
    // clip of the active mount, then swaps it into the scene's stream as the single scratch
    // clip while the SDL callback is excluded (DetachRealtimeMixStream ... Attach), the only
    // time AudioMixStream::LoadClip/UnloadClip is legal. Never allocates in the callback.
    // Always leaves the stream attached unless reattachment itself fails (then
    // realtime_audio_attached is cleared and the panel reports NO OUTPUT).
    [[nodiscard]] LevelAudioPreview::LoadResult LoadLevelAudioPreviewClip(
        Sandbox3DState& sandbox, std::size_t ordinal, runtime::AudioClipHandle prior) noexcept;
    // [game/main thread; no concurrent use] Starts the live UDP MpSessionRunner
    // when --mp-host or --mp-join was configured for --3d-sandbox (fail-soft on
    // socket/bind failure so local sandbox play continues cleanly).
    void StartSandbox3DMultiplayerSession() noexcept;
    // [game/main thread; no concurrent use] Applies optional cooked AnimationClip
    // overrides ("idle", "walk", "crouch", "aim") from the active CookedAssetCache
    // snapshot onto `sandbox`, failing soft to procedural clips on missing or
    // skeleton-mismatched chunks and marking actor skins dirty when overrides apply.
    void ApplyCookedSandboxAnimationClips(Sandbox3DState& sandbox) noexcept;
    // [game/main/render thread; no concurrent use] Clears commands before releasing exact resident
    // generations in reverse upload order. The host remains the final cleanup authority.
    void ReleaseDiagnosticScenePresentation() noexcept;
    // [game/main thread; no concurrent use] Non-sandbox mounted textured level
    // tactical gameplay runtime, real-time audio mix stream, tactical input
    // binding upgrade, and transactional level switching.
    void InitializeNonSandboxTacticalRuntime(
        DiagnosticScenePresentation& presentation,
        std::string_view active_level_code,
        std::vector<std::string> available_level_codes,
        const asset::LevelSpatialIR* spatial = nullptr,
        const content::GameDataService* game_data = nullptr,
        std::uint32_t prior_switch_count = 0U,
        std::uint32_t prior_campaign_saves = 0U) noexcept;
    void InitializeCookedNonSandboxTacticalRuntime(
        DiagnosticScenePresentation& presentation,
        const runtime::CookedSandboxScene& cooked_scene,
        std::uint32_t prior_reload_count = 0U,
        std::uint32_t prior_campaign_saves = 0U) noexcept;
    [[nodiscard]] std::expected<runtime::CookedGenerationId, std::string>
    TryReloadCookedNonSandboxPackage();
    void AttachNonSandboxRealtimeAudio() noexcept;
    void UpgradeInputBindingsForTexturedLevelScene() noexcept;
    [[nodiscard]] std::expected<std::string, std::string>
    SwitchNonSandboxTexturedLevel(std::string_view level_code,
        const persistence::PcSaveSlotRecord* saved = nullptr);
    // [game thread] Local PC input editor. Never consumes replay or movie input.
    [[nodiscard]] bool RefreshPcControls();
    // [game/main thread] Read metadata on entry, open only the explicitly
    // selected member on Play. Keep the controls draft and list alive until
    // dismissal even while playback owns input and the frame.
    void OpenPcMovies(PcControlsPanel& panel);
    [[nodiscard]] bool PlayPcMovie(const PcMovieBrowser& browser);
    void HandlePcMovieBrowser(PcControlsPanel& panel, const InputPumpResult& events);
    void HandlePcControls(const InputPumpResult& events);
    void ClosePcControls() noexcept;
    void ApplyAccessibilitySettingsLive(
        const runtime::AccessibilitySettings& next) noexcept;
    void ApplyGraphicsSettingsLive(
        const runtime::GraphicsSettings& next) noexcept;
    void ToggleGraphicsPresetLive() noexcept;
    [[nodiscard]] bool EnsureContactShadowResources(
        DiagnosticScenePresentation& presentation) noexcept;
    void ReleaseContactShadowResources(
        DiagnosticScenePresentation& presentation) noexcept;
    [[nodiscard]] bool EnsureSkyDomeMesh(
        DiagnosticScenePresentation& presentation) noexcept;
    void ReleaseSkyDomeMesh(
        DiagnosticScenePresentation& presentation) noexcept;
    [[nodiscard]] bool EnsureMuzzleFlashResources(
        DiagnosticScenePresentation& presentation) noexcept;
    void ReleaseMuzzleFlashResources(
        DiagnosticScenePresentation& presentation) noexcept;
    [[nodiscard]] bool EnsureNonSandboxTracerMesh(
        DiagnosticScenePresentation::NonSandboxTacticalRuntime& rt) noexcept;
    void SpawnNonSandboxTracer(
        DiagnosticScenePresentation::NonSandboxTacticalRuntime& rt,
        const asset::Float3IR& start, const asset::Float3IR& end,
        bool hit_target, MountedShooter shooter,
        std::optional<std::size_t> npc_index = std::nullopt) noexcept;
    void LoadSandboxNpcActorVariants(
        DiagnosticScenePresentation& presentation) noexcept;
    void LoadSandboxSidecarWeaponCurves(
        DiagnosticScenePresentation& presentation) noexcept;
    void PlayNonSandboxUiSwitchAudio() noexcept;
    void LoadPlayerWeaponsForPresentation(
        DiagnosticScenePresentation& presentation,
        std::string_view level_code,
        bool allow_procedural_fallback) noexcept;
    void ReleasePlayerWeapons(
        DiagnosticScenePresentation& presentation) noexcept;
    [[nodiscard]] bool EnsureNonSandboxPickupMesh(
        DiagnosticScenePresentation::NonSandboxTacticalRuntime& rt) noexcept;
    void RefreshNonSandboxHudStrip(
        DiagnosticScenePresentation& presentation) noexcept;
    void FinalizeNonSandboxCheckpointRestore(
        DiagnosticScenePresentation& presentation,
        std::string_view caption_text) noexcept;
    void CommitSwappedNonSandboxPresentation(
        std::unique_ptr<DiagnosticScenePresentation> candidate) noexcept;
    void ResetTransientGameplayUiOnFrontEndExit() noexcept;
    void LoadMovieSubtitlesForStem(std::string_view movie_stem) noexcept;
    void AdvanceMovieSubtitles(std::uint64_t delta_ms) noexcept;
    void ClearMovieSubtitles() noexcept;
    void ReleaseNonSandboxHudStrip(
        DiagnosticScenePresentation::NonSandboxTacticalRuntime& rt) noexcept;
    // [game/main thread; no concurrent use] Lazy FRONTEND modular agent customization
    // discovery, custom bundle resolution, and save-slot appearance sidecar persistence.
    [[nodiscard]] const content::AgentCustomizationCatalog*
    EnsureAgentCustomizationCatalog() noexcept;
    [[nodiscard]] const std::vector<content::LoadedWeaponDatabaseEntry>*
    EnsureWeaponsDatabase(const content::GameDataService* game_data) noexcept;
    [[nodiscard]] content::AgentAppearanceSpec EffectiveCustomAgentAppearance(
        std::uint32_t packed_variant) const noexcept;
    [[nodiscard]] bool ShouldUseCustomAgentAppearance(
        std::uint32_t packed_variant) noexcept;
    [[nodiscard]] std::expected<content::LoadedSkinnedActorBundle, content::GameDataError>
    LoadPlayerAgentBundle(std::string_view level_code,
        content::ActorClipSource clip_source,
        std::optional<std::uint32_t> variant_override = std::nullopt) noexcept;
    void CommitCustomAgentAppearance(const content::AgentAppearanceSpec& spec) noexcept;
    [[nodiscard]] bool StepFocusedOrFallbackAgentTrait(
        std::string_view preferred_control,
        std::string_view fallback_control,
        int direction) noexcept;
    void PersistSlotCustomAppearance(std::uint8_t slot_index) noexcept;
    [[nodiscard]] std::optional<content::AgentAppearanceSpec>
    LoadSlotCustomAppearance(std::uint8_t slot_index) const noexcept;
    void EraseSlotCustomAppearance(std::uint8_t slot_index) noexcept;
    void UpdateCreateAgentTurntable(
        float dt_seconds, float manual_yaw_delta = 0.0F) noexcept;
    void ReleaseCreateAgentTurntable() noexcept;
    [[nodiscard]] bool TryLaunchPcSaveSlotFromLoadAgent(
        std::uint8_t slot_index) noexcept;
    [[nodiscard]] bool TryCreateAndDeployAgentFromCreateScreen() noexcept;
    [[nodiscard]] static bool RestoreCandidateSlot(DiagnosticScenePresentation& candidate,
        const persistence::PcSaveSlotRecord& saved) noexcept;
    [[nodiscard]] bool BootTexturedLevelSceneIfNeeded(std::string_view level_code,
        const persistence::PcSaveSlotRecord* saved = nullptr) noexcept;
    [[nodiscard]] bool OpenPauseMenu() noexcept;
    void ClosePauseMenu(bool refresh_hud = true) noexcept;
    [[nodiscard]] bool RefreshPcPauseMenuPanel() noexcept;
    void HandlePcPauseMenuInput(const runtime::InputSnapshot& input_snapshot,
        bool& quit_requested_out,
        const std::optional<PreviewPointerSample>& pointer = std::nullopt);
    [[nodiscard]] bool RefreshPcDebriefPanel() noexcept;
    void HandleNonSandboxDebriefMouseHover(
        const std::optional<PreviewPointerSample>& pointer, bool clear_hover) noexcept;
    void HandleNonSandboxDebriefMouseClick(const PreviewPointerSample& pointer) noexcept;
    struct BriefingRoomMouseOutcome final
    {
        bool consumed = false;
        bool trigger_deploy = false;
        bool trigger_return = false;
    };
    void HandleBriefingRoomMouseHover(
        const std::optional<PreviewPointerSample>& pointer, bool clear_hover) noexcept;
    [[nodiscard]] BriefingRoomMouseOutcome HandleBriefingRoomMouseClick(
        const PreviewPointerSample& pointer) noexcept;
    void ReleasePcDebriefPanel() noexcept;
    [[nodiscard]] bool RefreshIpcaPreviewPanel() noexcept;
    void ReleaseIpcaPreviewPanel() noexcept;
    [[nodiscard]] VanillaDiscPanelStyle BuildVanillaDiscPanelStyle(
        content::RetailUiScreenKey screen_key,
        bool allow_vanilla_disc,
        bool high_contrast) noexcept;
    [[nodiscard]] VanillaCommandCenterViewData BuildVanillaCommandCenterViewData(
        std::string_view fallback_level_code,
        std::uint32_t selected_row,
        std::string& out_code_storage,
        std::string& out_label_storage,
        std::string* out_rank_storage = nullptr,
        std::string* out_stats_storage = nullptr,
        std::string* out_medals_storage = nullptr,
        std::string* out_tab_hint_storage = nullptr) const;
    struct CommandCenterSubViewContent final
    {
        std::string heading{};
        std::string subheading{};
        std::vector<std::string> lines{};
    };
    [[nodiscard]] CommandCenterSubViewContent BuildCommandCenterSubViewContent(
        gameplay::CommandCenterSubViewTab active_tab,
        bool show_ranks,
        const VanillaCommandCenterViewData& data,
        const profiles::CampaignAgencyRankInfo& rank_info,
        const profiles::AgencyMedalSummary& medals_summary,
        std::string_view callsign,
        std::size_t mission_index,
        std::size_t mission_count,
        std::size_t max_lines = 10U) const;
    void LazyLoadVanillaCommandCenterSubViewBundle(
        gameplay::CommandCenterSubViewTab active_tab,
        bool show_ranks = false) noexcept;
    [[nodiscard]] bool TryComposeVanillaCommandCenterSubView(
        gameplay::CommandCenterSubViewTab active_tab,
        bool show_ranks,
        const VanillaCommandCenterViewData& data,
        const profiles::CampaignAgencyRankInfo& rank_info,
        const profiles::AgencyMedalSummary& medals_summary,
        std::string_view callsign,
        std::size_t mission_index,
        std::size_t mission_count,
        std::vector<std::uint8_t>& out_rgba) noexcept;
    [[nodiscard]] bool RefreshVanillaCommandCenterPanel(bool allow_panel = true) noexcept;
    void ReleaseVanillaCommandCenterPanel() noexcept;
    [[nodiscard]] static std::optional<content::OwnedRgba8Texture>
    ExpandSandboxTextureRgba8ForTest(
        const asset::TextureStorageIR& storage, bool mounted_material = false);
    [[nodiscard]] static std::vector<asset::Float3IR>
    EvaluateSkinnedActorNormalsForTest(
        const content::LoadedSkinnedActorBundle& bundle,
        const asset::CookedAnimationClipIR* clip = nullptr,
        float time_seconds = 0.0F);
    void OpenPcControlsDirect(std::uint8_t page, bool open_movies) noexcept;
    void RefreshEnhancedTacticalHud() noexcept;
    void ReleaseEnhancedTacticalHud() noexcept;
    void PushAccessibilityCaption(
        runtime::SubtitlePriority priority, std::string_view speaker,
        std::string_view text,
        std::uint32_t duration_ms = runtime::SubtitleQueue::kDefaultDurationMs) noexcept;
    void RefreshCaptionStrip() noexcept;
    void ReleaseCaptionStrip() noexcept;
    [[nodiscard]] bool RefreshPcMpLobby();
    void HandlePcMpLobby(const InputPumpResult& events);
    void TickPcMpLobby(double dt_seconds);
    [[nodiscard]] bool RefreshPcSaveSlotsPanel();
    void HandlePcSaveSlotsInput(const runtime::InputSnapshot& input_snapshot,
        bool sandbox_mode,
        const std::optional<PreviewPointerSample>& pointer = std::nullopt);
    [[nodiscard]] bool RefreshNonSandboxLevelDetails() noexcept;
    void HideNonSandboxLevelDetails() noexcept;
    void ReleaseNonSandboxLevelDetails(
        DiagnosticScenePresentation::NonSandboxTacticalRuntime& rt) noexcept;
    [[nodiscard]] LevelAudioPreview::LoadResult LoadNonSandboxLevelAudioPreviewClip(
        DiagnosticScenePresentation::NonSandboxTacticalRuntime& rt,
        std::size_t ordinal, runtime::AudioClipHandle prior) noexcept;
    void ReleaseDiagnosticScenePresentation(
        std::unique_ptr<DiagnosticScenePresentation>& presentation) noexcept;

    // [game/main/render thread; no concurrent use] Refreshes the in-place
    // 448x16 RGBA8 diagnostic HUD banner for --canonical-level-view.
    void RefreshCanonicalLevelViewerHud() noexcept;
    // [game/main/render thread; no concurrent use] Releases canonical viewer
    // surface and HUD textures (called on full teardown / re-adoption, never on
    // in-place page swaps).
    void ReleaseCanonicalLevelViewerTextures() noexcept;

    // [game/main/render thread; no concurrent use] Builds a complete immutable
    // character card. The returned texture remains host-owned and must be
    // released through ReleaseCharacterPresentation.
    [[nodiscard]] std::expected<CharacterPresentation, std::string>
    BuildCharacterPresentation(const FrontEndCharacterStartupModel& model,
                               FrontEndCapabilities capabilities);
    void ReleaseCharacterPresentation(
        std::optional<CharacterPresentation>& presentation) noexcept;

    OmegaApp(std::unique_ptr<NativePersistence> native_persistence,
        std::unique_ptr<runtime::ConfigStore> config,
        std::unique_ptr<runtime::ContentStartupState> content,
        std::unique_ptr<runtime::StderrLogSink> stderr_sink,
        std::unique_ptr<runtime::RingLogSink> ring_sink,
        std::unique_ptr<runtime::LogService> log,
        std::unique_ptr<runtime::JobService> jobs,
        std::unique_ptr<runtime::AssetService> assets,
        std::unique_ptr<runtime::FrameScheduler> frame_scheduler,
        std::unique_ptr<runtime::InputTracker> input,
        std::unique_ptr<simulation::SimulationWorld> simulation,
        simulation::EntityId debug_locomotion_entity,
        std::unique_ptr<SdlPlatformService> platform,
        std::unique_ptr<SdlInputService> sdl_input,
        std::unique_ptr<SdlAudioService> audio,
        std::unique_ptr<SdlGpuHost> host,
        std::unique_ptr<OpeningMoviePlayback> opening_movie_player,
        runtime::RenderTextureHandle opening_movie_texture,
        runtime::RenderDrawList opening_movie_draw_list,
        BootSequenceState boot_sequence_state,
        runtime::RenderTextureHandle diagnostic_texture,
        runtime::RenderTextureHandle diagnostic_actor_marker_texture,
        runtime::RenderDrawList diagnostic_actor_draw_list,
        std::unique_ptr<DiagnosticScenePresentation> diagnostic_scene_presentation,
        FrontEndPresentation front_end_presentation,
        std::optional<FrontEndPresentation> first_profile_presentation,
        runtime::RenderTextureHandle diagnostic_controls_texture,
        runtime::RenderTextureHandle diagnostic_asset_topology_texture,
        runtime::RenderTextureHandle diagnostic_asset_transfer_texture,
        runtime::RenderDrawList diagnostic_hidden_draw_list,
        runtime::RenderDrawList diagnostic_controls_draw_list,
        runtime::RenderDrawList diagnostic_asset_topology_draw_list,
        runtime::ContentStartupStage content_stage,
        FrontEndStartupModel front_end_startup_model,
        runtime::FrontEndPresentationMode presentation_mode,
        bool canonical_level_viewer_enabled,
        std::optional<runtime::CanonicalLevelViewerModel>
            canonical_level_viewer_model,
        bool sandbox_3d_enabled,
        std::optional<std::filesystem::path> cooked_sandbox_path = std::nullopt,
        std::optional<std::uint16_t> mp_host_port = std::nullopt,
        std::optional<runtime::LaunchMpJoinTarget> mp_join_target = std::nullopt,
        bool input_profile_loaded_from_file = false,
        std::optional<std::string> mp_player_name = std::nullopt,
        std::unique_ptr<OpeningMovieAudioScratch> opening_movie_audio_scratch = nullptr,
        std::unique_ptr<AppTelemetryAndPanelState> telemetry_and_panel_state = nullptr) noexcept;

    // Declaration order is ownership order; destruction is the required reverse order.
    std::unique_ptr<NativePersistence> native_persistence_;
    std::unique_ptr<runtime::ConfigStore> config_;
    std::unique_ptr<runtime::ContentStartupState> content_;
    std::unique_ptr<runtime::StderrLogSink> stderr_sink_;
    std::unique_ptr<runtime::RingLogSink> ring_sink_;
    std::unique_ptr<runtime::LogService> log_;
    std::unique_ptr<runtime::JobService> jobs_;
    std::unique_ptr<runtime::AssetService> assets_;
    std::unique_ptr<runtime::FrameScheduler> frame_scheduler_;
    std::unique_ptr<runtime::InputTracker> input_;
    std::unique_ptr<simulation::SimulationWorld> simulation_;
    // Non-owning world-scoped identity. SimulationWorld owns the positioned component.
    simulation::EntityId debug_locomotion_entity_{};
    std::unique_ptr<SdlPlatformService> platform_;
    std::unique_ptr<SdlInputService> sdl_input_;
    std::unique_ptr<SdlAudioService> audio_;
    std::unique_ptr<SdlGpuHost> host_;
    // The synchronous playback source is destroyed before the host. Production playback retains
    // no source path; the stable texture handle remains backend-owned.
    std::unique_ptr<OpeningMoviePlayback> opening_movie_player_;
    runtime::RenderTextureHandle opening_movie_texture_;
    runtime::RenderDrawList opening_movie_draw_list_;
    BootSequenceState boot_sequence_state_{};
    // Launch-time SDL events are swallowed until one movie frame has reached
    // the host successfully. A later fresh keyboard/mouse press (or the
    // opt-in gamepad primary action) may then complete the modal boot sequence.
    bool opening_movie_skip_armed_ = false;
    // Heap-owned fixed producer scratch for one complete native audio-ring refill. It owns only
    // decoded PCM, is allocated once before Run, and is never accessed by the SDL callback.
    OpeningMovieAudioScratchBuffer opening_movie_audio_scratch_;
    OpeningMovieAudioClockState opening_movie_audio_clock_{};
    // Non-owning generation-scoped identity. The host remains the backend-resource owner and a
    // default-moved-from app cannot release this copied value because its host_ is null.
    runtime::RenderTextureHandle diagnostic_texture_;
    runtime::RenderTextureHandle diagnostic_actor_marker_texture_;
    // Allocation-free post-step presentation value. It retains the immutable
    // base command followed by the actor marker, one objective-or-target marker,
    // and contextual cues while DiagnosticPlay is active.
    runtime::RenderDrawList diagnostic_actor_draw_list_;
    // Heap-owned presentation storage. Indirection keeps the complete fixed mesh and overlay
    // command backing out of OmegaApp value/expected stack storage; per-frame overlay replacement
    // remains allocation-free.
    std::unique_ptr<DiagnosticScenePresentation> diagnostic_scene_presentation_;
    FrontEndPresentation front_end_presentation_;
    // When present, this retains the inactive half of the one-time empty -> first
    // profile presentation swap so both texture pairs remain explicitly releasable.
    std::optional<FrontEndPresentation> first_profile_presentation_;
    runtime::RenderTextureHandle diagnostic_controls_texture_;
    runtime::RenderTextureHandle diagnostic_asset_topology_texture_;
    runtime::RenderTextureHandle diagnostic_asset_transfer_texture_;
    // Immutable non-owning draw data, retained independently from the explicit release handles.
    runtime::RenderDrawList diagnostic_hidden_draw_list_;
    runtime::RenderDrawList diagnostic_controls_draw_list_;
    runtime::RenderDrawList diagnostic_asset_topology_draw_list_;
    // Bounded front-end model and immutable content classification. The profile
    // model begins as the startup snapshot and may perform the one supported
    // zero-to-one transition after a durable first-profile create.
    runtime::ContentStartupStage content_stage_ = runtime::ContentStartupStage::NoContent;
    // Normal launch is fail-closed until a retail-data presentation producer is
    // integrated. Only the explicit developer CLI route authorizes the
    // project-authored presentation owned below.
    runtime::FrontEndPresentationMode presentation_mode_ =
        runtime::FrontEndPresentationMode::RetailRequired;
    // Experimental DeveloperDiagnostics decoded-data preview. Holding a bundle
    // authorizes nothing; RetailRequired is always fail-closed because these
    // decoded assets are arranged by PROJECT presentation policy.
    std::optional<content::FrontEndScreenBundle> retail_front_end_bundle_;
    bool retail_front_end_bundle_attempted_ = false;
    // Published preview presentation. CurrentFrontEndDrawList selects it only
    // through RetailPreviewActive(), never through a partial ready/bundle state.
    runtime::RenderDrawList retail_front_end_draw_list_;
    bool retail_front_end_ready_ = false;
    bool retail_front_end_suppressed_ = false;
    // The first successful compose creates the resident texture; subsequent
    // candidate frames update it in place. Interactive timing uses a private
    // remainder independent of the paused gameplay clock.
    runtime::RenderTextureHandle retail_front_end_texture_;
    bool retail_front_end_texture_valid_ = false;
    std::uint32_t retail_animation_tick_ = 0U;
    std::chrono::nanoseconds retail_animation_remainder_{};
    bool retail_screen_has_animation_ = false;
    // Three-screen preview navigation. Navigation and composed navigation remain
    // equal whenever the preview is active; both commit only after publication.
    frontend::presentation::RetailFrontEndNavState retail_nav_{};
    std::optional<frontend::presentation::RetailFrontEndNavState> retail_composed_nav_{};
    std::optional<content::FrontEndScreenBundle> retail_create_agent_bundle_;
    std::optional<content::FrontEndScreenBundle> retail_load_agent_bundle_;
    bool pc_agents_enabled_ = false;
    bool pc_agent_has_played_ = false;
    std::uint8_t load_agent_slot_page_ = 0U;
    PcAgentMenu pc_agent_menu_{};
    FrontEndStartupModel front_end_startup_model_{};
    FrontEndCharacterStartupModel front_end_character_startup_model_{};
    std::optional<CharacterPresentation> character_presentation_;
    std::optional<CharacterPresentation> first_character_presentation_;
    // Project-owned app-layer state. It has no renderer, database, or retail-data lifetime.
    FrontEndState front_end_state_;
    // Capability is consumed only after the durable create succeeds. Presence of
    // the alternate presentation alone cannot express this because it then owns
    // the old empty presentation until teardown.
    bool can_create_first_profile_ = false;
    bool can_create_first_character_ = false;
    // Explicit confirmation-gate enablement. Production always composes a
    // persistence owner and enables it. A private composition without
    // persistence has no authorization source and uses the explicit synthetic,
    // persistence-free diagnostic-start path instead.
    bool requires_active_profile_for_diagnostic_play_ = false;
    bool requires_active_character_for_diagnostic_play_ = false;
    // A successful explicit launch consumes its one-shot preparation forever.
    // The active authorization is observable only while DiagnosticPlay remains
    // published and is cleared on the same frame that returns to any menu.
    bool project_diagnostic_launch_consumed_ = false;
    bool project_diagnostic_play_active_ = false;
    // A successfully deployed standalone PC slot is separate from an
    // identified campaign session and grants no profile progress access.
    bool standalone_slot_play_active_ = false;
    // Explicit per-launch activation only. The corresponding confirmation is
    // persisted before this value is published, but startup never copies a durable
    // confirmation into session state or selects a profile implicitly. This value
    // is the app's single active-profile identity: the diagnostic-play gate and
    // the active-row cue are both derived from it against the current model.
    std::optional<profiles::ProfileId> active_profile_id_;
    std::optional<profiles::CharacterId> active_character_id_;
    // Launch-local project diagnostic state. It survives front-end round trips, is never written
    // to native persistence, and latches only from successful DiagnosticPlay simulation steps.
    gameplay::DiagnosticProximityTriggerState diagnostic_proximity_trigger_state_{};
    // One project-owned target/fire reducer state. Completion is sampled once per host input frame,
    // commits only after every fixed step succeeds, survives front-end round trips, and has no GPU
    // or persistence lifetime.
    gameplay::DiagnosticTargetFireState diagnostic_target_fire_state_{};
    // Project-owned launch-local mission loop. It reports only the synthetic
    // diagnostic deploy/complete/abort policy and is never persisted.
    gameplay::DiagnosticMissionLifecycleState
        diagnostic_mission_lifecycle_state_{};
    // Contextual native playtest controls. Mouse/keyboard actions update these
    // only when DiagnosticPlay was already active at frame input time, so the
    // same physical controls remain menu select/back aliases without leaking a
    // deploy click into gameplay.
    bool debug_target_held_ = false;
    bool debug_fire_pressed_ = false;
    // Friend-only wall-clock seam. Production samples system_clock at the command
    // boundary; tests may provide one valid UTC millisecond value.
    std::optional<std::uint64_t> first_profile_timestamp_override_for_testing_;
    // Friend-only, game-thread, one-shot wall-time input. Production factories leave it empty,
    // and no production API can populate it. Run and RunWithCapture consume it before validation
    // so every exit path is leak-free and at most the first elapsed-bearing host frame observes it.
    std::optional<std::chrono::nanoseconds> next_run_elapsed_override_for_testing_;
    // Isolated developer-only canonical level viewer state. Active only when
    // presentation_mode_ == DeveloperDiagnostics and explicitly requested.
    bool canonical_level_viewer_enabled_ = false;
    std::optional<runtime::CanonicalLevelViewerModel> canonical_level_viewer_model_;
    runtime::RenderTextureHandle canonical_viewer_surface_texture_{};
    runtime::RenderTextureHandle canonical_viewer_hud_texture_{};
    runtime::RenderDrawList canonical_viewer_hud_draw_list_{};
    std::uint64_t canonical_viewer_hud_update_count_ = 0U;
    // Isolated developer-only project-authored 3D sandbox flag. Active only when
    // presentation_mode_ == DeveloperDiagnostics and explicitly requested via --3d-sandbox.
    bool sandbox_3d_enabled_ = false;
    static constexpr std::uint32_t kMaxPlayerAgentVariants = 12U;
    runtime::AccessibilitySettings accessibility_settings_{};
    runtime::GraphicsSettings graphics_settings_{};
    std::uint32_t active_agent_variant_index_ = 0U;
    std::optional<std::uint32_t> variant_before_new_agent_;
    std::optional<content::AgentCustomizationCatalog> cached_agent_catalog_{};
    content::AgentAppearanceSpec active_agent_appearance_{};
    bool custom_agent_appearance_active_ = false;
    std::optional<content::AgentAppearanceSpec> appearance_before_new_agent_{};
    bool custom_appearance_before_new_agent_ = false;
    std::uint32_t agent_randomize_seed_ = 0x5F0A17C3U;
    std::string create_agent_focused_control_{};
    std::optional<std::vector<content::LoadedWeaponDatabaseEntry>> cached_weapons_db_{};
    AgentNameEditor creation_name_{};
    CreationStart creation_start_ = CreationStart::Closed;
    bool PublishCreationStart(CreationStart start) noexcept;
    void FinishAgentDeployment(FrontEndMainRow row) noexcept;
    AgentName active_pc_agent_name_{};
    [[nodiscard]] std::expected<void, std::string> SavePcSlotWithName(
        std::uint8_t slot, std::string_view label, const AgentName& name);
    bool flashlight_enabled_ = false;
    float muzzle_flash_remaining_seconds_ = 0.0F;
    asset::Float3IR muzzle_flash_world_pos_{};
    float hit_marker_remaining_seconds_ = 0.0F;
    float objective_banner_remaining_seconds_ = 0.0F;
    std::uint32_t hires_screenshot_sequence_ = 0U;
    std::uint32_t screenshots_written_ = 0U;
    std::uint32_t last_screenshot_width_ = 0U;
    std::uint32_t last_screenshot_height_ = 0U;
    // Optional OOCOOK01 file path and transactional generation cache for --cooked-package
    // F5 / ReloadCookedSandboxPackage hot-reload.
    std::optional<std::filesystem::path> cooked_sandbox_path_;
    std::optional<runtime::CookedAssetCache> cooked_asset_cache_;
    // Optional clean-room --mp-host / --mp-join multiplayer sandbox endpoints.
    std::optional<std::uint16_t> mp_host_port_;
    std::optional<runtime::LaunchMpJoinTarget> mp_join_target_;
    std::optional<std::string> mp_player_name_;
    bool input_profile_loaded_from_file_ = false;
    std::unique_ptr<AppTelemetryAndPanelState> telemetry_and_panel_state_;
};
} // namespace omega::app
