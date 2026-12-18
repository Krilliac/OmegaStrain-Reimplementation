#include "tactical_mission_world.h"

#include "omega/asset/spatial_mesh_ir.h"
#include "omega/persistence/save_database.h"
#include "omega/retail/pop_game_objects_decoder.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
using omega::app::kMissionPlayerColliderRadius;
using omega::app::MissionNpcAwareness;
using omega::app::TacticalGameplaySession;
using omega::app::TacticalMissionWorld;
using omega::app::TacticalStepInput;
using omega::app::TacticalWorldSnapshot;
using omega::app::TacticalWorldStepResult;
using omega::asset::Float3IR;
using omega::asset::SpatialMeshIR;
using omega::asset::SpatialTriangleIR;
using omega::gameplay::ApplyDamageToHealth;
using omega::gameplay::CoverHeight;
using omega::gameplay::CoverSegment;
using omega::gameplay::LoadoutSlot;
using omega::gameplay::MissionFailureReason;
using omega::gameplay::MissionOutcome;
using omega::gameplay::NpcState;
using omega::persistence::SaveDatabase;
using omega::persistence::SaveDatabaseConfig;
using omega::profiles::CampaignProgressStore;
using omega::profiles::CharacterCatalog;
using omega::profiles::CharacterId;
using omega::profiles::CharacterMetadata;
using omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
using omega::profiles::MissionProgressStatus;
using omega::profiles::ProfileCatalog;
using omega::profiles::ProfileId;
using omega::profiles::ProfileMetadata;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

struct TempDir final
{
    std::filesystem::path path;

    explicit TempDir(const std::string_view tag)
    {
        static std::atomic<std::uint64_t> counter{0U};
        const auto ticks = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const std::uint64_t id = counter.fetch_add(1U, std::memory_order_relaxed);
        path = std::filesystem::temp_directory_path() /
               ("openomega-" + std::string(tag) + "-" + std::to_string(ticks) + "-" +
                   std::to_string(id));
        std::filesystem::create_directories(path);
    }

    ~TempDir()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

// Builds a synthetic arena SpatialMeshIR: a large walkable floor at z = 0, an
// optional vertical blocker wall at x = 25 (y in [-20, 20], z in [0, 24]), and
// optional malformed entries to verify fail-soft ingestion.
SpatialMeshIR MakeArenaSpatialMesh(const bool include_wall, const bool include_malformed)
{
    SpatialMeshIR mesh{};
    // Floor quad: vertices 0..3
    mesh.vertices.push_back(Float3IR{.x = -160.0F, .y = -160.0F, .z = 0.0F});
    mesh.vertices.push_back(Float3IR{.x = 160.0F, .y = -160.0F, .z = 0.0F});
    mesh.vertices.push_back(Float3IR{.x = 160.0F, .y = 160.0F, .z = 0.0F});
    mesh.vertices.push_back(Float3IR{.x = -160.0F, .y = 160.0F, .z = 0.0F});
    mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {0U, 1U, 2U}});
    mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {0U, 2U, 3U}});

    if (include_wall)
    {
        // Vertical wall at x = 25, y in [-20, 20], z in [0, 24]: vertices 4..7
        mesh.vertices.push_back(Float3IR{.x = 25.0F, .y = -20.0F, .z = 0.0F});
        mesh.vertices.push_back(Float3IR{.x = 25.0F, .y = 20.0F, .z = 0.0F});
        mesh.vertices.push_back(Float3IR{.x = 25.0F, .y = 20.0F, .z = 24.0F});
        mesh.vertices.push_back(Float3IR{.x = 25.0F, .y = -20.0F, .z = 24.0F});
        mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {4U, 5U, 6U}});
        mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {4U, 6U, 7U}});
    }

    if (include_malformed)
    {
        const std::uint32_t bad_vertex = static_cast<std::uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back(Float3IR{
            .x = std::numeric_limits<float>::quiet_NaN(), .y = 0.0F, .z = 0.0F});
        mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {0U, 1U, bad_vertex}});
        mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {0U, 1U, 9999U}});
        // Degenerate duplicate-index triangles must be skipped cleanly too.
        mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {0U, 0U, 1U}});
        mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {0U, 1U, 1U}});
        mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {2U, 1U, 2U}});
    }

    return mesh;
}

std::array<float, 3> AimFromTo(const Float3IR& from, const Float3IR& to) noexcept
{
    return {to.x - from.x, to.y - from.y, to.z - from.z};
}

void TestCollisionBvhBuildWallBlockingAndHitscanOcclusion()
{
    const std::array<SpatialMeshIR, 1U> meshes{MakeArenaSpatialMesh(true, true)};

    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(meshes);
    Check(world.collision_triangle_count() == 4U,
        "BuildCollisionFromSpatialMeshes ingests valid floor+wall triangles and skips malformed ones");
    Check(world.cover_segments().size() >= 2U,
        "BuildCollisionFromSpatialMeshes extracts cover segments for both wall sides");

    TacticalGameplaySession session;
    session.Initialize({10.0F, 0.0F, kMissionPlayerColliderRadius});

    // Stationary hostile directly behind the wall at x = 45.
    world.AddPatrolNpc({45.0F, 0.0F, kMissionPlayerColliderRadius},
        {45.0F, 0.0F, kMissionPlayerColliderRadius}, 50.0F);
    Check(world.live_npc_count() == 1U, "AddPatrolNpc registers one live NPC");

    // Push right toward the wall at x = 25 for 2 seconds; wall must block x <= 21.5.
    for (int i = 0; i < 40; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.move_right = 1.0F, .step_ms = 50U}, {1.0F, 0.0F, 0.0F},
            false));
    }
    Check(session.character.position.x <= 21.5F && session.character.position.x >= 18.0F,
        "BVH wall collision stops player at wall plane without tunnelling");
    Check(session.character.position.z >= 3.5F && session.character.position.z <= 4.5F &&
              session.character.grounded,
        "BVH floor collision keeps player grounded at collider radius height");

    // Fire directly through the wall toward the NPC behind it -> must be occluded!
    const TacticalWorldStepResult blocked_shot = world.StepWorld(
        session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, {1.0F, 0.0F, 0.0F},
        false);
    Check(blocked_shot.player_result.fired && !blocked_shot.hit_npc && !blocked_shot.defeated_npc &&
              world.live_npc_count() == 1U && world.npcs()[0].health.hitpoints == 50.0F,
        "wall-occluded hitscan does not damage NPC behind solid wall");

    // Move clear of the wall (y = 35, beyond wall y in [-20, 20]) and place target with clear LOS.
    TacticalMissionWorld clear_world;
    clear_world.BuildCollisionFromSpatialMeshes(meshes);
    TacticalGameplaySession clear_session;
    clear_session.Initialize({10.0F, 35.0F, kMissionPlayerColliderRadius});
    clear_world.AddPatrolNpc({45.0F, 35.0F, kMissionPlayerColliderRadius},
        {45.0F, 35.0F, kMissionPlayerColliderRadius}, 50.0F);

    const TacticalWorldStepResult hit1 = clear_world.StepWorld(
        clear_session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, {1.0F, 0.0F, 0.0F},
        false);
    Check(hit1.player_result.fired && hit1.hit_npc && !hit1.defeated_npc && hit1.npc_alerted &&
              clear_world.npcs()[0].health.hitpoints == 28.0F,
        "first clear-LOS primary hit removes 22 HP and alerts surviving NPC");

    const TacticalWorldStepResult hit2 = clear_world.StepWorld(
        clear_session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, {1.0F, 0.0F, 0.0F},
        false);
    Check(hit2.hit_npc && !hit2.defeated_npc && clear_world.npcs()[0].health.hitpoints == 6.0F,
        "second clear-LOS primary hit lowers NPC HP to 6");

    const TacticalWorldStepResult hit3 = clear_world.StepWorld(
        clear_session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, {1.0F, 0.0F, 0.0F},
        false);
    Check(hit3.hit_npc && hit3.defeated_npc && clear_world.live_npc_count() == 0U &&
              clear_world.npcs()[0].defeated && !clear_world.npcs()[0].health.alive,
        "third clear-LOS primary hit defeats NPC and updates live_npc_count to 0");
}

void TestStealthCoverSnapReleaseAndAuditoryAlertPropagation()
{
    const std::array<SpatialMeshIR, 1U> meshes{MakeArenaSpatialMesh(true, false)};

    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(meshes);

    TacticalGameplaySession session;
    // Stand 10 units from the x = 25 wall (within kMissionCoverSnapMaxDistance = 14).
    session.Initialize({15.0F, 0.0F, kMissionPlayerColliderRadius});

    // Nearby NPC facing away (+Y) at distance 45 (within unsuppressed shot hearing radius).
    world.AddPatrolNpc({15.0F, 45.0F, kMissionPlayerColliderRadius},
        {15.0F, 70.0F, kMissionPlayerColliderRadius}, 100.0F);
    // Far NPC at distance 220 (outside unsuppressed shot hearing radius = 144).
    world.AddPatrolNpc({15.0F, 220.0F, kMissionPlayerColliderRadius},
        {15.0F, 240.0F, kMissionPlayerColliderRadius}, 100.0F);

    // Toggle cover ON: snaps to wall front face at x = 21.
    const TacticalWorldStepResult snap_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 16U}, {0.0F, -1.0F, 0.0F}, true);
    Check(snap_step.cover_snapped && world.in_cover() &&
              std::fabs(session.character.position.x - 21.0F) <= 0.25F,
        "toggle_cover_pressed snaps player to nearest wall cover segment");
    Check(!snap_step.npc_alerted && !world.npcs()[0].was_alerted && !world.npcs()[1].was_alerted,
        "taking cover quietly does not alert distant or facing-away NPCs");

    // Fire an unsuppressed shot AWAY from both NPCs (-Y): tests pure auditory alert propagation.
    const TacticalWorldStepResult shot_step = world.StepWorld(
        session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, {0.0F, -1.0F, 0.0F},
        false);
    Check(shot_step.player_result.fired && !shot_step.hit_npc && shot_step.npc_alerted,
        "unsuppressed shot triggers auditory alert on nearby patrolling NPC");
    Check(world.npcs()[0].was_alerted && world.npcs()[0].ai.state != NpcState::Patrol &&
              world.npcs()[0].ai.has_last_seen,
        "nearby NPC enters alerted/chasing state with player shot position recorded");
    Check(!world.npcs()[1].was_alerted && world.npcs()[1].ai.state == NpcState::Patrol,
        "distant NPC beyond hearing radius stays in Patrol");

    // Toggle cover OFF cleanly.
    const TacticalWorldStepResult release_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 16U}, {0.0F, -1.0F, 0.0F}, true);
    Check(!release_step.cover_snapped && !world.in_cover(),
        "second toggle_cover_pressed releases cover cleanly");

    // Low cover hides a crouched player from an NPC looking directly across the cover line.
    TacticalMissionWorld low_cover_world;
    Check(low_cover_world.AddCoverSegment(CoverSegment{
              .id = 99U,
              .start = {.x = 20.0F, .y = -15.0F, .z = kMissionPlayerColliderRadius},
              .end = {.x = 20.0F, .y = 15.0F, .z = kMissionPlayerColliderRadius},
              .outward_normal = {.x = -1.0F, .y = 0.0F, .z = 0.0F},
              .height = CoverHeight::LowCover,
          }),
        "AddCoverSegment accepts valid LowCover segment");
    TacticalGameplaySession low_session;
    low_session.Initialize({14.0F, 0.0F, kMissionPlayerColliderRadius});
    // Guard on the opposite side (+X) facing directly toward the player (-X).
    low_cover_world.AddPatrolNpc({45.0F, 0.0F, kMissionPlayerColliderRadius},
        {30.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);
    const TacticalWorldStepResult crouched_cover = low_cover_world.StepWorld(
        low_session, TacticalStepInput{.crouch_held = true, .step_ms = 16U}, {1.0F, 0.0F, 0.0F},
        true);
    Check(crouched_cover.cover_snapped && low_cover_world.in_cover() &&
              !crouched_cover.npc_alerted && !low_cover_world.npcs()[0].was_alerted,
        "crouching in directional LowCover blocks enemy vision across cover plane");

    // Standing up in LowCover exposes the player and triggers sight alert.
    const TacticalWorldStepResult exposed_step = low_cover_world.StepWorld(
        low_session, TacticalStepInput{.crouch_held = false, .step_ms = 16U}, {1.0F, 0.0F, 0.0F},
        false);
    Check(exposed_step.npc_alerted && low_cover_world.npcs()[0].was_alerted,
        "standing up behind LowCover exposes player to direct NPC sightline");
}

