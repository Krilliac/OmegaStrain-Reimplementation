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
} // namespace

int main()
{
    TestCollisionBvhBuildWallBlockingAndHitscanOcclusion();
    TestStealthCoverSnapReleaseAndAuditoryAlertPropagation();
    TestFullThreePhaseObjectiveDagAndCampaignPersistence();
    TestGoldenCheckpointCaptureDivergeRestoreAndBitExactReplay();
    TestPopDrivenWorldAndCheckpointReplay();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " mission checkpoint golden test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_mission_checkpoint_golden_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