void TestFullThreePhaseObjectiveDagAndCampaignPersistence()
{
    const std::array<SpatialMeshIR, 1U> meshes{MakeArenaSpatialMesh(false, false)};

    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(meshes);
    world.AddPatrolNpc({35.0F, 40.0F, kMissionPlayerColliderRadius},
        {35.0F, 55.0F, kMissionPlayerColliderRadius}, 40.0F);
    world.ConfigureDefaultMissionGraph(
        {0.0F, 24.0F, kMissionPlayerColliderRadius}, {0.0F, 76.0F, kMissionPlayerColliderRadius});

    Check(world.total_objective_count() == 3U && world.completed_objective_count() == 0U &&
              world.active_checkpoint_mask() == 0U && !world.mission_completed(),
        "ConfigureDefaultMissionGraph initializes 3-phase objective DAG with zero completions");

    TacticalGameplaySession session;
    session.Initialize({0.0F, 0.0F, kMissionPlayerColliderRadius});

    // Phase 1: walk forward to infiltrate zone at y = 24.
    bool reached_infiltrate = false;
    for (int i = 0; i < 20 && !reached_infiltrate; ++i)
    {
        const TacticalWorldStepResult step = world.StepWorld(
            session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 50U}, {0.0F, 1.0F, 0.0F},
            false);
        if (step.objective_advanced)
            reached_infiltrate = true;
    }
    Check(reached_infiltrate && world.completed_objective_count() == 1U &&
              world.active_checkpoint_mask() == 0x1U && !world.mission_completed(),
        "reaching Infiltrate zone advances DAG to 1/3 and sets checkpoint bit 0x1");

    // Phase 2: neutralize hostile NPC (40 HP -> 2 primary shots at 22 dmg).
    TacticalWorldStepResult shot_result{};
    for (int shot = 0; shot < 3 && world.live_npc_count() > 0U; ++shot)
    {
        const std::array<float, 3> aim =
            AimFromTo(session.character.position, world.npcs()[0].character.position);
        shot_result = world.StepWorld(
            session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim, false);
    }
    Check(shot_result.defeated_npc && shot_result.objective_advanced &&
              world.live_npc_count() == 0U && world.completed_objective_count() == 2U &&
              world.active_checkpoint_mask() == 0x3U && !world.mission_completed(),
        "neutralizing all hostiles advances DAG to 2/3 and sets checkpoint mask 0x3");

    // Phase 3: walk forward to extraction zone at y = 76.
    TacticalWorldStepResult extract_result{};
    for (int i = 0; i < 40 && !world.mission_completed(); ++i)
    {
        extract_result = world.StepWorld(
            session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 50U}, {0.0F, 1.0F, 0.0F},
            false);
    }
    Check(extract_result.mission_just_completed && world.mission_completed() &&
              session.mission_completed && world.completed_objective_count() == 3U &&
              world.active_checkpoint_mask() == 0x7U,
        "reaching Extract zone completes 3/3 DAG with mission_just_completed and mask 0x7");

    // Post-completion step must NOT re-trigger mission_just_completed.
    const TacticalWorldStepResult post_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false);
    Check(!post_step.mission_just_completed && post_step.active_checkpoint_mask == 0x7U,
        "mission_just_completed is edge-triggered once on completion transition");

    // Persist mission completion to CampaignProgressStore and verify reload.
    TempDir dir("mission-dag-campaign");
    SaveDatabaseConfig cfg;
    cfg.directory = dir.path;
    cfg.limits.max_key_bytes = kCampaignProgressRecommendedMaxKeyBytes;
    auto opened = SaveDatabase::Open(cfg);
    Check(opened.has_value(), "open temporary SaveDatabase for DAG campaign persistence");
    if (!opened)
        return;

    const ProfileId profile_id = ProfileId::FromBytes(
        {0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40});
    const CharacterId character_id = CharacterId::FromBytes(
        {0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf, 0xd0});

    ProfileCatalog profiles(*opened);
    Check(profiles
              .Create(profile_id, ProfileMetadata{.display_name = "GoldenProfile",
                                      .created_unix_milliseconds = 1000U,
                                      .modified_unix_milliseconds = 1000U})
              .has_value(),
        "create profile for mission persistence");
    CharacterCatalog characters(*opened);
    Check(characters
              .Create(profile_id, character_id,
                  CharacterMetadata{.display_name = "GoldenOperative",
                      .created_unix_milliseconds = 2000U,
                      .modified_unix_milliseconds = 2000U})
              .has_value(),
        "create character for mission persistence");

    CampaignProgressStore store(*opened);
    const auto saved = session.RecordMissionCompletion(
        store, profile_id, character_id, 0U, world.active_checkpoint_mask(), 9000U);
    Check(saved.has_value(), "RecordMissionCompletion persists completed DAG mask cleanly");

    const auto reloaded = store.Load(profile_id, character_id);
    Check(reloaded && reloaded->has_value() && (*reloaded)->progress.missions.size() == 1U &&
              (*reloaded)->progress.missions[0].status == MissionProgressStatus::Completed &&
              (*reloaded)->progress.missions[0].checkpoint_mask == 0x7U &&
              (*reloaded)->progress.missions[0].best_time_milliseconds == session.mission_elapsed_ms &&
              session.mission_elapsed_ms > 0U,
        "reloaded CampaignProgressStore record matches Completed status, mask 0x7, and elapsed ms");
}

struct ReplayScriptStep final
{
    TacticalStepInput input{};
    std::array<float, 3> aim{0.0F, 1.0F, 0.0F};
    bool toggle_cover = false;
    bool aim_at_npc0 = false;
};

void TestGoldenCheckpointCaptureDivergeRestoreAndBitExactReplay()
{
    const std::array<SpatialMeshIR, 1U> meshes{MakeArenaSpatialMesh(true, false)};

    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(meshes);
    world.AddPatrolNpc({0.0F, 42.0F, kMissionPlayerColliderRadius},
        {12.0F, 42.0F, kMissionPlayerColliderRadius}, 60.0F);
    world.AddPatrolNpc({-30.0F, 55.0F, kMissionPlayerColliderRadius},
        {-30.0F, 80.0F, kMissionPlayerColliderRadius}, 60.0F);
    world.ConfigureDefaultMissionGraph(
        {0.0F, 20.0F, kMissionPlayerColliderRadius}, {0.0F, 95.0F, kMissionPlayerColliderRadius});

    TacticalGameplaySession session;
    session.Initialize({0.0F, 0.0F, kMissionPlayerColliderRadius});

    // Advance into Phase 1 completion (Infiltrate reached) and spend 1 round.
    for (int i = 0; i < 12; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 50U}, {0.0F, 1.0F, 0.0F},
            false));
    }
    static_cast<void>(world.StepWorld(
        session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, {0.0F, 1.0F, 0.0F},
        false));

    // Capture golden mid-mission checkpoint.
    const TacticalWorldSnapshot golden_checkpoint = world.CaptureCheckpoint(session);
    Check(golden_checkpoint.active_checkpoint_mask == 0x1U &&
              golden_checkpoint.shots_fired == 1U && golden_checkpoint.npcs.size() == 2U,
        "golden checkpoint captures mid-mission objective mask, shot counter, and NPCs");

    // Diverge heavily: take damage, switch weapon, fire shots, heal with gadget, move away.
    session.health = ApplyDamageToHealth(session.health, 35.0F);
    for (int i = 0; i < 15; ++i)
    {
        const std::array<float, 3> aim =
            AimFromTo(session.character.position, world.npcs()[0].character.position);
        static_cast<void>(world.StepWorld(
            session,
            TacticalStepInput{
                .select_sidearm = (i == 0),
                .fire_pressed = (i % 3 == 0),
                .use_gadget_pressed = (i == 2),
                .move_forward = 0.5F,
                .move_right = 1.0F,
                .sprint_held = true,
                .step_ms = 50U,
            },
            aim, i == 4));
    }
    const TacticalWorldSnapshot diverged_snapshot = world.CaptureCheckpoint(session);
    Check(diverged_snapshot != golden_checkpoint,
        "diverged mission state differs from golden checkpoint before restore");

    // Restore checkpoint and assert bit-exact state equivalence.
    Check(world.RestoreCheckpoint(session, golden_checkpoint),
        "RestoreCheckpoint succeeds for valid golden snapshot");
    const TacticalWorldSnapshot restored_snapshot = world.CaptureCheckpoint(session);
    Check(restored_snapshot == golden_checkpoint,
        "restored snapshot is bit-identical to captured golden checkpoint");

    // Deterministic 20-step replay script exercised twice from the same golden checkpoint.
    const std::array<ReplayScriptStep, 20U> script{{
        {.input = {.move_forward = 1.0F, .step_ms = 32U}, .aim = {0.0F, 1.0F, 0.0F}},
        {.input = {.move_forward = 1.0F, .sprint_held = true, .step_ms = 32U}, .aim = {0.0F, 1.0F, 0.0F}},
        {.input = {.fire_pressed = true, .step_ms = 16U}, .aim_at_npc0 = true},
        {.input = {.move_right = 1.0F, .step_ms = 32U}, .aim = {1.0F, 0.0F, 0.0F}},
        {.input = {.move_right = 1.0F, .step_ms = 32U}, .aim = {1.0F, 0.0F, 0.0F}},
        {.input = {.crouch_held = true, .step_ms = 16U}, .aim = {1.0F, 0.0F, 0.0F}, .toggle_cover = true},
        {.input = {.fire_pressed = true, .crouch_held = true, .step_ms = 16U}, .aim_at_npc0 = true},
        {.input = {.reload_pressed = true, .crouch_held = true, .step_ms = 16U}, .aim = {0.0F, 1.0F, 0.0F}},
        {.input = {.step_ms = 16U}, .aim = {0.0F, 1.0F, 0.0F}, .toggle_cover = true},
        {.input = {.select_sidearm = true, .move_forward = 0.75F, .step_ms = 32U}, .aim = {0.0F, 1.0F, 0.0F}},
        {.input = {.fire_pressed = true, .step_ms = 16U}, .aim_at_npc0 = true},
        {.input = {.fire_pressed = true, .step_ms = 16U}, .aim_at_npc0 = true},
        {.input = {.use_gadget_pressed = true, .step_ms = 16U}, .aim = {0.0F, 1.0F, 0.0F}},
        {.input = {.select_primary = true, .move_right = -0.5F, .step_ms = 32U}, .aim = {-1.0F, 0.5F, 0.0F}},
        {.input = {.fire_pressed = true, .step_ms = 16U}, .aim_at_npc0 = true},
        {.input = {.move_forward = 1.0F, .step_ms = 50U}, .aim = {0.0F, 1.0F, 0.0F}},
        {.input = {.move_forward = 1.0F, .step_ms = 50U}, .aim = {0.0F, 1.0F, 0.0F}},
        {.input = {.move_forward = 1.0F, .jump_pressed = true, .step_ms = 32U}, .aim = {0.0F, 1.0F, 0.0F}},
        {.input = {.move_forward = 1.0F, .step_ms = 50U}, .aim = {0.0F, 1.0F, 0.0F}},
        {.input = {.fire_pressed = true, .step_ms = 16U}, .aim = {0.0F, 1.0F, 0.0F}},
    }};

    auto run_script = [&](std::vector<TacticalWorldStepResult>& out_results) -> TacticalWorldSnapshot
    {
        out_results.clear();
        out_results.reserve(script.size());
        for (const ReplayScriptStep& s : script)
        {
            const std::array<float, 3> aim =
                (s.aim_at_npc0 && !world.npcs().empty())
                    ? AimFromTo(session.character.position, world.npcs()[0].character.position)
                    : s.aim;
            out_results.push_back(world.StepWorld(session, s.input, aim, s.toggle_cover));
        }
        return world.CaptureCheckpoint(session);
    };

    std::vector<TacticalWorldStepResult> run_a_results;
    const TacticalWorldSnapshot run_a_final = run_script(run_a_results);

    Check(world.RestoreCheckpoint(session, golden_checkpoint),
        "second RestoreCheckpoint succeeds cleanly before deterministic replay");
    std::vector<TacticalWorldStepResult> run_b_results;
    const TacticalWorldSnapshot run_b_final = run_script(run_b_results);

    Check(run_a_results == run_b_results,
        "deterministic replay produces identical per-step TacticalWorldStepResult stream");
    Check(run_a_final == run_b_final,
        "deterministic replay produces bit-exact final TacticalWorldSnapshot");
    Check(run_a_final != golden_checkpoint,
        "replay meaningfully advanced mission state past the golden checkpoint");

    // Fail-closed corrupt snapshot checks: live state must remain 100% untouched.
    const TacticalWorldSnapshot before_corrupt = world.CaptureCheckpoint(session);

    TacticalWorldSnapshot bad_pos = before_corrupt;
    bad_pos.character.position.x = std::numeric_limits<float>::quiet_NaN();
    Check(!world.RestoreCheckpoint(session, bad_pos) &&
              world.CaptureCheckpoint(session) == before_corrupt,
        "RestoreCheckpoint fails closed on non-finite player position");

    TacticalWorldSnapshot bad_loadout = before_corrupt;
    bad_loadout.loadout.active_slot = static_cast<LoadoutSlot>(99U);
    Check(!world.RestoreCheckpoint(session, bad_loadout) &&
              world.CaptureCheckpoint(session) == before_corrupt,
        "RestoreCheckpoint fails closed on invalid loadout");

    TacticalWorldSnapshot bad_fingerprint = before_corrupt;
    bad_fingerprint.mission_checkpoint.topology_fingerprint ^= 0x1ULL;
    Check(!world.RestoreCheckpoint(session, bad_fingerprint) &&
              world.CaptureCheckpoint(session) == before_corrupt,
        "RestoreCheckpoint fails closed on mismatched mission graph topology fingerprint");

    TacticalWorldSnapshot bad_mask = before_corrupt;
    bad_mask.active_checkpoint_mask ^= 0x8U;
    Check(!world.RestoreCheckpoint(session, bad_mask) &&
              world.CaptureCheckpoint(session) == before_corrupt,
        "RestoreCheckpoint fails closed on inconsistent checkpoint mask");

    TacticalWorldSnapshot bad_cover = before_corrupt;
    bad_cover.in_cover = true;
    bad_cover.active_cover_segment_index = 9999U;
    Check(!world.RestoreCheckpoint(session, bad_cover) &&
              world.CaptureCheckpoint(session) == before_corrupt,
        "RestoreCheckpoint fails closed on out-of-range cover segment index");

    TacticalWorldSnapshot bad_npc = before_corrupt;
    bad_npc.npcs[0].defeated = true;
    bad_npc.npcs[0].health.alive = true;
    Check(!world.RestoreCheckpoint(session, bad_npc) &&
              world.CaptureCheckpoint(session) == before_corrupt,
        "RestoreCheckpoint fails closed on inconsistent NPC alive/defeated flags");
}

void TestPopDrivenWorldAndCheckpointReplay()
{
    const std::array<SpatialMeshIR, 1U> meshes{MakeArenaSpatialMesh(true, false)};

    omega::retail::PopGameObjectsIR pop{};
    // PLR: spawn above z=0 floor with 90-degree yaw (basis[6]=1, basis[8]=0 -> pi/2).
    omega::retail::PopPlayerSpawn plr{};
    plr.id = 101U;
    plr.name = "SYNTH_START";
    plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 2.0F};
    plr.basis_3x3 = {0.0F, 0.0F, -1.0F, 0.0F, 1.0F, 0.0F, 1.0F, 0.0F, 0.0F};
    pop.player_spawns.push_back(plr);
    pop.plr_section_count = 1U;

    // WPN: 4 distinct item IDs -> +40 reserve ammo scaling (120 -> 160 primary).
    pop.weapon_loadouts.push_back(omega::retail::PopWeaponLoadoutEntry{.item_ids = {1U, 2U, 3U}});
    pop.weapon_loadouts.push_back(omega::retail::PopWeaponLoadoutEntry{.item_ids = {3U, 4U}});
    pop.wpn_section_count = 2U;

    // NOD: 2 linked nav nodes so NPC patrol links from node 0 -> node 1.
    pop.nav_nodes.push_back(omega::retail::PopNavNode{
        .id = 1U,
        .position = Float3IR{.x = -15.0F, .y = 35.0F, .z = kMissionPlayerColliderRadius},
        .links = {omega::retail::PopNavLink{.neighbor = 1U, .weight = 1U}},
    });
    pop.nav_nodes.push_back(omega::retail::PopNavNode{
        .id = 2U,
        .position = Float3IR{.x = -15.0F, .y = 95.0F, .z = kMissionPlayerColliderRadius},
        .links = {omega::retail::PopNavLink{.neighbor = 0U, .weight = 1U}},
    });
    pop.nav_node_count = 2U;

    // NPC: positioned right next to nav node 0 -> patrol endpoint links to node 1 (y=95).
    pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
        .id = 201U,
        .model = "guard.skl",
        .position = Float3IR{.x = -14.0F, .y = 36.0F, .z = kMissionPlayerColliderRadius},
    });
    pop.npc_section_count = 1U;

    // INV: 2 pickups (pickup 0 right ahead at y=8, pickup 1 farther at y=30).
    pop.inventory_placements.push_back(omega::retail::PopInventoryPlacement{
        .id = 301U,
        .position = Float3IR{.x = 0.0F, .y = 8.0F, .z = kMissionPlayerColliderRadius},
        .category_word = 2U,
        .subtype_word = 5U,
    });
    pop.inventory_placements.push_back(omega::retail::PopInventoryPlacement{
        .id = 302U,
        .position = Float3IR{.x = 0.0F, .y = 30.0F, .z = kMissionPlayerColliderRadius},
        .category_word = 3U,
        .subtype_word = 7U,
    });
    pop.inv_section_count = 2U;

    TacticalMissionWorld world;
    TacticalGameplaySession session;
    world.InitializeFromPop(
        pop, meshes, Float3IR{.x = 99.0F, .y = 99.0F, .z = 99.0F}, session);

    Check(world.used_pop_player_spawn(),
        "InitializeFromPop adopts PLR: spawn over fallback_spawn");
    Check(std::fabs(session.character.position.x) <= 1.0e-3F &&
              std::fabs(session.character.position.y) <= 1.0e-3F &&
              std::fabs(session.character.position.z - kMissionPlayerColliderRadius) <= 0.25F,
        "InitializeFromPop snaps PLR: spawn onto .COL SpatialBvh floor");
    Check(std::fabs(world.resolved_initial_yaw_radians() - 1.5707963F) <= 1.0e-3F,
        "InitializeFromPop extracts yaw atan2(basis[6], basis[8]) cleanly");
    Check(world.nav_linked_npc_count() == 1U && world.npcs().size() == 1U &&
              std::fabs(world.npcs()[0].patrol_b[1] - 95.0F) <= 1.0e-3F,
        "InitializeFromPop links NPC patrol target to nearest NOD: neighbor");
    Check(world.pickup_count() == 2U && world.collected_pickup_count() == 0U,
        "InitializeFromPop populates INV: pickups uncollected");

    const auto primary_after_wpn =
        omega::gameplay::GetEquippedItem(session.loadout, LoadoutSlot::Primary);
    Check(primary_after_wpn.has_value() && primary_after_wpn->reserve_ammo == 160U,
        "InitializeFromPop applies deterministic bounded WPN: reserve ammo scaling");

    // Capture pre-pickup checkpoint, damage player, walk into pickup 0, then restore.
    session.health = ApplyDamageToHealth(session.health, 30.0F);
    const TacticalWorldSnapshot before_pickup = world.CaptureCheckpoint(session);
    bool collected_first = false;
    for (int i = 0; i < 12; ++i)
    {
        const TacticalWorldStepResult step = world.StepWorld(
            session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 50U}, {0.0F, 1.0F, 0.0F},
            false);
        if (step.pickup_collected)
            collected_first = true;
    }
    Check(collected_first && world.collected_pickup_count() == 1U &&
              session.health.hitpoints == 85.0F,
        "stepping over INV: pickup marks collected and heals player by 15 HP");

    // Restore pre-pickup checkpoint -> pickup reverts cleanly to uncollected.
    Check(world.RestoreCheckpoint(session, before_pickup) &&
              world.CaptureCheckpoint(session) == before_pickup &&
              world.collected_pickup_count() == 0U && session.health.hitpoints == 70.0F,
        "RestoreCheckpoint reverts INV: pickup collection and health bit-identically");

    // 20-step deterministic replay equivalence from before_pickup (Run A == Run B).
    auto run_20 = [&](std::vector<TacticalWorldStepResult>& out) -> TacticalWorldSnapshot
    {
        out.clear();
        out.reserve(20U);
        for (int i = 0; i < 20; ++i)
        {
            const TacticalStepInput in{
                .fire_pressed = (i % 5 == 2),
                .reload_pressed = (i == 12),
                .move_forward = (i < 15) ? 1.0F : 0.25F,
                .move_right = (i >= 10) ? -0.5F : 0.0F,
                .crouch_held = (i % 7 == 0),
                .step_ms = 32U,
            };
            out.push_back(world.StepWorld(session, in, {0.0F, 1.0F, 0.0F}, false));
        }
        return world.CaptureCheckpoint(session);
    };

    std::vector<TacticalWorldStepResult> run_a;
    const TacticalWorldSnapshot final_a = run_20(run_a);
    Check(world.RestoreCheckpoint(session, before_pickup),
        "RestoreCheckpoint before replay B succeeds");
    std::vector<TacticalWorldStepResult> run_b;
    const TacticalWorldSnapshot final_b = run_20(run_b);

    Check(run_a == run_b && final_a == final_b && final_a != before_pickup,
        "POP-driven 20-step replay produces bit-exact results and snapshot");
}

void TestNpcAwarenessProgressionAndObjectiveTarget()
{
    const std::array<SpatialMeshIR, 1U> meshes{MakeArenaSpatialMesh(true, false)};

    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(meshes);

    // NPC 0 patrols clear of the wall (y = 24) facing -X; NPC 1 is farther away (+X).
    world.AddPatrolNpc({45.0F, 24.0F, kMissionPlayerColliderRadius},
        {35.0F, 24.0F, kMissionPlayerColliderRadius}, 40.0F);
    world.AddPatrolNpc({95.0F, 24.0F, kMissionPlayerColliderRadius},
        {105.0F, 24.0F, kMissionPlayerColliderRadius}, 40.0F);
    world.ConfigureDefaultMissionGraph(
        {10.0F, 12.0F, kMissionPlayerColliderRadius}, {10.0F, -40.0F, kMissionPlayerColliderRadius});

    TacticalGameplaySession session;
    session.Initialize({10.0F, 0.0F, kMissionPlayerColliderRadius});

    Check(world.max_npc_awareness() == MissionNpcAwareness::Hidden &&
              world.defeated_npc_count() == 0U && world.collected_pickup_count() == 0U,
        "fresh mission starts Hidden with zero defeated NPCs and zero collected pickups");

    const auto phase1_target = world.active_objective_target();
    Check(phase1_target.has_value() && std::fabs(phase1_target->x - 10.0F) <= 1.0e-3F &&
              std::fabs(phase1_target->y - 12.0F) <= 1.0e-3F,
        "Phase 1 active_objective_target points to un-fired Infiltrate zone");

    // Step once inside Infiltrate trigger radius (18m) -> transitions to Phase 2 (Neutralize).
    const TacticalWorldStepResult infiltrate_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false);
    Check(infiltrate_step.objective_advanced && world.completed_objective_count() == 1U,
        "reaching Infiltrate advances to Neutralize elimination phase");

    const auto phase2_target_initial = world.active_objective_target();
    Check(phase2_target_initial.has_value() &&
              std::fabs(phase2_target_initial->x - world.npcs()[0].character.position.x) <=
                  1.0e-3F &&
              std::fabs(phase2_target_initial->y - world.npcs()[0].character.position.y) <=
                  1.0e-3F,
        "Phase 2 active_objective_target selects nearest alive NPC over distant NPC");

    // Step into NPC 0's direct line of sight on +X side of wall -> Alert.
    session.character.position = {.x = 30.0F, .y = 24.0F, .z = kMissionPlayerColliderRadius};
    const TacticalWorldStepResult spotted_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false);
    Check(spotted_step.npc_alerted && world.max_npc_awareness() == MissionNpcAwareness::Alert,
        "NPC sightline escalates max_npc_awareness to Alert");

    // Hide behind the solid BVH wall (x = 25, y in [-20, 20]) so LOS stays occluded while NPC 0
    // checks last-seen (30, 24), drops into Searching (Suspicious), then returns to Patrol (Hidden).
    session.character.position = {.x = 10.0F, .y = 0.0F, .z = kMissionPlayerColliderRadius};
    bool reached_suspicious = false;
    for (int i = 0; i < 60; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false));
        if (world.max_npc_awareness() == MissionNpcAwareness::Suspicious)
        {
            reached_suspicious = true;
            break;
        }
    }
    Check(reached_suspicious && world.npcs()[0].ai.state == NpcState::Searching,
        "breaking LOS behind solid wall degrades max_npc_awareness from Alert to Suspicious");

    bool returned_hidden = false;
    for (int i = 0; i < 100; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false));
        if (world.max_npc_awareness() == MissionNpcAwareness::Hidden)
        {
            returned_hidden = true;
            break;
        }
    }
    Check(returned_hidden && world.npcs()[0].ai.state == NpcState::Patrol,
        "staying hidden through search timeout degrades max_npc_awareness back to Hidden");

    // Eliminate NPC 0 -> defeated_npc_count becomes 1 and compass switches to NPC 1.
    session.character.position = {.x = 28.0F, .y = 24.0F, .z = kMissionPlayerColliderRadius};
    for (int s = 0; s < 3 && world.npcs()[0].health.alive; ++s)
    {
        const std::array<float, 3> aim =
            AimFromTo(session.character.position, world.npcs()[0].character.position);
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim, false));
    }
    const auto phase2_target_second = world.active_objective_target();
    Check(world.defeated_npc_count() == 1U && world.live_npc_count() == 1U &&
              phase2_target_second.has_value() &&
              std::fabs(phase2_target_second->x - world.npcs()[1].character.position.x) <=
                  1.0e-3F,
        "defeating first hostile increments defeated_npc_count and targets remaining alive NPC");

    // Eliminate NPC 1 -> defeated_npc_count becomes 2 and compass points to Extract zone.
    for (int s = 0; s < 3 && world.npcs()[1].health.alive; ++s)
    {
        const std::array<float, 3> aim =
            AimFromTo(session.character.position, world.npcs()[1].character.position);
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim, false));
    }
    const auto phase3_target = world.active_objective_target();
    Check(world.defeated_npc_count() == 2U && world.live_npc_count() == 0U &&
              phase3_target.has_value() && std::fabs(phase3_target->x - 10.0F) <= 1.0e-3F &&
              std::fabs(phase3_target->y - (-40.0F)) <= 1.0e-3F,
        "defeating all hostiles advances compass active_objective_target to Extract zone");

    // Complete extraction -> active_objective_target clears to std::nullopt.
    session.character.position = {.x = 10.0F, .y = -40.0F, .z = kMissionPlayerColliderRadius};
    const TacticalWorldStepResult complete_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 16U}, {0.0F, -1.0F, 0.0F}, false);
    Check(complete_step.mission_just_completed && world.mission_completed() &&
              !world.active_objective_target().has_value(),
        "completed mission clears active_objective_target to nullopt");
}

void TestNpcReturnFireCoverMitigationDefeatAndWeaponCheckpointDeterminism()
{
    const std::array<SpatialMeshIR, 1U> floor_meshes{MakeArenaSpatialMesh(false, false)};

    // 1. Exposed return fire + mid-cooldown weapon state checkpoint determinism.
    TacticalMissionWorld combat_world;
    combat_world.BuildCollisionFromSpatialMeshes(floor_meshes);
    // Stationary guard at origin permanently facing +X toward exposed player at x = 18.
    combat_world.AddPatrolNpc({0.0F, 0.0F, kMissionPlayerColliderRadius},
        {0.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);

    TacticalGameplaySession combat_session;
    combat_session.Initialize({18.0F, 0.0F, kMissionPlayerColliderRadius});

    TacticalWorldStepResult first_shot_result{};
    int shot_frame = -1;
    for (int i = 0; i < 25; ++i)
    {
        const TacticalWorldStepResult step = combat_world.StepWorld(
            combat_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
        if (step.npc_fired)
        {
            first_shot_result = step;
            shot_frame = i;
            break;
        }
    }
    Check(shot_frame >= 0 && first_shot_result.npc_fired && first_shot_result.player_hit &&
              combat_world.player_armor() == 92U && combat_world.player_armor_percent() == 92U &&
              combat_session.health.hitpoints == 100.0F && combat_world.danger_level() >= 0.99F &&
              combat_world.npcs()[0].weapon.cooldown_seconds > 0.0F &&
              combat_world.npcs()[0].weapon.aim_seconds > 0.0F,
        "alerted NPC aims up and fires return shot absorbed by armor (100->92) while raising danger");

    // Advance 5 steps into cooldown so weapon state is actively mid-countdown, then snapshot.
    for (int i = 0; i < 5; ++i)
    {
        static_cast<void>(combat_world.StepWorld(
            combat_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false));
    }
    const TacticalWorldSnapshot mid_cooldown_checkpoint =
        combat_world.CaptureCheckpoint(combat_session);
    Check(mid_cooldown_checkpoint.npcs[0].weapon.cooldown_seconds > 0.0F &&
              mid_cooldown_checkpoint.npcs[0].weapon.aim_seconds > 0.0F,
        "checkpoint captures active NPC weapon aim and cooldown state");

    // Corrupt weapon state / params must fail closed without mutating live world.
    TacticalWorldSnapshot bad_aim = mid_cooldown_checkpoint;
    bad_aim.npcs[0].weapon.aim_seconds = -0.25F;
    Check(!combat_world.RestoreCheckpoint(combat_session, bad_aim) &&
              combat_world.CaptureCheckpoint(combat_session) == mid_cooldown_checkpoint,
        "RestoreCheckpoint fails closed on negative NPC weapon aim_seconds");

    TacticalWorldSnapshot bad_cd = mid_cooldown_checkpoint;
    bad_cd.npcs[0].weapon.cooldown_seconds = std::numeric_limits<float>::quiet_NaN();
    Check(!combat_world.RestoreCheckpoint(combat_session, bad_cd) &&
              combat_world.CaptureCheckpoint(combat_session) == mid_cooldown_checkpoint,
        "RestoreCheckpoint fails closed on NaN NPC weapon cooldown_seconds");

    TacticalWorldSnapshot bad_params = mid_cooldown_checkpoint;
    bad_params.npcs[0].weapon_params.damage = -4.0F;
    Check(!combat_world.RestoreCheckpoint(combat_session, bad_params) &&
              combat_world.CaptureCheckpoint(combat_session) == mid_cooldown_checkpoint,
        "RestoreCheckpoint fails closed on negative NPC weapon_params.damage");

    // Diverge across another return-fire cycle, restore, and prove bit-exact 25-step replay.
    for (int i = 0; i < 20; ++i)
    {
        static_cast<void>(combat_world.StepWorld(
            combat_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false));
    }
    Check(combat_world.CaptureCheckpoint(combat_session) != mid_cooldown_checkpoint &&
              combat_world.RestoreCheckpoint(combat_session, mid_cooldown_checkpoint) &&
              combat_world.CaptureCheckpoint(combat_session) == mid_cooldown_checkpoint,
        "RestoreCheckpoint reverts diverged NPC weapon cooldown and player HP bit-identically");

    auto run_combat_replay =
        [&](std::vector<TacticalWorldStepResult>& out, int& out_fire_count) -> TacticalWorldSnapshot
    {
        out.clear();
        out.reserve(25U);
        out_fire_count = 0;
        for (int i = 0; i < 25; ++i)
        {
            const TacticalWorldStepResult r = combat_world.StepWorld(
                combat_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
            if (r.npc_fired && r.player_hit)
                ++out_fire_count;
            out.push_back(r);
        }
        return combat_world.CaptureCheckpoint(combat_session);
    };

    std::vector<TacticalWorldStepResult> combat_run_a;
    int fire_count_a = 0;
    const TacticalWorldSnapshot combat_final_a = run_combat_replay(combat_run_a, fire_count_a);
    Check(combat_world.RestoreCheckpoint(combat_session, mid_cooldown_checkpoint),
        "second RestoreCheckpoint succeeds before combat replay B");
    std::vector<TacticalWorldStepResult> combat_run_b;
    int fire_count_b = 0;
    const TacticalWorldSnapshot combat_final_b = run_combat_replay(combat_run_b, fire_count_b);

    Check(fire_count_a >= 1 && fire_count_a == fire_count_b && combat_run_a == combat_run_b &&
              combat_final_a == combat_final_b,
        "mid-cooldown combat replay reproduces identical npc_fired/player_hit timings and final snapshot");

    // 2. Suppressive return fire beyond direct-hit range (24m < 26m <= 28m): fires without hit.
    TacticalMissionWorld range_world;
    range_world.BuildCollisionFromSpatialMeshes(floor_meshes);
    range_world.AddPatrolNpc({0.0F, 0.0F, kMissionPlayerColliderRadius},
        {0.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);
    TacticalGameplaySession range_session;
    range_session.Initialize({26.0F, 0.0F, kMissionPlayerColliderRadius});

    bool suppressive_fired = false;
    bool suppressive_hit = false;
    for (int i = 0; i < 25; ++i)
    {
        const TacticalWorldStepResult step = range_world.StepWorld(
            range_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
        suppressive_fired = suppressive_fired || step.npc_fired;
        suppressive_hit = suppressive_hit || step.player_hit;
    }
    Check(suppressive_fired && !suppressive_hit && range_session.health.hitpoints == 100.0F,
        "NPC between 24m and 28m fires suppressive shots without scoring a direct hit");

    // 3. Cover mitigation: crouched LowCover blocks fire completely; standing LowCover halves damage.
    TacticalMissionWorld cover_world;
    cover_world.BuildCollisionFromSpatialMeshes(floor_meshes);
    Check(cover_world.AddCoverSegment(CoverSegment{
              .id = 77U,
              .start = {.x = 12.0F, .y = -15.0F, .z = kMissionPlayerColliderRadius},
              .end = {.x = 12.0F, .y = 15.0F, .z = kMissionPlayerColliderRadius},
              .outward_normal = {.x = 1.0F, .y = 0.0F, .z = 0.0F},
              .height = CoverHeight::LowCover,
          }),
        "cover return-fire test registers LowCover segment cleanly");
    cover_world.AddPatrolNpc({0.0F, 0.0F, kMissionPlayerColliderRadius},
        {0.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);
    TacticalGameplaySession cover_session;
    cover_session.Initialize({16.0F, 0.0F, kMissionPlayerColliderRadius});

    const TacticalWorldStepResult snap_step = cover_world.StepWorld(
        cover_session, TacticalStepInput{.crouch_held = true, .step_ms = 50U},
        {-1.0F, 0.0F, 0.0F}, true);
    bool hard_cover_fired = snap_step.npc_fired;
    bool hard_cover_hit = snap_step.player_hit;
    for (int i = 0; i < 30; ++i)
    {
        const TacticalWorldStepResult step = cover_world.StepWorld(
            cover_session, TacticalStepInput{.crouch_held = true, .step_ms = 50U},
            {-1.0F, 0.0F, 0.0F}, false);
        hard_cover_fired = hard_cover_fired || step.npc_fired;
        hard_cover_hit = hard_cover_hit || step.player_hit;
    }
    Check(snap_step.cover_snapped && cover_world.in_cover() && !hard_cover_fired &&
              !hard_cover_hit && cover_session.health.hitpoints == 100.0F,
        "crouched LowCover completely blocks NPC return fire");

    TacticalWorldStepResult partial_cover_shot{};
    for (int i = 0; i < 25; ++i)
    {
        const TacticalWorldStepResult step = cover_world.StepWorld(
            cover_session, TacticalStepInput{.crouch_held = false, .step_ms = 50U},
            {-1.0F, 0.0F, 0.0F}, false);
        if (step.npc_fired)
        {
            partial_cover_shot = step;
            break;
        }
    }
    Check(cover_world.in_cover() && partial_cover_shot.npc_fired && partial_cover_shot.player_hit &&
              cover_world.player_armor() == 96U && cover_session.health.hitpoints == 100.0F,
        "standing while snapped to LowCover mitigates NPC return-fire damage by half (4 armor)");

    // 4. Player defeat at 0 HP (with depleted armor) triggers MissionGraphRuntime::NotifyPlayerDefeated().
    TacticalMissionWorld defeat_world;
    defeat_world.BuildCollisionFromSpatialMeshes(floor_meshes);
    defeat_world.AddPatrolNpc({0.0F, 0.0F, kMissionPlayerColliderRadius},
        {0.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);
    defeat_world.ConfigureDefaultMissionGraph(
        {60.0F, 0.0F, kMissionPlayerColliderRadius}, {100.0F, 0.0F, kMissionPlayerColliderRadius});

    TacticalGameplaySession defeat_session;
    defeat_session.Initialize({16.0F, 0.0F, kMissionPlayerColliderRadius});
    TacticalWorldSnapshot depleted_armor_setup = defeat_world.CaptureCheckpoint(defeat_session);
    depleted_armor_setup.player_armor = 0U;
    depleted_armor_setup.health = ApplyDamageToHealth(depleted_armor_setup.health, 92.0F);
    Check(defeat_world.RestoreCheckpoint(defeat_session, depleted_armor_setup) &&
              defeat_world.player_armor() == 0U && defeat_session.health.alive &&
              std::fabs(defeat_session.health.hitpoints - 8.0F) <= 1.0e-3F,
        "setup depletes player armor to 0 and lowers HP to 8 before lethal NPC return shot");

    TacticalWorldStepResult lethal_step{};
    for (int i = 0; i < 25 && defeat_session.health.alive; ++i)
    {
        lethal_step = defeat_world.StepWorld(
            defeat_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
    }
    const TacticalWorldSnapshot failed_snap = defeat_world.CaptureCheckpoint(defeat_session);
    Check(lethal_step.npc_fired && lethal_step.player_hit && !defeat_session.health.alive &&
              defeat_session.health.hitpoints == 0.0F && defeat_world.mission_failed() &&
              failed_snap.mission_checkpoint.outcome == MissionOutcome::Failed &&
              failed_snap.mission_checkpoint.failure_reason ==
                  MissionFailureReason::PlayerDefeated &&
              !defeat_world.active_objective_target().has_value(),
        "lethal NPC return fire kills player at 0 HP, fails mission graph via NotifyPlayerDefeated, and clears objective target");

    const TacticalWorldStepResult post_death_step = defeat_world.StepWorld(
        defeat_session, TacticalStepInput{.fire_pressed = true, .step_ms = 50U},
        {-1.0F, 0.0F, 0.0F}, false);
    Check(!post_death_step.npc_fired && !post_death_step.player_hit &&
              !post_death_step.player_result.fired,
        "dead player ignores subsequent StepWorld ticks cleanly");
}

void TestPopCoverVolumesHitMarkersAndGroundSteps()
{
    const std::array<SpatialMeshIR, 1U> floor_meshes{MakeArenaSpatialMesh(false, false)};

    auto make_inl = [](const std::uint32_t id, const Float3IR bmin, const Float3IR bmax) {
        omega::retail::PopInstanceLink inl{};
        inl.id = id;
        inl.aabb_min = bmin;
        inl.aabb_max = bmax;
        inl.position = bmax;
        return inl;
    };

    omega::retail::PopGameObjectsIR pop{};
    omega::retail::PopPlayerSpawn plr{};
    plr.id = 1U;
    plr.name = "COVER_TEST_SPAWN";
    plr.position = Float3IR{.x = 13.0F, .y = 0.0F, .z = 2.0F};
    pop.player_spawns.push_back(plr);
    pop.plr_section_count = 1U;

    // Valid chest-high cover box right next to player spawn at x = [10, 12], y = [-2.5, 2.5], z = [0, 1.5].
    pop.instance_links.push_back(
        make_inl(10U, {.x = 10.0F, .y = -2.5F, .z = 0.0F}, {.x = 12.0F, .y = 2.5F, .z = 1.5F}));
    // Valid reversed min/max box (must normalize cleanly).
    pop.instance_links.push_back(
        make_inl(11U, {.x = 32.0F, .y = 6.0F, .z = 2.0F}, {.x = 30.0F, .y = 4.0F, .z = 0.5F}));
    // Invalid boxes: too thin horizontally (dx=0.2), too wide (dx=15), too short (dz=0.3),
    // too tall (dz=6.0), and non-finite (NaN).
    pop.instance_links.push_back(
        make_inl(12U, {.x = 0.0F, .y = 0.0F, .z = 0.0F}, {.x = 0.2F, .y = 2.0F, .z = 1.5F}));
    pop.instance_links.push_back(
        make_inl(13U, {.x = 0.0F, .y = 0.0F, .z = 0.0F}, {.x = 15.0F, .y = 2.0F, .z = 1.5F}));
    pop.instance_links.push_back(
        make_inl(14U, {.x = 0.0F, .y = 0.0F, .z = 0.0F}, {.x = 2.0F, .y = 2.0F, .z = 0.3F}));
    pop.instance_links.push_back(
        make_inl(15U, {.x = 0.0F, .y = 0.0F, .z = 0.0F}, {.x = 2.0F, .y = 2.0F, .z = 6.0F}));
    pop.instance_links.push_back(make_inl(
        16U,
        {.x = std::numeric_limits<float>::quiet_NaN(), .y = 0.0F, .z = 0.0F},
        {.x = 2.0F, .y = 2.0F, .z = 1.5F}));
    pop.inl_section_count = static_cast<std::uint32_t>(pop.instance_links.size());

    TacticalMissionWorld world;
    TacticalGameplaySession session;
    world.InitializeFromPop(pop, floor_meshes, Float3IR{}, session);

    Check(world.pop_cover_box_count() == 2U && world.cover_segments().empty(),
        "InitializeFromPop extracts exactly the 2 valid chest-high INL: cover boxes and rejects invalid ones");

    // Verify kMaxPopCoverBoxes (64) cap enforcement cleanly on an oversized synthetic POP.
    {
        omega::retail::PopGameObjectsIR capped_pop{};
        capped_pop.player_spawns.push_back(plr);
        capped_pop.plr_section_count = 1U;
        for (std::uint32_t i = 0U; i < 70U; ++i)
        {
            const float x0 = static_cast<float>(i) * 3.0F;
            capped_pop.instance_links.push_back(make_inl(
                100U + i, {.x = x0, .y = 0.0F, .z = 0.0F}, {.x = x0 + 2.0F, .y = 2.0F, .z = 1.5F}));
        }
        capped_pop.inl_section_count = 70U;
        TacticalMissionWorld capped_world;
        TacticalGameplaySession capped_session;
        capped_world.InitializeFromPop(capped_pop, floor_meshes, Float3IR{}, capped_session);
        Check(capped_world.pop_cover_box_count() == omega::app::kMaxPopCoverBoxes,
            "InitializeFromPop bounds extracted INL: cover volumes at kMaxPopCoverBoxes (64)");
    }

    // Place a stationary guard at origin facing +X directly across PopCoverBox 0 toward player at x=13.
    world.ClearNpcs();
    world.AddPatrolNpc({0.0F, 0.0F, kMissionPlayerColliderRadius},
        {0.0F, 0.0F, kMissionPlayerColliderRadius}, 40.0F);

    // Snap into PopCoverBox 0 while crouched -> blocks NPC sight & return fire completely.
    const TacticalWorldStepResult snap_step = world.StepWorld(
        session, TacticalStepInput{.crouch_held = true, .step_ms = 50U},
        {-1.0F, 0.0F, 0.0F}, true);
    bool crouched_box_fired = snap_step.npc_fired;
    bool crouched_box_hit = snap_step.player_hit;
    for (int i = 0; i < 25; ++i)
    {
        const TacticalWorldStepResult step = world.StepWorld(
            session, TacticalStepInput{.crouch_held = true, .step_ms = 50U},
            {-1.0F, 0.0F, 0.0F}, false);
        crouched_box_fired = crouched_box_fired || step.npc_fired;
        crouched_box_hit = crouched_box_hit || step.player_hit;
    }
    Check(snap_step.cover_snapped && world.in_cover() && !snap_step.player_stepped_on_ground &&
              !crouched_box_fired && !crouched_box_hit && session.health.hitpoints == 100.0F,
        "snapping into POP INL: cover box while crouched blocks NPC return fire completely");

    // Capture PopCoverBox checkpoint, verify fail-closed bad box index, and verify bit-exact replay.
    const TacticalWorldSnapshot box_cover_checkpoint = world.CaptureCheckpoint(session);
    Check(box_cover_checkpoint.in_cover &&
              !box_cover_checkpoint.active_cover_segment_index.has_value() &&
              box_cover_checkpoint.active_pop_cover_box_index.has_value() &&
              *box_cover_checkpoint.active_pop_cover_box_index == 0U,
        "checkpoint records active_pop_cover_box_index when snapped to a PopCoverBox");

    TacticalWorldSnapshot bad_box = box_cover_checkpoint;
    bad_box.active_pop_cover_box_index = 999U;
    Check(!world.RestoreCheckpoint(session, bad_box) &&
              world.CaptureCheckpoint(session) == box_cover_checkpoint,
        "RestoreCheckpoint fails closed on out-of-range active_pop_cover_box_index");

    // Stand up while still snapped in PopCoverBox -> NPC fires with 0.5x cover mitigation (4 HP).
    TacticalWorldStepResult standing_box_shot{};
    for (int i = 0; i < 25; ++i)
    {
        const TacticalWorldStepResult step = world.StepWorld(
            session, TacticalStepInput{.crouch_held = false, .step_ms = 50U},
            {-1.0F, 0.0F, 0.0F}, false);
        if (step.npc_fired)
        {
            standing_box_shot = step;
            break;
        }
    }
    Check(world.in_cover() && standing_box_shot.npc_fired && standing_box_shot.player_hit &&
              world.player_armor() == 96U && session.health.hitpoints == 100.0F,
        "standing while snapped to PopCoverBox mitigates NPC return-fire damage by half (4 armor)");

    // Restore PopCoverBox checkpoint and verify 20-step deterministic replay equivalence.
    auto run_box_replay =
        [&](std::vector<TacticalWorldStepResult>& out) -> TacticalWorldSnapshot
    {
        out.clear();
        out.reserve(20U);
        for (int i = 0; i < 20; ++i)
        {
            const TacticalStepInput in{
                .move_right = (i >= 16) ? 1.0F : 0.0F,
                .crouch_held = (i < 4),
                .step_ms = 50U,
            };
            out.push_back(world.StepWorld(session, in, {-1.0F, 0.0F, 0.0F}, false));
        }
        return world.CaptureCheckpoint(session);
    };

    Check(world.RestoreCheckpoint(session, box_cover_checkpoint) &&
              world.CaptureCheckpoint(session) == box_cover_checkpoint,
        "RestoreCheckpoint reverts PopCoverBox cover state bit-identically");
    std::vector<TacticalWorldStepResult> box_run_a;
    const TacticalWorldSnapshot box_final_a = run_box_replay(box_run_a);
    Check(world.RestoreCheckpoint(session, box_cover_checkpoint),
        "second RestoreCheckpoint succeeds before PopCoverBox replay B");
    std::vector<TacticalWorldStepResult> box_run_b;
    const TacticalWorldSnapshot box_final_b = run_box_replay(box_run_b);
    Check(box_run_a == box_run_b && box_final_a == box_final_b && !world.in_cover(),
        "PopCoverBox 20-step replay is bit-exact and walking away breaks box cover cleanly");

    // Verify player_stepped_on_ground: false when idle, true when walking grounded, false airborne.
    const TacticalWorldStepResult idle_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 32U}, {-1.0F, 0.0F, 0.0F}, false);
    const TacticalWorldStepResult walk_step = world.StepWorld(
        session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 32U},
        {-1.0F, 0.0F, 0.0F}, false);
    const TacticalWorldStepResult jump_step = world.StepWorld(
        session, TacticalStepInput{.move_forward = 1.0F, .jump_pressed = true, .step_ms = 32U},
        {-1.0F, 0.0F, 0.0F}, false);
    Check(!idle_step.player_stepped_on_ground && walk_step.player_stepped_on_ground &&
              !jump_step.player_stepped_on_ground,
        "player_stepped_on_ground is true only when grounded with horizontal speed > 0.35");

    // Verify player_hit_enemy and player_eliminated_enemy across non-lethal and lethal hits.
    const std::array<float, 3> aim_npc =
        AimFromTo(session.character.position, world.npcs()[0].character.position);
    const TacticalWorldStepResult hit_non_lethal = world.StepWorld(
        session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim_npc, false);
    Check(hit_non_lethal.hit_npc && hit_non_lethal.player_hit_enemy &&
              !hit_non_lethal.defeated_npc && !hit_non_lethal.player_eliminated_enemy,
        "non-lethal player shot sets player_hit_enemy without player_eliminated_enemy");

    const std::array<float, 3> aim_npc_2 =
        AimFromTo(session.character.position, world.npcs()[0].character.position);
    const TacticalWorldStepResult hit_lethal = world.StepWorld(
        session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim_npc_2, false);
    Check(hit_lethal.hit_npc && hit_lethal.player_hit_enemy && hit_lethal.defeated_npc &&
              hit_lethal.player_eliminated_enemy && world.defeated_npc_count() == 1U,
        "lethal player shot sets both player_hit_enemy and player_eliminated_enemy");
}

void TestPlayerArmorAbsorptionPickupRefillDangerMeterAndCheckpoint()
{
    const std::array<SpatialMeshIR, 1U> floor_meshes{MakeArenaSpatialMesh(false, false)};

    // 1. Armor absorption, partial-armor health overflow, and INV: pickup +35 armor refill.
    omega::retail::PopGameObjectsIR pop{};
    omega::retail::PopPlayerSpawn plr{};
    plr.id = 1U;
    plr.name = "ARMOR_SPAWN";
    plr.position = Float3IR{.x = 12.0F, .y = 0.0F, .z = 2.0F};
    pop.player_spawns.push_back(plr);
    pop.plr_section_count = 1U;
    pop.inventory_placements.push_back(omega::retail::PopInventoryPlacement{
        .id = 501U,
        .position = Float3IR{.x = 16.0F, .y = 0.0F, .z = kMissionPlayerColliderRadius},
        .category_word = 1U,
        .subtype_word = 1U,
    });
    pop.inventory_placements.push_back(omega::retail::PopInventoryPlacement{
        .id = 502U,
        .position = Float3IR{.x = 20.0F, .y = 0.0F, .z = kMissionPlayerColliderRadius},
        .category_word = 1U,
        .subtype_word = 2U,
    });
    pop.inv_section_count = 2U;

    TacticalMissionWorld world;
    TacticalGameplaySession session;
    world.InitializeFromPop(pop, floor_meshes, Float3IR{}, session);
    world.ClearNpcs();
    world.AddPatrolNpc({0.0F, 0.0F, kMissionPlayerColliderRadius},
        {0.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);

    Check(world.player_armor() == 100U && world.player_armor_percent() == 100U &&
              world.danger_level() == 0.0F,
        "InitializeFromPop resets player armor to 100 and danger_level to 0.0");

    // Partial armor (3U): an 8.0F return shot breaks remaining 3 armor and overflows 5.0F to HP.
    TacticalWorldSnapshot low_armor_snap = world.CaptureCheckpoint(session);
    low_armor_snap.player_armor = 3U;
    low_armor_snap.danger_level = 0.25F;
    Check(world.RestoreCheckpoint(session, low_armor_snap) && world.player_armor() == 3U &&
              std::fabs(world.danger_level() - 0.25F) <= 1.0e-5F,
        "RestoreCheckpoint accepts valid partial player_armor and danger_level");

    TacticalWorldStepResult overflow_shot{};
    for (int i = 0; i < 25; ++i)
    {
        const TacticalWorldStepResult step = world.StepWorld(
            session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
        if (step.player_hit)
        {
            overflow_shot = step;
            break;
        }
    }
    Check(overflow_shot.npc_fired && overflow_shot.player_hit && world.player_armor() == 0U &&
              std::fabs(session.health.hitpoints - 95.0F) <= 1.0e-3F &&
              world.danger_level() >= 0.99F,
        "partial armor (3) absorbs 3 damage and overflows remaining 5 damage to player HP (100->95)");

    // Fail-closed corrupt armor / danger_level snapshots leave live state untouched.
    const TacticalWorldSnapshot valid_snap = world.CaptureCheckpoint(session);
    TacticalWorldSnapshot bad_armor = valid_snap;
    bad_armor.player_armor = 101U;
    Check(!world.RestoreCheckpoint(session, bad_armor) &&
              world.CaptureCheckpoint(session) == valid_snap,
        "RestoreCheckpoint fails closed on player_armor > 100");

    TacticalWorldSnapshot bad_danger_nan = valid_snap;
    bad_danger_nan.danger_level = std::numeric_limits<float>::quiet_NaN();
    Check(!world.RestoreCheckpoint(session, bad_danger_nan) &&
              world.CaptureCheckpoint(session) == valid_snap,
        "RestoreCheckpoint fails closed on NaN danger_level");

    TacticalWorldSnapshot bad_danger_neg = valid_snap;
    bad_danger_neg.danger_level = -0.05F;
    Check(!world.RestoreCheckpoint(session, bad_danger_neg) &&
              world.CaptureCheckpoint(session) == valid_snap,
        "RestoreCheckpoint fails closed on negative danger_level");

    TacticalWorldSnapshot bad_danger_high = valid_snap;
    bad_danger_high.danger_level = 1.05F;
    Check(!world.RestoreCheckpoint(session, bad_danger_high) &&
              world.CaptureCheckpoint(session) == valid_snap,
        "RestoreCheckpoint fails closed on danger_level > 1.0");

    // INV: pickup replenishes armor by +35 (40 -> 75, then 75 -> 100 clamped).
    world.ClearNpcs();
    TacticalWorldSnapshot refill_start = world.CaptureCheckpoint(session);
    refill_start.player_armor = 40U;
    refill_start.character.position = {.x = 12.0F, .y = 0.0F, .z = kMissionPlayerColliderRadius};
    Check(world.RestoreCheckpoint(session, refill_start) && world.player_armor() == 40U,
        "setup sets player_armor to 40 before walking through INV: pickups");

    bool hit_first_pickup = false;
    for (int i = 0; i < 6 && !hit_first_pickup; ++i)
    {
        const TacticalWorldStepResult step = world.StepWorld(
            session, TacticalStepInput{.move_right = 1.0F, .step_ms = 50U},
            {1.0F, 0.0F, 0.0F}, false);
        hit_first_pickup = step.pickup_collected;
    }
    Check(hit_first_pickup && world.collected_pickup_count() == 1U && world.player_armor() == 75U,
        "collecting first INV: pickup replenishes player_armor by +35 (40 -> 75)");

    bool hit_second_pickup = false;
    for (int i = 0; i < 8 && !hit_second_pickup; ++i)
    {
        const TacticalWorldStepResult step = world.StepWorld(
            session, TacticalStepInput{.move_right = 1.0F, .step_ms = 50U},
            {1.0F, 0.0F, 0.0F}, false);
        hit_second_pickup = step.pickup_collected;
    }
    Check(hit_second_pickup && world.collected_pickup_count() == 2U && world.player_armor() == 100U,
        "collecting second INV: pickup clamps replenished player_armor at 100");

    // 2. Danger meter escalation (0 -> 1.0 exposed), cover/wall decay (1.0 -> 0.55), and calm decay (-> 0.0).
    const std::array<SpatialMeshIR, 1U> wall_meshes{MakeArenaSpatialMesh(true, false)};
    TacticalMissionWorld danger_world;
    danger_world.BuildCollisionFromSpatialMeshes(wall_meshes);
    danger_world.AddPatrolNpc({45.0F, 24.0F, kMissionPlayerColliderRadius},
        {35.0F, 24.0F, kMissionPlayerColliderRadius}, 100.0F);
    TacticalGameplaySession danger_session;
    danger_session.Initialize({30.0F, 24.0F, kMissionPlayerColliderRadius});

    for (int i = 0; i < 8; ++i)
    {
        static_cast<void>(danger_world.StepWorld(
            danger_session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false));
    }
    Check(std::fabs(danger_world.danger_level() - 1.0F) <= 1.0e-3F,
        "exposed direct threat ramps danger_level smoothly to 1.0");

    // Duck behind solid BVH wall (x = 25, y in [-20, 20]): NPC still Chasing -> indirect target 0.55.
    danger_session.character.position = {.x = 10.0F, .y = 0.0F, .z = kMissionPlayerColliderRadius};
    for (int i = 0; i < 15; ++i)
    {
        static_cast<void>(danger_world.StepWorld(
            danger_session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false));
    }
    Check(std::fabs(danger_world.danger_level() - 0.55F) <= 1.0e-3F,
        "breaking LOS behind cover decays danger_level smoothly from 1.0 down to 0.55");

    // Wait out search timeout until Patrol + calm decay -> danger_level settles back to 0.0.
    for (int i = 0; i < 160; ++i)
    {
        static_cast<void>(danger_world.StepWorld(
            danger_session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false));
    }
    Check(danger_world.max_npc_awareness() == MissionNpcAwareness::Hidden &&
              danger_world.danger_level() == 0.0F,
        "returning to Hidden patrol decays danger_level cleanly back to 0.0");

    // 3. Bit-exact 20-step checkpoint replay with live player_armor and danger_level.
    TacticalMissionWorld replay_world;
    replay_world.BuildCollisionFromSpatialMeshes(floor_meshes);
    replay_world.AddPatrolNpc({0.0F, 0.0F, kMissionPlayerColliderRadius},
        {0.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);
    TacticalGameplaySession replay_session;
    replay_session.Initialize({16.0F, 0.0F, kMissionPlayerColliderRadius});

    TacticalWorldSnapshot replay_chk = replay_world.CaptureCheckpoint(replay_session);
    replay_chk.player_armor = 12U;
    replay_chk.danger_level = 0.35F;
    Check(replay_world.RestoreCheckpoint(replay_session, replay_chk),
        "RestoreCheckpoint prepares mid-armor/mid-danger replay checkpoint");

    auto run_20_armor =
        [&](std::vector<TacticalWorldStepResult>& out) -> TacticalWorldSnapshot
    {
        out.clear();
        out.reserve(20U);
        for (int i = 0; i < 20; ++i)
        {
            out.push_back(replay_world.StepWorld(
                replay_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false));
        }
        return replay_world.CaptureCheckpoint(replay_session);
    };

    std::vector<TacticalWorldStepResult> armor_run_a;
    const TacticalWorldSnapshot armor_final_a = run_20_armor(armor_run_a);
    Check(replay_world.RestoreCheckpoint(replay_session, replay_chk),
        "RestoreCheckpoint reverts before armor/danger replay B");
    std::vector<TacticalWorldStepResult> armor_run_b;
    const TacticalWorldSnapshot armor_final_b = run_20_armor(armor_run_b);

    Check(armor_run_a == armor_run_b && armor_final_a == armor_final_b &&
              armor_final_a.player_armor < replay_chk.player_armor &&
              armor_final_a.danger_level > replay_chk.danger_level,
        "20-step armor and danger_level replay is bit-exact across capture/restore");
}

void TestWeaponCurvesRangeSpreadAndApplyWeaponSpecsDeterminism()
{
    using omega::gameplay::InventoryItemSpec;

    const std::array<SpatialMeshIR, 1U> floor_meshes{MakeArenaSpatialMesh(false, false)};
    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(floor_meshes);
    world.AddPatrolNpc({55.0F, 0.0F, kMissionPlayerColliderRadius},
        {55.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);

    TacticalGameplaySession session;
    session.Initialize({0.0F, 0.0F, kMissionPlayerColliderRadius});

    const InventoryItemSpec short_range_primary{
        .item_id = omega::app::kTacticalPrimaryItemId,
        .slot = LoadoutSlot::Primary,
        .magazine_capacity = 20U,
        .max_reserve_ammo = 80U,
        .max_uses = 0U,
        .base_damage = 25.0F,
        .fire_interval_seconds = 0.12F,
        .spread_radians = 0.0F,
        .effective_range = 35.0F,
    };
    const InventoryItemSpec long_range_sidearm{
        .item_id = omega::app::kTacticalSidearmItemId,
        .slot = LoadoutSlot::Sidearm,
        .magazine_capacity = 10U,
        .max_reserve_ammo = 40U,
        .max_uses = 0U,
        .base_damage = 20.0F,
        .fire_interval_seconds = 0.15F,
        .spread_radians = 0.0F,
        .effective_range = 90.0F,
    };

    InventoryItemSpec invalid_range = short_range_primary;
    invalid_range.effective_range = -1.0F;
    Check(!world.ApplyWeaponSpecs(session, invalid_range, long_range_sidearm),
        "ApplyWeaponSpecs fails closed on negative effective_range");

    Check(world.ApplyWeaponSpecs(session, short_range_primary, long_range_sidearm),
        "ApplyWeaponSpecs (3-arg) binds session and updates weapon curves");

    // Primary effective_range = 35m cannot reach target at 55m (surface at 49m).
    const TacticalWorldStepResult short_shot = world.StepWorld(
        session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U},
        {1.0F, 0.0F, 0.0F}, false);
    Check(short_shot.player_result.fired && !short_shot.hit_npc && world.shots_hit() == 0U,
        "player shot beyond active weapon effective_range misses cleanly");

    // Switch to Sidearm (resets cooldown) and fire with effective_range = 90m -> hits target at 55m!
    const TacticalWorldStepResult long_shot = world.StepWorld(
        session,
        TacticalStepInput{.select_sidearm = true, .fire_pressed = true, .step_ms = 16U},
        {1.0F, 0.0F, 0.0F}, false);
    Check(long_shot.player_result.slot_changed && long_shot.player_result.fired &&
              long_shot.hit_npc && world.shots_hit() == 1U &&
              std::fabs(world.npcs()[0].health.hitpoints - 80.0F) <= 1.0e-3F,
        "switching to longer-range sidearm clears cooldown and hits target within effective_range");

    // Verify 2-arg ApplyWeaponSpecs overload forwards to bound session and test spread + crouch 0.5x scaling.
    TacticalMissionWorld spread_world;
    spread_world.BuildCollisionFromSpatialMeshes(floor_meshes);
    // Target at x = 80m (hit radius 6m -> angular half-width asin(6/80) ~= 0.0751 rad).
    spread_world.AddPatrolNpc({80.0F, 0.0F, kMissionPlayerColliderRadius},
        {80.0F, 0.0F, kMissionPlayerColliderRadius}, 200.0F);
    TacticalGameplaySession spread_session;
    spread_session.Initialize({0.0F, 0.0F, kMissionPlayerColliderRadius});

    InventoryItemSpec wide_spread_primary = short_range_primary;
    wide_spread_primary.fire_interval_seconds = 0.08F;
    wide_spread_primary.spread_radians = 0.36F; // standing min offset >= 0.25 * 0.36 = 0.09 rad > 0.0751 rad
    wide_spread_primary.effective_range = 200.0F;

    InventoryItemSpec medium_spread_sidearm = long_range_sidearm;
    medium_spread_sidearm.fire_interval_seconds = 0.08F;
    medium_spread_sidearm.spread_radians = 0.12F; // crouched max offset <= 0.5 * 0.12 = 0.06 rad < 0.0751 rad
    medium_spread_sidearm.effective_range = 200.0F;

    // 2-arg ApplyWeaponSpecs before StepWorld queues validated specs and applies on first StepWorld,
    // and after binding updates immediately.
    Check(spread_world.ApplyWeaponSpecs(wide_spread_primary, medium_spread_sidearm),
        "2-arg ApplyWeaponSpecs accepts valid weapon curves");

    const TacticalWorldStepResult wide_standing_shot = spread_world.StepWorld(
        spread_session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U},
        {1.0F, 0.0F, 0.0F}, false);
    Check(wide_standing_shot.player_result.fired && !wide_standing_shot.hit_npc,
        "wide deterministic spread_radians perturbs standing shot outside narrow distant target");

    const TacticalWorldStepResult crouched_tight_shot = spread_world.StepWorld(
        spread_session,
        TacticalStepInput{
            .select_sidearm = true,
            .fire_pressed = true,
            .crouch_held = true,
            .step_ms = 16U,
        },
        {1.0F, 0.0F, 0.0F}, false);
    Check(crouched_tight_shot.player_result.fired && crouched_tight_shot.hit_npc &&
              spread_world.shots_hit() == 1U,
        "crouching halves spread_radians by 0.5x so medium-spread shot stays on distant target");

    // Capture checkpoint while fire_cooldown_seconds > 0 and prove bit-exact spread+cadence replay.
    const TacticalWorldSnapshot mid_cadence_chk = spread_world.CaptureCheckpoint(spread_session);
    Check(mid_cadence_chk.fire_cooldown_seconds > 0.0F && mid_cadence_chk.shots_hit == 1U,
        "checkpoint captures active fire_cooldown_seconds and shots_hit telemetry");

    TacticalWorldSnapshot bad_fire_cd = mid_cadence_chk;
    bad_fire_cd.fire_cooldown_seconds = -0.05F;
    Check(!spread_world.RestoreCheckpoint(spread_session, bad_fire_cd) &&
              spread_world.CaptureCheckpoint(spread_session) == mid_cadence_chk,
        "RestoreCheckpoint fails closed on negative fire_cooldown_seconds");

    auto run_spread_replay =
        [&](std::vector<TacticalWorldStepResult>& out) -> TacticalWorldSnapshot
    {
        out.clear();
        out.reserve(15U);
        for (int i = 0; i < 15; ++i)
        {
            out.push_back(spread_world.StepWorld(
                spread_session,
                TacticalStepInput{
                    .select_primary = (i == 6),
                    .fire_pressed = true,
                    .crouch_held = (i % 2 == 0),
                    .step_ms = 35U,
                },
                {1.0F, 0.0F, 0.0F}, false));
        }
        return spread_world.CaptureCheckpoint(spread_session);
    };

    std::vector<TacticalWorldStepResult> run_a;
    const TacticalWorldSnapshot snap_a = run_spread_replay(run_a);
    Check(spread_world.RestoreCheckpoint(spread_session, mid_cadence_chk),
        "RestoreCheckpoint restores mid-cadence weapon curve state");
    std::vector<TacticalWorldStepResult> run_b;
    const TacticalWorldSnapshot snap_b = run_spread_replay(run_b);
    Check(run_a == run_b && snap_a == snap_b && snap_a.shots_fired > mid_cadence_chk.shots_fired,
        "deterministic weapon spread + cadence replay is 100% bit-exact across checkpoint restore");
}

void TestInlNpcCoverClaimHideMitigationPeekBurstAndFlankRelease()
{
    const std::array<SpatialMeshIR, 1U> floor_meshes{MakeArenaSpatialMesh(false, false)};

    auto make_inl = [](const std::uint32_t id, const Float3IR bmin, const Float3IR bmax) {
        omega::retail::PopInstanceLink inl{};
        inl.id = id;
        inl.aabb_min = bmin;
        inl.aabb_max = bmax;
        inl.position = Float3IR{
            .x = 0.5F * (bmin.x + bmax.x),
            .y = 0.5F * (bmin.y + bmax.y),
            .z = bmin.z,
        };
        return inl;
    };

    // 1. Shared occupancy cap: 3 alerted NPCs near 1 PopCoverBox -> at most 2 claim it.
    {
        omega::retail::PopGameObjectsIR cap_pop{};
        omega::retail::PopPlayerSpawn plr{};
        plr.id = 1U;
        plr.position = Float3IR{.x = 24.0F, .y = 0.0F, .z = 2.0F};
        cap_pop.player_spawns.push_back(plr);
        cap_pop.plr_section_count = 1U;
        cap_pop.instance_links.push_back(make_inl(
            10U, {.x = 10.0F, .y = -2.5F, .z = 0.0F}, {.x = 12.0F, .y = 2.5F, .z = 1.6F}));
        cap_pop.inl_section_count = 1U;

        TacticalMissionWorld cap_world;
        TacticalGameplaySession cap_session;
        cap_world.InitializeFromPop(cap_pop, floor_meshes, Float3IR{}, cap_session);
        cap_world.ClearNpcs();
        cap_world.AddPatrolNpc({4.0F, -2.0F, kMissionPlayerColliderRadius},
            {5.0F, -2.0F, kMissionPlayerColliderRadius}, 100.0F);
        cap_world.AddPatrolNpc({4.0F, 0.0F, kMissionPlayerColliderRadius},
            {5.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);
        cap_world.AddPatrolNpc({4.0F, 2.0F, kMissionPlayerColliderRadius},
            {5.0F, 2.0F, kMissionPlayerColliderRadius}, 100.0F);

        static_cast<void>(cap_world.StepWorld(
            cap_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false));

        std::size_t claimed_count = 0U;
        for (const auto& npc : cap_world.npcs())
        {
            if (npc.cover_box_index == 0)
                ++claimed_count;
        }
        Check(claimed_count == 2U && cap_world.npcs()[2].cover_box_index == -1,
            "INL: PopCoverBox sharing is bounded to at most 2 NPCs per cover box");
    }

    // 2. Full single-NPC cover approach -> Hide (50% incoming mitigation, 0 shots) -> Peek 2-shot burst -> wrap -> flank & defeat release.
    omega::retail::PopGameObjectsIR pop{};
    omega::retail::PopPlayerSpawn plr{};
    plr.id = 1U;
    plr.position = Float3IR{.x = 22.0F, .y = 0.0F, .z = 2.0F};
    pop.player_spawns.push_back(plr);
    pop.plr_section_count = 1U;
    pop.instance_links.push_back(
        make_inl(20U, {.x = 10.0F, .y = -2.5F, .z = 0.0F}, {.x = 12.0F, .y = 2.5F, .z = 1.6F}));
    pop.inl_section_count = 1U;

    TacticalMissionWorld world;
    TacticalGameplaySession session;
    world.InitializeFromPop(pop, floor_meshes, Float3IR{}, session);
    world.ClearNpcs();
    world.AddPatrolNpc({4.0F, 0.0F, kMissionPlayerColliderRadius},
        {5.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);

    bool arrived_in_cover = false;
    for (int i = 0; i < 12; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false));
        if (world.npcs()[0].in_cover)
        {
            arrived_in_cover = true;
            break;
        }
    }
    Check(arrived_in_cover && world.npcs()[0].cover_box_index == 0 &&
              world.npcs()[0].in_cover && !world.npcs()[0].peeking_from_cover &&
              world.npcs()[0].cover_cycle_seconds == 0.0F &&
              world.npcs()[0].character.position.x < 10.0F,
        "alerted NPC claims nearby INL: cover box on opposite side from player and enters Hide phase on arrival");

    // Player shot hitting NPC during Hide phase across active PopCoverBox is mitigated by 50% (22 -> 11 dmg).
    const std::array<float, 3> aim_at_hidden =
        AimFromTo(session.character.position, world.npcs()[0].character.position);
    const TacticalWorldStepResult hide_hit = world.StepWorld(
        session, TacticalStepInput{.fire_pressed = true, .step_ms = 50U}, aim_at_hidden, false);
    Check(hide_hit.hit_npc && !hide_hit.npc_fired && world.shots_hit() == 1U &&
              std::fabs(world.npcs()[0].health.hitpoints - 89.0F) <= 1.0e-3F &&
              !world.npcs()[0].peeking_from_cover,
        "player shot hitting hidden-in-cover NPC is mitigated by 50% (100 -> 89 HP) while NPC holds fire");

    // Advance remaining Hide phase (< 1.35s): NPC stays crouched and does not fire.
    bool fired_during_hide = false;
    for (int i = 0; i < 20; ++i)
    {
        const TacticalWorldStepResult s = world.StepWorld(
            session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
        if (!world.npcs()[0].peeking_from_cover && s.npc_fired)
            fired_during_hide = true;
    }
    Check(!fired_during_hide && !world.npcs()[0].peeking_from_cover &&
              world.npcs()[0].cover_cycle_seconds > 1.0F &&
              world.npcs()[0].cover_cycle_seconds < 1.35F,
        "NPC remains hidden and holds fire throughout 0.0..1.35s Hide phase");

    // Capture mid-cover checkpoint, test fail-closed corrupt cover/telemetry snapshots, and run Peek & burst-fire cycle.
    const TacticalWorldSnapshot mid_cover_chk = world.CaptureCheckpoint(session);

    TacticalWorldSnapshot bad_cover_idx = mid_cover_chk;
    bad_cover_idx.npcs[0].cover_box_index = 99;
    Check(!world.RestoreCheckpoint(session, bad_cover_idx) &&
              world.CaptureCheckpoint(session) == mid_cover_chk,
        "RestoreCheckpoint fails closed on out-of-range NPC cover_box_index");

    TacticalWorldSnapshot bad_peek_without_cover = mid_cover_chk;
    bad_peek_without_cover.npcs[0].in_cover = false;
    bad_peek_without_cover.npcs[0].peeking_from_cover = true;
    Check(!world.RestoreCheckpoint(session, bad_peek_without_cover) &&
              world.CaptureCheckpoint(session) == mid_cover_chk,
        "RestoreCheckpoint fails closed when peeking_from_cover is true while in_cover is false");

    TacticalWorldSnapshot bad_cycle = mid_cover_chk;
    bad_cycle.npcs[0].cover_cycle_seconds = 9.0F;
    Check(!world.RestoreCheckpoint(session, bad_cycle) &&
              world.CaptureCheckpoint(session) == mid_cover_chk,
        "RestoreCheckpoint fails closed on out-of-range cover_cycle_seconds");

    TacticalWorldSnapshot bad_burst = mid_cover_chk;
    bad_burst.npcs[0].burst_shots_remaining = 99U;
    Check(!world.RestoreCheckpoint(session, bad_burst) &&
              world.CaptureCheckpoint(session) == mid_cover_chk,
        "RestoreCheckpoint fails closed on excessive burst_shots_remaining");

    TacticalWorldSnapshot bad_dmg_taken = mid_cover_chk;
    bad_dmg_taken.total_damage_taken = -1.0F;
    Check(!world.RestoreCheckpoint(session, bad_dmg_taken) &&
              world.CaptureCheckpoint(session) == mid_cover_chk,
        "RestoreCheckpoint fails closed on negative total_damage_taken");

    // Step across Peek & burst-fire phase (1.35..2.45s) and wrap back into Hide (< 1.35s).
    auto run_peek_cycle = [&](std::vector<TacticalWorldStepResult>& out,
                              bool& saw_peek,
                              bool& wrapped_back_to_hide,
                              int& burst_shots_fired) -> TacticalWorldSnapshot
    {
        out.clear();
        out.reserve(30U);
        saw_peek = false;
        wrapped_back_to_hide = false;
        burst_shots_fired = 0;
        for (int i = 0; i < 30; ++i)
        {
            const TacticalWorldStepResult step = world.StepWorld(
                session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
            if (world.npcs()[0].peeking_from_cover)
                saw_peek = true;
            else if (saw_peek)
                wrapped_back_to_hide = true;
            if (step.npc_fired)
                ++burst_shots_fired;
            out.push_back(step);
        }
        return world.CaptureCheckpoint(session);
    };

    std::vector<TacticalWorldStepResult> peek_run_a;
    bool saw_peek_a = false;
    bool wrapped_hide_a = false;
    int burst_shots_a = 0;
    const TacticalWorldSnapshot peek_snap_a =
        run_peek_cycle(peek_run_a, saw_peek_a, wrapped_hide_a, burst_shots_a);

    Check(saw_peek_a && wrapped_hide_a && burst_shots_a == 2 &&
              std::fabs(world.total_damage_taken() - 16.0F) <= 1.0e-3F &&
              world.player_armor() == 84U,
        "NPC peeks during 1.35..2.45s, fires bounded 2-shot burst accumulating 16 total_damage_taken, and wraps back to Hide");

    // Restore mid_cover_chk and prove bit-exact 30-step peek/burst replay.
    Check(world.RestoreCheckpoint(session, mid_cover_chk),
        "RestoreCheckpoint reverts mid-cover NPC state before deterministic replay");
    std::vector<TacticalWorldStepResult> peek_run_b;
    bool saw_peek_b = false;
    bool wrapped_hide_b = false;
    int burst_shots_b = 0;
    const TacticalWorldSnapshot peek_snap_b =
        run_peek_cycle(peek_run_b, saw_peek_b, wrapped_hide_b, burst_shots_b);
    Check(peek_run_a == peek_run_b && peek_snap_a == peek_snap_b && burst_shots_b == 2,
        "30-step NPC cover-peek & burst-fire replay is bit-exact across checkpoint restore");

    // Flank past cover normal (move player to -X side of box so dot > 0.65F) -> NPC releases cover!
    session.character.position = {.x = 3.0F, .y = 1.0F, .z = kMissionPlayerColliderRadius};
    static_cast<void>(world.StepWorld(
        session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false));
    Check(world.npcs()[0].cover_box_index == -1 && !world.npcs()[0].in_cover &&
              !world.npcs()[0].peeking_from_cover,
        "flanking past cover normal (dot > 0.65) releases NPC cover cleanly");

    // Restore mid_cover_chk and defeat NPC while in cover -> releases cover and increments npcs_neutralized.
    Check(world.RestoreCheckpoint(session, mid_cover_chk),
        "RestoreCheckpoint before lethal cover-defeat test");
    for (int s = 0; s < 10 && world.npcs()[0].health.alive; ++s)
    {
        const std::array<float, 3> aim =
            AimFromTo(session.character.position, world.npcs()[0].character.position);
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim, false));
    }
    Check(world.npcs()[0].defeated && world.npcs_neutralized() == 1U &&
              world.npcs()[0].cover_box_index == -1 && !world.npcs()[0].in_cover &&
              !world.npcs()[0].peeking_from_cover,
        "defeating covered NPC increments npcs_neutralized and immediately clears cover fields");
}

void TestMultiStagePopObjectiveDagOptionalBonusAndTelemetryCheckpoint()
{
    const std::array<SpatialMeshIR, 1U> floor_meshes{MakeArenaSpatialMesh(false, false)};

    // 1. Rich .POP with PLR:, INV: supply cache, INL: Stage 1 anchor, CAM: Stage 3 Intel Relay,
    //    NOD: Stage 4 Extraction Point, and NPC: Stage 2 patrol hostile -> 4 primary + 1 OptionalBonus!
    omega::retail::PopGameObjectsIR pop{};
    omega::retail::PopPlayerSpawn plr{};
    plr.id = 1U;
    plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 2.0F};
    pop.player_spawns.push_back(plr);
    pop.plr_section_count = 1U;

    // INV: supply cache at y = -4.5m (< 6m from spawn so Stage 1 skips it, > 2.5m so not auto-collected).
    pop.inventory_placements.push_back(omega::retail::PopInventoryPlacement{
        .id = 701U,
        .position = Float3IR{.x = 0.0F, .y = -4.5F, .z = kMissionPlayerColliderRadius},
        .category_word = 1U,
        .subtype_word = 1U,
    });
    pop.inv_section_count = 1U;

    // INL: Stage 1 Perimeter Recon anchor at (0, 14) (>= 6m from spawn).
    omega::retail::PopInstanceLink inl{};
    inl.id = 702U;
    inl.aabb_min = Float3IR{.x = -1.0F, .y = 13.0F, .z = 0.0F};
    inl.aabb_max = Float3IR{.x = 1.0F, .y = 15.0F, .z = 1.5F};
    inl.position = Float3IR{.x = 0.0F, .y = 14.0F, .z = 0.0F};
    pop.instance_links.push_back(inl);
    pop.inl_section_count = 1U;

    // CAM: Stage 3 Intel Relay marker at (0, 34, 6) (>= 10m from Stage 1, floor-snapped via .COL BVH).
    omega::retail::PopCameraPlacement cam{};
    cam.id = 703U;
    cam.params[0] = 0.0F;
    cam.params[1] = 34.0F;
    cam.params[2] = 6.0F;
    pop.cameras.push_back(cam);
    pop.cam_section_count = 1U;

    // NOD: Stage 4 Extraction Point at (0, 62, 4) (farthest reachable anchor from spawn).
    pop.nav_nodes.push_back(omega::retail::PopNavNode{
        .id = 704U,
        .position = Float3IR{.x = 0.0F, .y = 62.0F, .z = kMissionPlayerColliderRadius},
    });
    pop.nav_node_count = 1U;

    // NPC: Stage 2 sector patrol at (20, 22, 4).
    pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
        .id = 705U,
        .model = "patrol_a.skl",
        .position = Float3IR{.x = 20.0F, .y = 22.0F, .z = kMissionPlayerColliderRadius},
    });
    pop.npc_section_count = 1U;

    TacticalMissionWorld world;
    TacticalGameplaySession session;
    world.InitializeFromPop(pop, floor_meshes, Float3IR{}, session);

    Check(world.total_objective_count() == 4U && world.completed_objective_count() == 0U &&
              world.total_bonus_objective_count() == 1U &&
              world.completed_bonus_objective_count() == 0U &&
              world.shots_hit() == 0U && world.npcs_neutralized() == 0U &&
              world.total_damage_taken() == 0.0F,
        "InitializeFromPop builds 4-stage primary DAG + 1 OptionalBonus stage with zeroed telemetry");

    // Stage 1 (ReachZone at y = 14): walk forward along +Y.
    while (world.completed_objective_count() == 0U && session.character.position.y < 20.0F)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 50U},
            {0.0F, 1.0F, 0.0F}, false));
    }
    Check(world.completed_objective_count() == 1U && (world.active_checkpoint_mask() & 0x1U) != 0U,
        "Stage 1 Breach/Recon zone completes 1/4 primary objectives");

    // Stage 2 (EliminateGroup): neutralize sector patrol NPC (5 primary hits = 110 dmg >= 100 HP).
    for (int shot = 0; shot < 6 && world.live_npc_count() > 0U; ++shot)
    {
        const std::array<float, 3> aim =
            AimFromTo(session.character.position, world.npcs()[0].character.position);
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim, false));
    }
    Check(world.completed_objective_count() == 2U && world.shots_hit() == 5U &&
              world.npcs_neutralized() == 1U && (world.active_checkpoint_mask() & 0x2U) != 0U,
        "Stage 2 EliminateGroup completes 2/4 and records shots_hit=5, npcs_neutralized=1");

    // Stage 3 (Interact at floor-snapped CAM: anchor y = 34): walk forward along +Y.
    while (world.completed_objective_count() == 2U && session.character.position.y < 42.0F)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 50U},
            {0.0F, 1.0F, 0.0F}, false));
    }
    Check(world.completed_objective_count() == 3U && (world.active_checkpoint_mask() & 0x4U) != 0U,
        "Stage 3 Secure Tactical Intel/Relay completes 3/4 at floor-snapped CAM: anchor");

    const TacticalWorldSnapshot pre_extract_chk = world.CaptureCheckpoint(session);

    // Stage 4 (Extraction at y = 62) WITHOUT collecting INV: pickup -> OptionalBonus must NOT block win!
    while (!world.mission_completed() && session.character.position.y < 70.0F)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 50U},
            {0.0F, 1.0F, 0.0F}, false));
    }
    Check(world.mission_completed() && world.completed_objective_count() == 4U &&
              world.completed_bonus_objective_count() == 0U &&
              world.total_bonus_objective_count() == 1U &&
              world.active_checkpoint_mask() == 0xFU,
        "Stage 4 Extraction succeeds at 4/4 required objectives without requiring OptionalBonus");

    // Restore pre-extraction checkpoint, collect INV: supply cache, then extract for 4/4 + 1/1 bonus!
    Check(world.RestoreCheckpoint(session, pre_extract_chk) && !world.mission_completed() &&
              world.completed_objective_count() == 3U &&
              world.completed_bonus_objective_count() == 0U,
        "RestoreCheckpoint reverts mission back to 3/4 in-progress state");

    session.character.position = {.x = 0.0F, .y = -4.5F, .z = kMissionPlayerColliderRadius};
    const TacticalWorldStepResult bonus_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false);
    Check(bonus_step.pickup_collected && bonus_step.objective_advanced &&
              world.completed_bonus_objective_count() == 1U &&
              (world.active_checkpoint_mask() & 0x10U) != 0U && !world.mission_completed(),
        "collecting >= 1 INV: pickup completes OptionalBonus objective without prematurely ending mission");

    session.character.position = {.x = 0.0F, .y = 62.0F, .z = kMissionPlayerColliderRadius};
    const TacticalWorldStepResult full_win_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false);
    Check(full_win_step.mission_just_completed && world.mission_completed() &&
              world.completed_objective_count() == 4U &&
              world.completed_bonus_objective_count() == 1U &&
              world.active_checkpoint_mask() == 0x1FU,
        "reaching Extraction after collecting INV: cache completes 4/4 primary + 1/1 bonus (mask 0x1F)");

    // 2. Zero-.POP-NPC level uses ReachZone for Stage 2; sparse .POP falls back seamlessly to 3-stage default DAG.
    {
        omega::retail::PopGameObjectsIR recon_pop = pop;
        recon_pop.npc_spawns.clear();
        recon_pop.npc_section_count = 0U;
        TacticalMissionWorld recon_world;
        TacticalGameplaySession recon_session;
        recon_world.InitializeFromPop(recon_pop, floor_meshes, Float3IR{}, recon_session);
        Check(recon_world.total_objective_count() == 4U && recon_world.triggers().size() == 4U,
            "0-NPC .POP multi-stage DAG substitutes a floor-snapped ReachZone trigger for Stage 2");

        omega::retail::PopGameObjectsIR sparse_pop{};
        sparse_pop.player_spawns.push_back(plr);
        sparse_pop.plr_section_count = 1U;
        TacticalMissionWorld sparse_world;
        TacticalGameplaySession sparse_session;
        sparse_world.InitializeFromPop(sparse_pop, floor_meshes, Float3IR{}, sparse_session);
        Check(sparse_world.total_objective_count() == 3U &&
                  sparse_world.total_bonus_objective_count() == 0U,
            "sparse .POP lacking distinct spatial anchors falls back seamlessly to 3-stage default DAG");
    }
}

void TestFiringNpcMuzzlePosAndObjectiveStageLabels()
{
    const std::array<SpatialMeshIR, 1U> floor_meshes{MakeArenaSpatialMesh(false, false)};

    // 1. Verify firing_npc_muzzle_pos matches the exact peeking/firing NPC (npc.pos + z + 1.45F)
    //    while non-firing NPCs and non-firing ticks yield std::nullopt.
    {
        omega::retail::PopGameObjectsIR pop{};
        omega::retail::PopPlayerSpawn plr{};
        plr.id = 1U;
        plr.position = Float3IR{.x = 22.0F, .y = 0.0F, .z = 2.0F};
        pop.player_spawns.push_back(plr);
        pop.plr_section_count = 1U;

        omega::retail::PopInstanceLink inl{};
        inl.id = 10U;
        inl.aabb_min = Float3IR{.x = 10.0F, .y = -2.5F, .z = 0.0F};
        inl.aabb_max = Float3IR{.x = 12.0F, .y = 2.5F, .z = 1.6F};
        inl.position = Float3IR{.x = 11.0F, .y = 0.0F, .z = 0.0F};
        pop.instance_links.push_back(inl);
        pop.inl_section_count = 1U;

        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(pop, floor_meshes, Float3IR{}, session);
        world.ClearNpcs();
        // NPC 0: distant non-alerted patrol guard at (-90, 90, 4) facing away.
        world.AddPatrolNpc({-90.0F, 90.0F, kMissionPlayerColliderRadius},
            {-90.0F, 110.0F, kMissionPlayerColliderRadius}, 100.0F);
        // NPC 1: combat guard at (4, 0, 4) facing +X toward player, claims PopCoverBox 0 and peeks.
        world.AddPatrolNpc({4.0F, 0.0F, kMissionPlayerColliderRadius},
            {5.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);

        bool saw_hide_nullopt = false;
        bool saw_peek_muzzle = false;
        Float3IR recorded_muzzle{};
        Float3IR expected_npc1_pos{};

        for (int i = 0; i < 45; ++i)
        {
            const TacticalWorldStepResult step = world.StepWorld(
                session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
            if (!step.npc_fired)
            {
                if (world.npcs()[1].in_cover && !world.npcs()[1].peeking_from_cover)
                    saw_hide_nullopt = !step.firing_npc_muzzle_pos.has_value();
                Check(!step.firing_npc_muzzle_pos.has_value(),
                    "non-firing step keeps firing_npc_muzzle_pos at std::nullopt");
            }
            else if (!saw_peek_muzzle)
            {
                saw_peek_muzzle = step.firing_npc_muzzle_pos.has_value() &&
                                  world.npcs()[1].peeking_from_cover;
                if (step.firing_npc_muzzle_pos.has_value())
                {
                    recorded_muzzle = *step.firing_npc_muzzle_pos;
                    expected_npc1_pos = world.npcs()[1].character.position;
                }
            }
        }

        Check(saw_hide_nullopt && saw_peek_muzzle &&
                  std::fabs(recorded_muzzle.x - expected_npc1_pos.x) <= 1.0e-4F &&
                  std::fabs(recorded_muzzle.y - expected_npc1_pos.y) <= 1.0e-4F &&
                  std::fabs(recorded_muzzle.z -
                            (expected_npc1_pos.z + omega::app::kMissionNpcMuzzleHeightOffset)) <=
                      1.0e-4F,
            "firing_npc_muzzle_pos matches exact peeking/firing NPC position + z + 1.45F");
    }

    // 2. Verify active_objective_stage_label() progression on 3-stage default DAG + checkpoint restore.
    {
        TacticalMissionWorld world3;
        world3.BuildCollisionFromSpatialMeshes(floor_meshes);
        world3.AddPatrolNpc({20.0F, 24.0F, kMissionPlayerColliderRadius},
            {20.0F, 30.0F, kMissionPlayerColliderRadius}, 20.0F);
        world3.ConfigureDefaultMissionGraph(
            {0.0F, 12.0F, kMissionPlayerColliderRadius},
            {0.0F, 48.0F, kMissionPlayerColliderRadius});

        TacticalGameplaySession session3;
        session3.Initialize({0.0F, 0.0F, kMissionPlayerColliderRadius});
        Check(world3.active_objective_stage_label() == "BREACH",
            "3-stage default DAG starts at BREACH");

        session3.character.position = {.x = 0.0F, .y = 12.0F, .z = kMissionPlayerColliderRadius};
        static_cast<void>(world3.StepWorld(
            session3, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false));
        Check(world3.active_objective_stage_label() == "NEUTRALIZE",
            "3-stage default DAG advances BREACH -> NEUTRALIZE");
        const TacticalWorldSnapshot stage2_chk = world3.CaptureCheckpoint(session3);

        const std::array<float, 3> aim =
            AimFromTo(session3.character.position, world3.npcs()[0].character.position);
        static_cast<void>(world3.StepWorld(
            session3, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim, false));
        Check(world3.active_objective_stage_label() == "EXTRACT",
            "3-stage default DAG advances NEUTRALIZE -> EXTRACT");

        session3.character.position = {.x = 0.0F, .y = 48.0F, .z = kMissionPlayerColliderRadius};
        static_cast<void>(world3.StepWorld(
            session3, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false));
        Check(world3.mission_completed() && world3.active_objective_stage_label() == "COMPLETE",
            "3-stage default DAG transitions EXTRACT -> COMPLETE on mission completion");

        Check(world3.RestoreCheckpoint(session3, stage2_chk) &&
                  world3.active_objective_stage_label() == "NEUTRALIZE",
            "RestoreCheckpoint reverts active_objective_stage_label() deterministically");
    }

    // 3. Verify active_objective_stage_label() progression on 4-stage .POP DAG (+ OptionalBonus) + restore.
    {
        omega::retail::PopGameObjectsIR pop4{};
        omega::retail::PopPlayerSpawn plr{};
        plr.id = 1U;
        plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 2.0F};
        pop4.player_spawns.push_back(plr);
        pop4.plr_section_count = 1U;

        pop4.inventory_placements.push_back(omega::retail::PopInventoryPlacement{
            .id = 801U,
            .position = Float3IR{.x = 0.0F, .y = -4.5F, .z = kMissionPlayerColliderRadius},
            .category_word = 1U,
            .subtype_word = 1U,
        });
        pop4.inv_section_count = 1U;

        omega::retail::PopInstanceLink inl{};
        inl.id = 802U;
        inl.aabb_min = Float3IR{.x = -1.0F, .y = 13.0F, .z = 0.0F};
        inl.aabb_max = Float3IR{.x = 1.0F, .y = 15.0F, .z = 1.5F};
        inl.position = Float3IR{.x = 0.0F, .y = 14.0F, .z = 0.0F};
        pop4.instance_links.push_back(inl);
        pop4.inl_section_count = 1U;

        omega::retail::PopCameraPlacement cam{};
        cam.id = 803U;
        cam.params[0] = 0.0F;
        cam.params[1] = 34.0F;
        cam.params[2] = 6.0F;
        pop4.cameras.push_back(cam);
        pop4.cam_section_count = 1U;

        pop4.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 804U,
            .position = Float3IR{.x = 0.0F, .y = 62.0F, .z = kMissionPlayerColliderRadius},
        });
        pop4.nav_node_count = 1U;

        pop4.npc_spawns.push_back(omega::retail::PopNpcSpawn{
            .id = 805U,
            .model = "patrol_b.skl",
            .position = Float3IR{.x = 20.0F, .y = 22.0F, .z = kMissionPlayerColliderRadius},
        });
        pop4.npc_section_count = 1U;

        TacticalMissionWorld world4;
        TacticalGameplaySession session4;
        world4.InitializeFromPop(pop4, floor_meshes, Float3IR{}, session4);
        Check(world4.total_objective_count() == 4U &&
                  world4.active_objective_stage_label() == "BREACH",
            "4-stage .POP DAG starts at BREACH even with concurrent active OptionalBonus");

        session4.character.position = {.x = 0.0F, .y = 14.0F, .z = kMissionPlayerColliderRadius};
        static_cast<void>(world4.StepWorld(
            session4, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false));
        Check(world4.active_objective_stage_label() == "NEUTRALIZE",
            "4-stage .POP DAG advances BREACH -> NEUTRALIZE");

        for (int s = 0; s < 6 && world4.live_npc_count() > 0U; ++s)
        {
            const std::array<float, 3> aim =
                AimFromTo(session4.character.position, world4.npcs()[0].character.position);
            static_cast<void>(world4.StepWorld(
                session4, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim, false));
        }
        Check(world4.active_objective_stage_label() == "INTEL RELAY",
            "4-stage .POP DAG advances NEUTRALIZE -> INTEL RELAY");
        const TacticalWorldSnapshot intel_chk = world4.CaptureCheckpoint(session4);

        session4.character.position = {.x = 0.0F, .y = 34.0F, .z = kMissionPlayerColliderRadius};
        static_cast<void>(world4.StepWorld(
            session4, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false));
        Check(world4.active_objective_stage_label() == "EXTRACT",
            "4-stage .POP DAG advances INTEL RELAY -> EXTRACT");

        session4.character.position = {.x = 0.0F, .y = 62.0F, .z = kMissionPlayerColliderRadius};
        static_cast<void>(world4.StepWorld(
            session4, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false));
        Check(world4.mission_completed() && world4.active_objective_stage_label() == "COMPLETE",
            "4-stage .POP DAG transitions EXTRACT -> COMPLETE");

        Check(world4.RestoreCheckpoint(session4, intel_chk) &&
                  world4.active_objective_stage_label() == "INTEL RELAY",
            "RestoreCheckpoint reverts 4-stage .POP active_objective_stage_label() back to INTEL RELAY");
    }
}
} // namespace

int main()
{
    TestCollisionBvhBuildWallBlockingAndHitscanOcclusion();
    TestStealthCoverSnapReleaseAndAuditoryAlertPropagation();
    TestFullThreePhaseObjectiveDagAndCampaignPersistence();
    TestGoldenCheckpointCaptureDivergeRestoreAndBitExactReplay();
    TestPopDrivenWorldAndCheckpointReplay();
    TestNpcAwarenessProgressionAndObjectiveTarget();
    TestNpcReturnFireCoverMitigationDefeatAndWeaponCheckpointDeterminism();
    TestPopCoverVolumesHitMarkersAndGroundSteps();
    TestPlayerArmorAbsorptionPickupRefillDangerMeterAndCheckpoint();
    TestWeaponCurvesRangeSpreadAndApplyWeaponSpecsDeterminism();
    TestInlNpcCoverClaimHideMitigationPeekBurstAndFlankRelease();
    TestMultiStagePopObjectiveDagOptionalBonusAndTelemetryCheckpoint();
    TestFiringNpcMuzzlePosAndObjectiveStageLabels();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " mission checkpoint golden test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_mission_checkpoint_golden_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
