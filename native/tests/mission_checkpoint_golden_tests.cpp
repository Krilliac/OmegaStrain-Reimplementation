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
using omega::app::MissionNpcAnimPose;
using omega::app::MissionNpcAwareness;
using omega::app::MissionNpcState;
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

    // Push right toward the wall at x = 25 for 2 seconds; wall must block at 25 - radius.
    for (int i = 0; i < 40; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.move_right = 1.0F, .step_ms = 50U}, {1.0F, 0.0F, 0.0F},
            false));
    }
    const float expected_wall_stop_x = 25.0F - kMissionPlayerColliderRadius;
    Check(session.character.position.x <= (expected_wall_stop_x + 0.5F) &&
              session.character.position.x >= (expected_wall_stop_x - 2.5F),
        "BVH wall collision stops player at wall plane without tunnelling");
    Check(std::fabs(session.character.position.z - kMissionPlayerColliderRadius) <= 0.35F &&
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

    // Toggle cover ON: snaps to wall front face at x = 25 - kMissionPlayerColliderRadius.
    const TacticalWorldStepResult snap_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 16U}, {0.0F, -1.0F, 0.0F}, true);
    Check(snap_step.cover_snapped && world.in_cover() &&
              std::fabs(session.character.position.x - (25.0F - kMissionPlayerColliderRadius)) <=
                  0.25F,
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

void TestExtractionWaitsForLanding()
{
    TacticalMissionWorld world;
    const std::array<SpatialMeshIR, 1U> meshes{MakeArenaSpatialMesh(false, false)};
    world.BuildCollisionFromSpatialMeshes(meshes);
    world.ConfigureDefaultMissionGraph(
        {0, 0, kMissionPlayerColliderRadius}, {0, 20, kMissionPlayerColliderRadius});
    TacticalGameplaySession session;
    session.Initialize({0, 0, kMissionPlayerColliderRadius});
    const auto step = [&](const TacticalStepInput& input) {
        return world.StepWorld(session, input, {0, 1, 0}, false);
    };

    // Cross the extraction boundary while airborne on the same tick as
    // infiltration and neutralization. Neither trigger pass may award a win.
    const auto entered = step({.move_forward = 1.0F, .jump_pressed = true, .step_ms = 100U});
    Check(entered.player_jumped && !session.character.grounded &&
              session.character.position.y > 2.0F && world.active_checkpoint_mask() == 0x3U &&
              !entered.mission_just_completed && !session.mission_completed,
        "airborne entry can advance infiltration but cannot complete extraction");
    const auto airborne = world.CaptureCheckpoint(session);
    const auto land = [&] {
        TacticalWorldStepResult result{};
        for (int i = 0; i < 70 && !session.character.grounded; ++i)
        {
            result = step({.step_ms = 16U});
            if (session.mission_completed)
                break;
        }
        Check(result.player_landed && result.mission_just_completed &&
                  session.mission_completed && world.active_checkpoint_mask() == 0x7U,
            "landing inside the extraction zone completes the mission exactly on contact");
        return world.CaptureCheckpoint(session);
    };
    const auto finished = land();
    Check(world.RestoreCheckpoint(session, airborne) && land() == finished,
        "airborne extraction checkpoint replays the same landing and completion");

    // A cover snap runs after physics and may have moved the player beyond
    // the end of the floor. The pre-snap contact cannot authorize extraction.
    auto ledge = MakeArenaSpatialMesh(true, false);
    ledge.vertices[1].x = ledge.vertices[2].x = 20.0F;
    for (bool lower_floor : {false, true})
    {
        if (lower_floor)
        {
            const auto n = static_cast<std::uint32_t>(ledge.vertices.size());
            ledge.vertices.insert(ledge.vertices.end(),
                {{20, -20, -1}, {50, -20, -1}, {50, 20, -1}, {20, 20, -1}});
            ledge.triangles.push_back({{n, n + 1U, n + 2U}});
            ledge.triangles.push_back({{n, n + 2U, n + 3U}});
        }
        TacticalMissionWorld ledge_world;
        ledge_world.BuildCollisionFromSpatialMeshes(std::span{&ledge, 1U});
        ledge_world.ConfigureDefaultMissionGraph(
            {15, 0, kMissionPlayerColliderRadius}, {39, 0, kMissionPlayerColliderRadius});
        session.Initialize({15, 0, kMissionPlayerColliderRadius});
        const auto snapped = ledge_world.StepWorld(
            session, TacticalStepInput{.step_ms = 16U}, {0, 1, 0}, true);
        Check(snapped.cover_snapped && session.character.position.x > 22.0F &&
                  !session.character.grounded && ledge_world.active_checkpoint_mask() == 0x3U &&
                  !session.mission_completed,
            "a cover snap past the ledge cannot reuse the previous floor for extraction");
        if (lower_floor)
        {
            TacticalWorldStepResult landing{};
            for (int i = 0; i < 30 && !session.mission_completed; ++i)
                landing = ledge_world.StepWorld(session, {.step_ms = 16U}, {0, 1, 0}, false);
            Check(landing.player_landed && landing.mission_just_completed,
                "extraction waits until the player lands on the lower floor");
        }
    }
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
    {
        const auto marker = world.active_objective_waypoint();
        Check(marker && phase1_target && marker->position == *phase1_target &&
                  !marker->npc_top_z,
            "trigger waypoint has no actor clearance");
    }
    Check(phase1_target.has_value() && std::fabs(phase1_target->x - 10.0F) <= 1.0e-3F &&
              std::fabs(phase1_target->y - 12.0F) <= 1.0e-3F,
        "Phase 1 active_objective_target points to un-fired Infiltrate zone");

    // Step once inside Infiltrate trigger radius (18m) -> transitions to Phase 2 (Neutralize).
    const TacticalWorldStepResult infiltrate_step = world.StepWorld(
        session, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false);
    Check(infiltrate_step.objective_advanced && world.completed_objective_count() == 1U,
        "reaching Infiltrate advances to Neutralize elimination phase");

    const auto phase2_target_initial = world.active_objective_target();
    {
        const auto marker = world.active_objective_waypoint();
        Check(marker && phase2_target_initial && marker->position == *phase2_target_initial &&
                  marker->npc_top_z == world.npcs()[0].upper_cap_centre_z() +
                      kMissionPlayerColliderRadius,
            "waypoint height belongs to the currently selected guard");
    }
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
    {
        const auto marker = world.active_objective_waypoint();
        Check(marker && phase2_target_second && marker->position == *phase2_target_second &&
                  marker->npc_top_z == world.npcs()[1].upper_cap_centre_z() +
                      kMissionPlayerColliderRadius,
            "waypoint height belongs to the currently selected guard");
    }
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
    {
        const auto marker = world.active_objective_waypoint();
        Check(marker && phase3_target && marker->position == *phase3_target &&
                  !marker->npc_top_z,
            "trigger waypoint has no actor clearance");
    }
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

void TestNpcMuzzleBlockedBelowSightline()
{
    auto barrier = MakeArenaSpatialMesh(true, false);
    for (std::size_t i = 4; i < barrier.vertices.size(); ++i)
    {
        barrier.vertices[i].x = 5.0F;
        barrier.vertices[i].z = std::min(5.0F, barrier.vertices[i].z);
    }
    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(std::span{&barrier, 1U});
    const std::array<float, 3> guard{0, 0, kMissionPlayerColliderRadius};
    world.AddPatrolNpc(guard, guard, 100.0F);
    TacticalGameplaySession session;
    session.Initialize({18, 0, kMissionPlayerColliderRadius});
    TacticalWorldStepResult shot{};
    for (int i = 0; i < 30 && !shot.npc_fired; ++i)
        shot = world.StepWorld(session, {.step_ms = 50U}, {-1, 0, 0}, false);
    Check(shot.npc_fired && shot.firing_npc_index == 0U && !world.in_cover(),
        "guard sees over the barrier and fires without an explicit cover action");
    Check(!shot.player_hit && world.player_armor() == 100U &&
              session.health.hitpoints == 100.0F,
        "a barrier between the muzzle and player blocks damage even with clear vision");
    Check(!shot.firing_npc_hit_player && std::fabs(shot.firing_npc_endpoint.x - 5.0F) < 0.001F &&
              shot.firing_npc_endpoint.z > 0.0F && shot.firing_npc_endpoint.z < 5.0F,
        "the displayed shot terminates at the barrier");

    // One beam is drawn per step. A second guard on the player's side of
    // the barrier can hit without changing the first guard's beam.
    TacticalMissionWorld pair;
    pair.BuildCollisionFromSpatialMeshes(std::span{&barrier, 1U});
    pair.AddPatrolNpc(guard, guard, 100.0F);
    const std::array<float, 3> exposed{10, 0, kMissionPlayerColliderRadius};
    pair.AddPatrolNpc(exposed, exposed, 100.0F);
    session.Initialize({18, 0, kMissionPlayerColliderRadius});
    TacticalWorldStepResult volley{};
    for (int i = 0; i < 30 && !volley.npc_fired; ++i)
        volley = pair.StepWorld(session, {.step_ms = 50U}, {-1, 0, 0}, false);
    Check(volley.npc_fired && volley.player_hit && pair.player_armor() == 92U &&
              !volley.firing_npc_hit_player && volley.firing_npc_index == 0U &&
              volley.firing_npc_muzzle_pos == shot.firing_npc_muzzle_pos &&
              volley.firing_npc_endpoint == shot.firing_npc_endpoint,
        "the second guard's hit does not replace the first guard's blocked tracer");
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
              first_shot_result.firing_npc_hit_player &&
              first_shot_result.firing_npc_endpoint.x == combat_session.character.position.x &&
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

    // Manual aim uses the crouched body height. The head clears this low
    // box, a lower hit is mitigated, and the air above the guard is clear.
    const auto hidden = world.CaptureCheckpoint(session);
    for (const auto& [height, hp] :
        std::array<std::pair<float, float>, 3>{{{3.3F, 78.0F}, {2.0F, 89.0F}, {4.5F, 100.0F}}})
    {
        auto point = world.npcs()[0].character.position;
        point.z += height - kMissionPlayerColliderRadius;
        const auto aimed = world.StepWorld(session,
            TacticalStepInput{.fire_pressed = true, .step_ms = 16U},
            {-1.0F, 0.0F, 0.0F}, false, point);
        Check(aimed.player_result.fired && aimed.hit_npc == (hp < 100.0F) &&
                  std::fabs(world.npcs()[0].health.hitpoints - hp) < 1.0e-3F,
            "manual aim distinguishes the exposed head, covered torso and clear air over low cover");
        Check(world.RestoreCheckpoint(session, hidden), "reset the same hidden guard between shots");
    }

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
                Check(!step.firing_npc_muzzle_pos && !step.firing_npc_index,
                    "non-firing steps report neither a muzzle nor a shooter");
            }
            else if (!saw_peek_muzzle)
            {
                saw_peek_muzzle = step.firing_npc_muzzle_pos.has_value() &&
                                  step.firing_npc_index == 1U && world.npcs()[1].peeking_from_cover;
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

void AppendQuadToSpatialMesh(
    SpatialMeshIR& mesh,
    const Float3IR& a,
    const Float3IR& b,
    const Float3IR& c,
    const Float3IR& d)
{
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back(a);
    mesh.vertices.push_back(b);
    mesh.vertices.push_back(c);
    mesh.vertices.push_back(d);
    mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {base, base + 1U, base + 2U}});
    mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {base, base + 2U, base + 3U}});
}

void TestWave32ZUpPlrYawExtractionAndWallDeckEdgeAutoOrientation()
{
    const std::array<SpatialMeshIR, 1U> open_floor_meshes{MakeArenaSpatialMesh(false, false)};

    // (a) Z-up PLR: yaw extraction from row 1 (basis[3], basis[4]) when |basis[8]| > 0.7.
    {
        // Facing -X: row 0 = (0, 1, 0), row 1 = (-1, 0, 0), row 2 = (0, 0, 1) -> yaw = -pi/2.
        omega::retail::PopGameObjectsIR pop_west{};
        omega::retail::PopPlayerSpawn plr_west{};
        plr_west.id = 1U;
        plr_west.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F};
        plr_west.basis_3x3 = {0.0F, 1.0F, 0.0F, -1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        pop_west.player_spawns.push_back(plr_west);
        pop_west.plr_section_count = 1U;

        TacticalMissionWorld world_west;
        TacticalGameplaySession session_west;
        world_west.InitializeFromPop(pop_west, open_floor_meshes, Float3IR{}, session_west);
        Check(std::fabs(world_west.resolved_initial_yaw_radians() - (-1.5707963F)) <= 1.0e-3F,
            "Z-up PLR: basis extracts -pi/2 yaw from row 1 (-X forward)");

        // Facing -Y (180 degrees): row 0 = (-1, 0, 0), row 1 = (0, -1, 0), row 2 = (0, 0, 1).
        omega::retail::PopGameObjectsIR pop_south{};
        omega::retail::PopPlayerSpawn plr_south{};
        plr_south.id = 2U;
        plr_south.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F};
        plr_south.basis_3x3 = {-1.0F, 0.0F, 0.0F, 0.0F, -1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        pop_south.player_spawns.push_back(plr_south);
        pop_south.plr_section_count = 1U;

        TacticalMissionWorld world_south;
        TacticalGameplaySession session_south;
        world_south.InitializeFromPop(pop_south, open_floor_meshes, Float3IR{}, session_south);
        Check(std::cos(world_south.resolved_initial_yaw_radians()) <= -0.999F,
            "Z-up PLR: basis extracts 180-degree (-Y) yaw instead of collapsing to 0.0F");

        // Empty BVH preserves exact Z-up yaw extraction and raw PLR:[0] position.
        TacticalMissionWorld empty_bvh_world;
        TacticalGameplaySession empty_bvh_session;
        empty_bvh_world.InitializeFromPop(
            pop_west, std::span<const SpatialMeshIR>{}, Float3IR{}, empty_bvh_session);
        Check(empty_bvh_world.collision_bvh().empty() &&
                  std::fabs(empty_bvh_session.character.position.z - 1.0F) <= 1.0e-5F &&
                  std::fabs(empty_bvh_world.resolved_initial_yaw_radians() - (-1.5707963F)) <=
                      1.0e-3F,
            "empty collision_bvh preserves raw PLR:[0] coordinates and Z-up yaw");
    }

    // (c1) Wall-facing PLR: yaw (< 10.0F clearance) auto-orients toward open walkable corridor.
    {
        SpatialMeshIR wall_corridor = MakeArenaSpatialMesh(false, false);
        // Blocker wall 3.0m directly ahead (+Y) of spawn, plus side walls forming a corridor south (-Y).
        AppendQuadToSpatialMesh(
            wall_corridor,
            {.x = -18.0F, .y = 3.0F, .z = 0.0F},
            {.x = 18.0F, .y = 3.0F, .z = 0.0F},
            {.x = 18.0F, .y = 3.0F, .z = 16.0F},
            {.x = -18.0F, .y = 3.0F, .z = 16.0F});
        AppendQuadToSpatialMesh(
            wall_corridor,
            {.x = -4.0F, .y = -30.0F, .z = 0.0F},
            {.x = -4.0F, .y = 3.0F, .z = 0.0F},
            {.x = -4.0F, .y = 3.0F, .z = 16.0F},
            {.x = -4.0F, .y = -30.0F, .z = 16.0F});
        AppendQuadToSpatialMesh(
            wall_corridor,
            {.x = 4.0F, .y = -30.0F, .z = 0.0F},
            {.x = 4.0F, .y = 3.0F, .z = 0.0F},
            {.x = 4.0F, .y = 3.0F, .z = 16.0F},
            {.x = 4.0F, .y = -30.0F, .z = 16.0F});
        const std::array<SpatialMeshIR, 1U> meshes{wall_corridor};

        omega::retail::PopGameObjectsIR pop{};
        omega::retail::PopPlayerSpawn plr{};
        plr.id = 10U;
        plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.5F};
        // Authored identity Z-up basis facing +Y straight into the y=3.0F wall!
        plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        pop.player_spawns.push_back(plr);
        pop.plr_section_count = 1U;
        pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 1U,
            .position = Float3IR{.x = 0.0F, .y = -20.0F, .z = 0.0F},
        });
        pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 2U,
            .position = Float3IR{.x = 0.0F, .y = -55.0F, .z = 0.0F},
        });
        pop.nav_node_count = 2U;

        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(pop, meshes, Float3IR{}, session);
        const float yaw = world.resolved_initial_yaw_radians();
        Check(!world.collision_bvh().empty() && std::cos(yaw) <= -0.95F,
            "wall-facing PLR: (< 10m wall ahead) auto-orients down open walkable -Y corridor");
    }

    // (c2) Deck-edge / void-facing PLR: yaw (clear air sightline ahead, but NO walkable floor 5m ahead)
    //      auto-orients onto the walkable deck toward mission flow.
    {
        SpatialMeshIR deck_mesh{};
        // Ship deck ends at y = +2.5F; y > 2.5F is empty void (no wall, no floor!).
        AppendQuadToSpatialMesh(
            deck_mesh,
            {.x = -60.0F, .y = -40.0F, .z = 0.0F},
            {.x = 20.0F, .y = -40.0F, .z = 0.0F},
            {.x = 20.0F, .y = 2.5F, .z = 0.0F},
            {.x = -60.0F, .y = 2.5F, .z = 0.0F});
        const std::array<SpatialMeshIR, 1U> meshes{deck_mesh};

        omega::retail::PopGameObjectsIR pop{};
        omega::retail::PopPlayerSpawn plr{};
        plr.id = 20U;
        plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.5F};
        // Facing +Y off the deck edge into open void!
        plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        pop.player_spawns.push_back(plr);
        pop.plr_section_count = 1U;
        // Mission flow runs along -X down the deck.
        pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 1U,
            .position = Float3IR{.x = -18.0F, .y = -4.0F, .z = 0.0F},
        });
        pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 2U,
            .position = Float3IR{.x = -48.0F, .y = -4.0F, .z = 0.0F},
        });
        pop.nav_node_count = 2U;

        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(pop, meshes, Float3IR{}, session);
        const float yaw = world.resolved_initial_yaw_radians();
        Check(std::sin(yaw) <= -0.85F,
            "deck-edge PLR: without walkable floor 5m ahead re-orients onto walkable -X deck flow");
    }
}

void TestWave32UnflooredPlrFallbackCrateAvoidanceAndCorridorRadius()
{
    SpatialMeshIR finite_floor_mesh{};
    AppendQuadToSpatialMesh(
        finite_floor_mesh,
        {.x = -40.0F, .y = -40.0F, .z = 0.0F},
        {.x = 40.0F, .y = -40.0F, .z = 0.0F},
        {.x = 40.0F, .y = 40.0F, .z = 0.0F},
        {.x = -40.0F, .y = 40.0F, .z = 0.0F});
    const std::array<SpatialMeshIR, 1U> floor_meshes{finite_floor_mesh};

    // (b1) Unfloored PLR:[0] skips cleanly to walkable floored PLR:[1] and holds under gravity.
    {
        omega::retail::PopGameObjectsIR pop{};
        omega::retail::PopPlayerSpawn unfloored_plr{};
        unfloored_plr.id = 1U;
        unfloored_plr.position = Float3IR{.x = 240.0F, .y = 240.0F, .z = 8.0F};
        unfloored_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        pop.player_spawns.push_back(unfloored_plr);

        omega::retail::PopPlayerSpawn floored_plr{};
        floored_plr.id = 2U;
        floored_plr.position = Float3IR{.x = 8.0F, .y = -10.0F, .z = 1.2F};
        floored_plr.basis_3x3 = {0.0F, -1.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        pop.player_spawns.push_back(floored_plr);
        pop.plr_section_count = 2U;

        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(pop, floor_meshes, Float3IR{}, session);

        Check(world.used_pop_player_spawn() &&
                  std::fabs(session.character.position.x - 8.0F) <= 1.0e-3F &&
                  std::fabs(session.character.position.y - (-10.0F)) <= 1.0e-3F &&
                  std::fabs(session.character.position.z - kMissionPlayerColliderRadius) <= 0.05F &&
                  std::fabs(world.resolved_initial_yaw_radians() - 1.5707963F) <= 1.0e-3F,
            "InitializeFromPop skips unfloored PLR:[0] and adopts floored PLR:[1] + its Z-up yaw");

        for (int step = 0; step < 30; ++step)
        {
            static_cast<void>(world.StepWorld(
                session, TacticalStepInput{.step_ms = 32U}, {1.0F, 0.0F, 0.0F}, false));
        }
        Check(session.character.grounded &&
                  std::fabs(session.character.position.z - kMissionPlayerColliderRadius) <= 0.05F,
            "player spawned via floored PLR:[1] remains grounded across 30 gravity steps without falling");
    }

    // (b2) All PLR: unfloored -> falls back to walkable NOD: nav_node, then walkable INV: pickup.
    {
        omega::retail::PopGameObjectsIR nod_fallback_pop{};
        omega::retail::PopPlayerSpawn unfloored_plr{};
        unfloored_plr.id = 1U;
        unfloored_plr.position = Float3IR{.x = 300.0F, .y = 300.0F, .z = 5.0F};
        nod_fallback_pop.player_spawns.push_back(unfloored_plr);
        nod_fallback_pop.plr_section_count = 1U;
        nod_fallback_pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 1U,
            .position = Float3IR{.x = 320.0F, .y = 320.0F, .z = 5.0F},
        });
        nod_fallback_pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 2U,
            .position = Float3IR{.x = -12.0F, .y = 6.0F, .z = 0.5F},
        });
        nod_fallback_pop.nav_node_count = 2U;

        TacticalMissionWorld nod_world;
        TacticalGameplaySession nod_session;
        nod_world.InitializeFromPop(nod_fallback_pop, floor_meshes, Float3IR{}, nod_session);
        Check(nod_world.used_pop_player_spawn() &&
                  std::fabs(nod_session.character.position.x - (-12.0F)) <= 1.0e-3F &&
                  std::fabs(nod_session.character.position.y - 6.0F) <= 1.0e-3F &&
                  std::fabs(nod_session.character.position.z - kMissionPlayerColliderRadius) <=
                      0.05F,
            "when no PLR: hits a walkable floor, InitializeFromPop falls back to first walkable NOD:");

        omega::retail::PopGameObjectsIR inv_fallback_pop{};
        inv_fallback_pop.player_spawns.push_back(unfloored_plr);
        inv_fallback_pop.plr_section_count = 1U;
        inv_fallback_pop.inventory_placements.push_back(omega::retail::PopInventoryPlacement{
            .id = 91U,
            .position = Float3IR{.x = 14.0F, .y = -6.0F, .z = 0.5F},
            .category_word = 1U,
            .subtype_word = 1U,
        });
        inv_fallback_pop.inv_section_count = 1U;

        TacticalMissionWorld inv_world;
        TacticalGameplaySession inv_session;
        inv_world.InitializeFromPop(inv_fallback_pop, floor_meshes, Float3IR{}, inv_session);
        Check(inv_world.used_pop_player_spawn() &&
                  std::fabs(inv_session.character.position.x - 14.0F) <= 1.0e-3F &&
                  std::fabs(inv_session.character.position.y - (-6.0F)) <= 1.0e-3F &&
                  std::fabs(inv_session.character.position.z - kMissionPlayerColliderRadius) <=
                      0.05F,
            "when no PLR: or NOD: hits a walkable floor, InitializeFromPop falls back to walkable INV:");
    }

    // (b3) Multi-point crate-top avoidance + human-scale 1.6F collider in narrow shoot-house corridor.
    {
        Check(TacticalMissionWorld::PlayerColliderRadius() == kMissionPlayerColliderRadius &&
                  kMissionPlayerColliderRadius >= 1.5F && kMissionPlayerColliderRadius <= 1.65F,
            "PlayerColliderRadius is tightened to human-scale [1.5, 1.65]");

        SpatialMeshIR crate_and_corridor = finite_floor_mesh;
        // Narrow 1.6 x 1.6 elevated crate top at (0, 0, z=2.0) above z=0 room floor.
        AppendQuadToSpatialMesh(
            crate_and_corridor,
            {.x = -0.8F, .y = -0.8F, .z = 2.0F},
            {.x = 0.8F, .y = -0.8F, .z = 2.0F},
            {.x = 0.8F, .y = 0.8F, .z = 2.0F},
            {.x = -0.8F, .y = 0.8F, .z = 2.0F});
        // Narrow 4.4-unit wide shoot-house corridor centered at x = 20 (walls at x = 17.8 and 22.2).
        AppendQuadToSpatialMesh(
            crate_and_corridor,
            {.x = 17.8F, .y = -30.0F, .z = 0.0F},
            {.x = 17.8F, .y = 30.0F, .z = 0.0F},
            {.x = 17.8F, .y = 30.0F, .z = 12.0F},
            {.x = 17.8F, .y = -30.0F, .z = 12.0F});
        AppendQuadToSpatialMesh(
            crate_and_corridor,
            {.x = 22.2F, .y = -30.0F, .z = 0.0F},
            {.x = 22.2F, .y = 30.0F, .z = 0.0F},
            {.x = 22.2F, .y = 30.0F, .z = 12.0F},
            {.x = 22.2F, .y = -30.0F, .z = 12.0F});
        const std::array<SpatialMeshIR, 1U> meshes{crate_and_corridor};

        // Single PLR:[0] directly over the narrow crate top steps off onto the z=0 room floor!
        omega::retail::PopGameObjectsIR single_crate_pop{};
        omega::retail::PopPlayerSpawn crate_plr{};
        crate_plr.id = 1U;
        crate_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.2F};
        single_crate_pop.player_spawns.push_back(crate_plr);
        single_crate_pop.plr_section_count = 1U;

        TacticalMissionWorld single_crate_world;
        TacticalGameplaySession single_crate_session;
        single_crate_world.InitializeFromPop(single_crate_pop, meshes, Float3IR{}, single_crate_session);
        Check(std::fabs(single_crate_session.character.position.z - kMissionPlayerColliderRadius) <=
                  0.05F &&
                  std::hypot(single_crate_session.character.position.x,
                      single_crate_session.character.position.y) >= 1.5F,
            "single PLR: perched over narrow crate top steps off onto surrounding z=0 room floor");

        // When PLR:[1] is inside the narrow 4.4-unit corridor on continuous floor, it beats crate-top PLR:[0]
        // and walks cleanly through the narrow corridor without wedging or lifting off the floor!
        omega::retail::PopGameObjectsIR corridor_pop = single_crate_pop;
        omega::retail::PopPlayerSpawn corridor_plr{};
        corridor_plr.id = 2U;
        corridor_plr.position = Float3IR{.x = 20.0F, .y = -15.0F, .z = 0.2F};
        corridor_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        corridor_pop.player_spawns.push_back(corridor_plr);
        corridor_pop.plr_section_count = 2U;

        TacticalMissionWorld corridor_world;
        TacticalGameplaySession corridor_session;
        corridor_world.InitializeFromPop(corridor_pop, meshes, Float3IR{}, corridor_session);
        Check(std::fabs(corridor_session.character.position.x - 20.0F) <= 1.0e-3F &&
                  std::fabs(corridor_session.character.position.y - (-15.0F)) <= 1.0e-3F,
            "continuous-floor corridor PLR:[1] is preferred over crate-top PLR:[0]");

        for (int i = 0; i < 25; ++i)
        {
            static_cast<void>(corridor_world.StepWorld(
                corridor_session,
                TacticalStepInput{.move_forward = 1.0F, .step_ms = 32U},
                {0.0F, 1.0F, 0.0F},
                false));
        }
        Check(corridor_session.character.grounded &&
                  corridor_session.character.position.y > 0.0F &&
                  std::fabs(corridor_session.character.position.z - kMissionPlayerColliderRadius) <=
                      0.05F,
            "human-scale 1.6F collider traverses narrow 4.4-unit corridor grounded without upward wedging");

        // Verify sprinting into a thin zero-thickness .COL wall at large step_ms (50ms & 120ms)
        // never tunnels past the wall plane thanks to StepCharacterSubstepped!
        for (int i = 0; i < 20; ++i)
        {
            static_cast<void>(corridor_world.StepWorld(
                corridor_session,
                TacticalStepInput{
                    .move_right = 1.0F,
                    .sprint_held = true,
                    .step_ms = (i % 2 == 0) ? 50U : 120U,
                },
                {1.0F, 0.0F, 0.0F},
                false));
        }
        Check(corridor_session.character.position.x <= (22.2F - kMissionPlayerColliderRadius + 0.25F) &&
                  corridor_session.character.position.x >= 19.5F,
            "substepped 1.6F collider stops cleanly against thin .COL wall even under full-speed sprint");

        // Verify indoor duct with low ceiling (z = 3.6F above z = 0.0F floor, PLR at z = 1.6F)
        // snaps to the interior duct floor (z = 1.6F) rather than snapping onto the duct roof!
        SpatialMeshIR duct_mesh = finite_floor_mesh;
        AppendQuadToSpatialMesh(
            duct_mesh,
            {.x = -12.0F, .y = -12.0F, .z = 3.6F},
            {.x = 12.0F, .y = -12.0F, .z = 3.6F},
            {.x = 12.0F, .y = 12.0F, .z = 3.6F},
            {.x = -12.0F, .y = 12.0F, .z = 3.6F});
        const std::array<SpatialMeshIR, 1U> duct_meshes{duct_mesh};

        omega::retail::PopGameObjectsIR duct_pop{};
        omega::retail::PopPlayerSpawn duct_plr{};
        duct_plr.id = 77U;
        duct_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.6F};
        duct_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        duct_pop.player_spawns.push_back(duct_plr);
        duct_pop.plr_section_count = 1U;

        TacticalMissionWorld duct_world;
        TacticalGameplaySession duct_session;
        duct_world.InitializeFromPop(duct_pop, duct_meshes, Float3IR{}, duct_session);
        Check(std::fabs(duct_session.character.position.z - kMissionPlayerColliderRadius) <= 0.05F,
            "indoor low-ceiling duct PLR: caps floor probe below ceiling instead of snapping onto roof");
    }
}

void TestWave32DeterministicStaggeredNpcCoverPhasesAnimPosesAndReplay()
{
    const std::array<SpatialMeshIR, 1U> floor_meshes{MakeArenaSpatialMesh(false, false)};

    omega::retail::PopGameObjectsIR pop{};
    omega::retail::PopPlayerSpawn plr{};
    plr.id = 1U;
    plr.position = Float3IR{.x = 22.0F, .y = 0.0F, .z = 0.5F};
    plr.basis_3x3 = {0.0F, 1.0F, 0.0F, -1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    pop.player_spawns.push_back(plr);
    pop.plr_section_count = 1U;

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
    pop.instance_links.push_back(
        make_inl(10U, {.x = 10.0F, .y = -5.0F, .z = 0.0F}, {.x = 12.0F, .y = -1.0F, .z = 1.6F}));
    pop.instance_links.push_back(
        make_inl(11U, {.x = 10.0F, .y = 1.0F, .z = 0.0F}, {.x = 12.0F, .y = 5.0F, .z = 1.6F}));
    pop.inl_section_count = 2U;

    // 4 POP NPCs -> deterministic staggered phases 0.00s, 0.67s, 1.34s, 2.01s.
    pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
        .id = 101U,
        .model = "g0.skl",
        .position = Float3IR{.x = 7.0F, .y = -3.0F, .z = kMissionPlayerColliderRadius},
    });
    pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
        .id = 102U,
        .model = "g1.skl",
        .position = Float3IR{.x = 7.0F, .y = 3.0F, .z = kMissionPlayerColliderRadius},
    });
    pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
        .id = 103U,
        .model = "g2.skl",
        .position = Float3IR{.x = -150.0F, .y = 120.0F, .z = kMissionPlayerColliderRadius},
    });
    pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
        .id = 104U,
        .model = "g3.skl",
        .position = Float3IR{.x = -150.0F, .y = -120.0F, .z = kMissionPlayerColliderRadius},
    });
    pop.npc_section_count = 4U;

    TacticalMissionWorld world;
    TacticalGameplaySession session;
    world.InitializeFromPop(pop, floor_meshes, Float3IR{}, session);

    Check(world.npcs().size() == 4U &&
              std::fabs(world.npcs()[0].cover_cycle_seconds - 0.0F) <= 1.0e-5F &&
              std::fabs(world.npcs()[1].cover_cycle_seconds - 0.67F) <= 1.0e-5F &&
              std::fabs(world.npcs()[2].cover_cycle_seconds - 1.34F) <= 1.0e-5F &&
              std::fabs(world.npcs()[3].cover_cycle_seconds - 2.01F) <= 1.0e-5F,
        "InitializeFromPop seeds deterministic staggered cover_cycle_seconds by NPC index when INL: cover exists");

    // Initial stationary before first step -> Idle pose.
    Check(world.npcs()[2].is_alive() && !world.npcs()[2].is_moving() &&
              !world.npcs()[2].peeking() && !world.npcs()[2].firing() &&
              world.npcs()[2].awareness() == MissionNpcAwareness::Hidden &&
              world.npcs()[2].anim_pose() == MissionNpcAnimPose::Idle,
        "unstepped stationary MissionNpcState reports Hidden awareness and Idle anim_pose");

    // Fire an unsuppressed shot to alert nearby NPCs 0 & 1 so they claim their cover boxes,
    // while distant NPC 2 continues patrolling (Patrol anim_pose).
    static_cast<void>(world.StepWorld(
        session, TacticalStepInput{.fire_pressed = true, .step_ms = 50U}, {-1.0F, 0.0F, 0.0F},
        false));
    Check(world.npcs()[2].is_moving() &&
              world.npcs()[2].anim_pose() == MissionNpcAnimPose::Patrol,
        "moving patrol NPC reports Patrol anim_pose");

    bool saw_staggered_hide_vs_peek = false;
    for (int i = 0; i < 30; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false));
        const MissionNpcState& n0 = world.npcs()[0];
        const MissionNpcState& n1 = world.npcs()[1];
        if (n0.in_cover && n1.in_cover && n0.peeking() != n1.peeking())
        {
            const MissionNpcState& peeker = n1.peeking() ? n1 : n0;
            const MissionNpcState& hider = n1.peeking() ? n0 : n1;
            if (peeker.anim_pose() == MissionNpcAnimPose::PeekAimFire &&
                hider.anim_pose() == MissionNpcAnimPose::CrouchCover &&
                peeker.firing() && hider.hiding_in_cover())
            {
                saw_staggered_hide_vs_peek = true;
                break;
            }
        }
    }
    Check(saw_staggered_hide_vs_peek,
        "staggered cover_cycle_seconds drives simultaneous CrouchCover vs PeekAimFire across squadmates");

    // Capture mid-combat staggered checkpoint, diverge by defeating NPC 0 (Downed pose), restore, and verify 25-step replay!
    const TacticalWorldSnapshot staggered_chk = world.CaptureCheckpoint(session);

    for (int s = 0; s < 12 && world.npcs()[0].is_alive(); ++s)
    {
        const std::array<float, 3> aim =
            AimFromTo(session.character.position, world.npcs()[0].character.position);
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.fire_pressed = true, .step_ms = 40U}, aim, false));
    }
    Check(!world.npcs()[0].is_alive() &&
              world.npcs()[0].anim_pose() == MissionNpcAnimPose::Downed,
        "defeated NPC transitions cleanly to Downed anim_pose");

    Check(world.RestoreCheckpoint(session, staggered_chk) &&
              world.CaptureCheckpoint(session) == staggered_chk,
        "RestoreCheckpoint restores staggered NPC cover phases bit-identically");

    auto run_25 = [&](std::vector<TacticalWorldStepResult>& out) -> TacticalWorldSnapshot
    {
        out.clear();
        out.reserve(25U);
        for (int i = 0; i < 25; ++i)
        {
            out.push_back(world.StepWorld(
                session,
                TacticalStepInput{
                    .fire_pressed = (i % 6 == 0),
                    .move_right = (i < 10) ? 0.3F : -0.3F,
                    .crouch_held = (i >= 12),
                    .step_ms = 40U,
                },
                {-1.0F, 0.0F, 0.0F},
                false));
        }
        return world.CaptureCheckpoint(session);
    };

    std::vector<TacticalWorldStepResult> run_a;
    const TacticalWorldSnapshot snap_a = run_25(run_a);
    Check(world.RestoreCheckpoint(session, staggered_chk),
        "second RestoreCheckpoint succeeds before staggered cover replay B");
    std::vector<TacticalWorldStepResult> run_b;
    const TacticalWorldSnapshot snap_b = run_25(run_b);
    Check(run_a == run_b && snap_a == snap_b,
        "25-step replay with staggered multi-NPC cover phases is 100% bit-exact");
}

void TestWave32UndersideSlabSubFloorRescueTableStepOffAndDeadEndYawGuard()
{
    // 1. Underside-slab & deep below-floor PLR: Z rescue:
    //    (a) Room floor at z = 0.0F with outer hull sub-floor at z = -12.0F and PLR: authored at
    //        z = -1.5F (under the slab): upward probe hits underside of z = 0.0F, must NOT clamp
    //        onto the deep z = -12.0F void and instead snaps onto z = 0.0F room floor.
    //    (b) Room floor at z = 0.0F with upper roof at z = 12.0F and PLR: authored at z = -6.0F
    //        (> 3.0m below floor): +18.0F extended peeling probe peels past z = 12.0F roof and
    //        picks z = 0.0F room floor (smallest |floor_z - raw_pos.z| with clear headroom).
    {
        SpatialMeshIR two_shell_mesh{};
        AppendQuadToSpatialMesh(
            two_shell_mesh,
            {.x = -36.0F, .y = -36.0F, .z = -12.0F},
            {.x = 36.0F, .y = -36.0F, .z = -12.0F},
            {.x = 36.0F, .y = 36.0F, .z = -12.0F},
            {.x = -36.0F, .y = 36.0F, .z = -12.0F});
        AppendQuadToSpatialMesh(
            two_shell_mesh,
            {.x = -24.0F, .y = -24.0F, .z = 0.0F},
            {.x = 24.0F, .y = -24.0F, .z = 0.0F},
            {.x = 24.0F, .y = 24.0F, .z = 0.0F},
            {.x = -24.0F, .y = 24.0F, .z = 0.0F});
        AppendQuadToSpatialMesh(
            two_shell_mesh,
            {.x = -24.0F, .y = -24.0F, .z = 12.0F},
            {.x = 24.0F, .y = -24.0F, .z = 12.0F},
            {.x = 24.0F, .y = 24.0F, .z = 12.0F},
            {.x = -24.0F, .y = 24.0F, .z = 12.0F});
        const std::array<SpatialMeshIR, 1U> shell_meshes{two_shell_mesh};

        omega::retail::PopGameObjectsIR shallow_under_pop{};
        omega::retail::PopPlayerSpawn shallow_plr{};
        shallow_plr.id = 1U;
        shallow_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = -1.5F};
        shallow_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        shallow_under_pop.player_spawns.push_back(shallow_plr);
        shallow_under_pop.plr_section_count = 1U;

        TacticalMissionWorld shallow_world;
        TacticalGameplaySession shallow_session;
        shallow_world.InitializeFromPop(
            shallow_under_pop, shell_meshes, Float3IR{}, shallow_session);
        for (int s = 0; s < 30; ++s)
        {
            static_cast<void>(shallow_world.StepWorld(
                shallow_session, TacticalStepInput{.step_ms = 32U}, {0.0F, 1.0F, 0.0F}, false));
        }
        Check(shallow_session.character.grounded &&
                  std::fabs(shallow_session.character.position.z - kMissionPlayerColliderRadius) <=
                      0.05F,
            "PLR: authored 1.5m beneath room slab ignores deep -12m outer shell and holds on z=0 floor");

        omega::retail::PopGameObjectsIR mid_under_pop{};
        omega::retail::PopPlayerSpawn mid_plr{};
        mid_plr.id = 2U;
        mid_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = -4.5F};
        mid_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        mid_under_pop.player_spawns.push_back(mid_plr);
        mid_under_pop.plr_section_count = 1U;

        TacticalMissionWorld mid_world;
        TacticalGameplaySession mid_session;
        mid_world.InitializeFromPop(mid_under_pop, shell_meshes, Float3IR{}, mid_session);
        for (int s = 0; s < 30; ++s)
        {
            static_cast<void>(mid_world.StepWorld(
                mid_session, TacticalStepInput{.step_ms = 32U}, {0.0F, 1.0F, 0.0F}, false));
        }
        Check(mid_session.character.grounded &&
                  std::fabs(mid_session.character.position.z - kMissionPlayerColliderRadius) <=
                      0.05F,
            "PLR: authored 4.5m beneath room slab prefers z=0 floor (4.5m) over deep -12m outer hull (7.5m)");

        SpatialMeshIR floor_and_roof_mesh{};
        AppendQuadToSpatialMesh(
            floor_and_roof_mesh,
            {.x = -24.0F, .y = -24.0F, .z = 0.0F},
            {.x = 24.0F, .y = -24.0F, .z = 0.0F},
            {.x = 24.0F, .y = 24.0F, .z = 0.0F},
            {.x = -24.0F, .y = 24.0F, .z = 0.0F});
        AppendQuadToSpatialMesh(
            floor_and_roof_mesh,
            {.x = -24.0F, .y = -24.0F, .z = 12.0F},
            {.x = 24.0F, .y = -24.0F, .z = 12.0F},
            {.x = 24.0F, .y = 24.0F, .z = 12.0F},
            {.x = -24.0F, .y = 24.0F, .z = 12.0F});
        const std::array<SpatialMeshIR, 1U> floor_and_roof_meshes{floor_and_roof_mesh};

        omega::retail::PopGameObjectsIR deep_under_pop{};
        omega::retail::PopPlayerSpawn deep_plr{};
        deep_plr.id = 3U;
        deep_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = -6.0F};
        deep_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        deep_under_pop.player_spawns.push_back(deep_plr);
        deep_under_pop.plr_section_count = 1U;

        TacticalMissionWorld deep_world;
        TacticalGameplaySession deep_session;
        deep_world.InitializeFromPop(
            deep_under_pop, floor_and_roof_meshes, Float3IR{}, deep_session);
        for (int s = 0; s < 30; ++s)
        {
            static_cast<void>(deep_world.StepWorld(
                deep_session, TacticalStepInput{.step_ms = 32U}, {0.0F, 1.0F, 0.0F}, false));
        }
        Check(deep_session.character.grounded &&
                  std::fabs(deep_session.character.position.z - kMissionPlayerColliderRadius) <=
                      0.05F,
            "PLR: authored 6.0m beneath room slab with no sub-floor peels past +12m roof onto z=0 floor");
    }

    // 2. 0.85m-tall banquet/dining table (3.2m x 5.2m at z = 0.85F above z = 0.0F hall floor)
    //    is detected via tightened 0.55F same-level tolerance + r = 3.4F outer ring and steps off!
    {
        SpatialMeshIR hall_table_mesh{};
        AppendQuadToSpatialMesh(
            hall_table_mesh,
            {.x = -30.0F, .y = -30.0F, .z = 0.0F},
            {.x = 30.0F, .y = -30.0F, .z = 0.0F},
            {.x = 30.0F, .y = 30.0F, .z = 0.0F},
            {.x = -30.0F, .y = 30.0F, .z = 0.0F});
        AppendQuadToSpatialMesh(
            hall_table_mesh,
            {.x = -1.6F, .y = -2.6F, .z = 0.85F},
            {.x = 1.6F, .y = -2.6F, .z = 0.85F},
            {.x = 1.6F, .y = 2.6F, .z = 0.85F},
            {.x = -1.6F, .y = 2.6F, .z = 0.85F});
        const std::array<SpatialMeshIR, 1U> table_meshes{hall_table_mesh};

        omega::retail::PopGameObjectsIR table_pop{};
        omega::retail::PopPlayerSpawn table_plr{};
        table_plr.id = 11U;
        table_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.1F};
        table_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        table_pop.player_spawns.push_back(table_plr);
        table_pop.plr_section_count = 1U;

        TacticalMissionWorld table_world;
        TacticalGameplaySession table_session;
        table_world.InitializeFromPop(table_pop, table_meshes, Float3IR{}, table_session);
        Check(std::fabs(table_session.character.position.z - kMissionPlayerColliderRadius) <=
                  0.05F &&
                  std::hypot(table_session.character.position.x,
                      table_session.character.position.y) >= 2.0F,
            "PLR: over 0.85m-tall banquet table steps off onto surrounding z=0 hall floor");
    }

    // 3. Low-arched 9.5m tunnel (-Y) vs 1.5m dead-end fan/wall (+Y) with distant objective behind
    //    the dead-end wall: never flips 180 degrees into the < 2m dead end!
    {
        SpatialMeshIR tunnel_mesh{};
        // Tunnel floor spanning y in [-12, +12], plus distant room floor beyond the dead-end wall.
        AppendQuadToSpatialMesh(
            tunnel_mesh,
            {.x = -25.0F, .y = -25.0F, .z = 0.0F},
            {.x = 25.0F, .y = -25.0F, .z = 0.0F},
            {.x = 25.0F, .y = 120.0F, .z = 0.0F},
            {.x = -25.0F, .y = 120.0F, .z = 0.0F});
        // Low tunnel ceiling at z = 3.3F (below old 3.8F eye / 3.5F floor probe heights).
        AppendQuadToSpatialMesh(
            tunnel_mesh,
            {.x = -3.2F, .y = -12.0F, .z = 3.3F},
            {.x = 3.2F, .y = -12.0F, .z = 3.3F},
            {.x = 3.2F, .y = 2.0F, .z = 3.3F},
            {.x = -3.2F, .y = 2.0F, .z = 3.3F});
        // Tunnel side walls at x = +-3.2F and a tunnel bend wall 9.5m ahead along -Y (y = -9.5F).
        AppendQuadToSpatialMesh(
            tunnel_mesh,
            {.x = -3.2F, .y = -9.5F, .z = 0.0F},
            {.x = -3.2F, .y = 1.5F, .z = 0.0F},
            {.x = -3.2F, .y = 1.5F, .z = 4.0F},
            {.x = -3.2F, .y = -9.5F, .z = 4.0F});
        AppendQuadToSpatialMesh(
            tunnel_mesh,
            {.x = 3.2F, .y = -9.5F, .z = 0.0F},
            {.x = 3.2F, .y = 1.5F, .z = 0.0F},
            {.x = 3.2F, .y = 1.5F, .z = 4.0F},
            {.x = 3.2F, .y = -9.5F, .z = 4.0F});
        AppendQuadToSpatialMesh(
            tunnel_mesh,
            {.x = -3.2F, .y = -9.5F, .z = 0.0F},
            {.x = 3.2F, .y = -9.5F, .z = 0.0F},
            {.x = 3.2F, .y = -9.5F, .z = 4.0F},
            {.x = -3.2F, .y = -9.5F, .z = 4.0F});
        // Dead-end exhaust-fan frame at y = +1.5F behind spawn (split with a narrow 0.4m center
        // gap so a single center ray would slip through while +-0.55m shoulder rays catch it!).
        AppendQuadToSpatialMesh(
            tunnel_mesh,
            {.x = -3.2F, .y = 1.5F, .z = 0.0F},
            {.x = -0.2F, .y = 1.5F, .z = 0.0F},
            {.x = -0.2F, .y = 1.5F, .z = 4.0F},
            {.x = -3.2F, .y = 1.5F, .z = 4.0F});
        AppendQuadToSpatialMesh(
            tunnel_mesh,
            {.x = 0.2F, .y = 1.5F, .z = 0.0F},
            {.x = 3.2F, .y = 1.5F, .z = 0.0F},
            {.x = 3.2F, .y = 1.5F, .z = 4.0F},
            {.x = 0.2F, .y = 1.5F, .z = 4.0F});
        const std::array<SpatialMeshIR, 1U> tunnel_meshes{tunnel_mesh};

        omega::retail::PopGameObjectsIR tunnel_pop{};
        omega::retail::PopPlayerSpawn tunnel_plr{};
        tunnel_plr.id = 31U;
        tunnel_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.3F};
        // Authored Z-up basis facing -Y (180 deg) down the 9.5m tunnel!
        tunnel_plr.basis_3x3 = {-1.0F, 0.0F, 0.0F, 0.0F, -1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        tunnel_pop.player_spawns.push_back(tunnel_plr);
        tunnel_pop.plr_section_count = 1U;
        // Distant mission anchors lie behind the y = +1.5F dead-end wall (+Y direction).
        tunnel_pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 1U,
            .position = Float3IR{.x = 0.0F, .y = 45.0F, .z = 0.0F},
        });
        tunnel_pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 2U,
            .position = Float3IR{.x = 0.0F, .y = 95.0F, .z = 0.0F},
        });
        tunnel_pop.nav_node_count = 2U;

        TacticalMissionWorld tunnel_world;
        TacticalGameplaySession tunnel_session;
        tunnel_world.InitializeFromPop(tunnel_pop, tunnel_meshes, Float3IR{}, tunnel_session);
        const float resolved_yaw = tunnel_world.resolved_initial_yaw_radians();
        Check(std::cos(resolved_yaw) <= -0.95F,
            "9.5m low-ceiling tunnel PLR: preserves -Y tunnel yaw instead of flipping into 1.5m dead-end fan wall");
    }

    // 4. Empty-PLR: (PLR: count == 0) .POP with sub-floor fallback_spawn (z = -8.8F) skips
    //    out-of-bounds NOD:[0], grounds on Tier-0 walkable atrium NOD:[1] (z = 0.0F), and runs
    //    ResolveSafeSpawnYaw away from a +Y wall down the open -Y atrium!
    {
        SpatialMeshIR atrium_mesh{};
        AppendQuadToSpatialMesh(
            atrium_mesh,
            {.x = -40.0F, .y = -40.0F, .z = 0.0F},
            {.x = 40.0F, .y = -40.0F, .z = 0.0F},
            {.x = 40.0F, .y = 40.0F, .z = 0.0F},
            {.x = -40.0F, .y = 40.0F, .z = 0.0F});
        AppendQuadToSpatialMesh(
            atrium_mesh,
            {.x = -18.0F, .y = 3.0F, .z = 0.0F},
            {.x = 18.0F, .y = 3.0F, .z = 0.0F},
            {.x = 18.0F, .y = 3.0F, .z = 14.0F},
            {.x = -18.0F, .y = 3.0F, .z = 14.0F});
        AppendQuadToSpatialMesh(
            atrium_mesh,
            {.x = -4.0F, .y = -30.0F, .z = 0.0F},
            {.x = -4.0F, .y = 3.0F, .z = 0.0F},
            {.x = -4.0F, .y = 3.0F, .z = 14.0F},
            {.x = -4.0F, .y = -30.0F, .z = 14.0F});
        AppendQuadToSpatialMesh(
            atrium_mesh,
            {.x = 4.0F, .y = -30.0F, .z = 0.0F},
            {.x = 4.0F, .y = 3.0F, .z = 0.0F},
            {.x = 4.0F, .y = 3.0F, .z = 14.0F},
            {.x = 4.0F, .y = -30.0F, .z = 14.0F});
        const std::array<SpatialMeshIR, 1U> atrium_meshes{atrium_mesh};
        const Float3IR sub_floor_fallback{.x = 0.04F, .y = 0.0F, .z = -8.8F};

        omega::retail::PopGameObjectsIR empty_plr_pop{};
        empty_plr_pop.plr_section_count = 0U;
        empty_plr_pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 1U,
            .position = Float3IR{.x = 0.0F, .y = 165.0F, .z = 0.0F},
        });
        empty_plr_pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 2U,
            .position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F},
        });
        empty_plr_pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 3U,
            .position = Float3IR{.x = 0.0F, .y = -24.0F, .z = 0.0F},
        });
        empty_plr_pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 4U,
            .position = Float3IR{.x = 0.0F, .y = -36.0F, .z = 0.0F},
        });
        empty_plr_pop.nav_node_count = 4U;

        TacticalMissionWorld empty_plr_world;
        TacticalGameplaySession empty_plr_session;
        empty_plr_world.InitializeFromPop(
            empty_plr_pop, atrium_meshes, sub_floor_fallback, empty_plr_session);
        Check(std::fabs(empty_plr_session.character.position.x) <= 1.0e-3F &&
                  std::fabs(empty_plr_session.character.position.y) <= 1.0e-3F &&
                  std::fabs(empty_plr_session.character.position.z -
                            kMissionPlayerColliderRadius) <= 0.05F &&
                  std::cos(empty_plr_world.resolved_initial_yaw_radians()) <= -0.95F,
            "empty-PLR: .POP skips unfloored NOD:[0], grounds on walkable atrium NOD:[1], and runs ResolveSafeSpawnYaw");

        for (int s = 0; s < 30; ++s)
        {
            static_cast<void>(empty_plr_world.StepWorld(
                empty_plr_session, TacticalStepInput{.step_ms = 32U}, {0.0F, -1.0F, 0.0F}, false));
        }
        Check(empty_plr_session.character.grounded &&
                  std::fabs(empty_plr_session.character.position.z -
                            kMissionPlayerColliderRadius) <= 0.05F,
            "empty-PLR: NOD:-grounded spawn holds firm across 30 gravity steps without falling below z=0");

        // Also verify fallback_spawn floor rescue when PLR:, NOD:, and INV: are all empty,
        // and exact raw fallback_spawn preservation when collision_bvh is empty.
        const omega::retail::PopGameObjectsIR totally_empty_pop{};
        TacticalMissionWorld fb_rescue_world;
        TacticalGameplaySession fb_rescue_session;
        fb_rescue_world.InitializeFromPop(
            totally_empty_pop, atrium_meshes, sub_floor_fallback, fb_rescue_session);
        Check(std::fabs(fb_rescue_session.character.position.x - 0.04F) <= 1.0e-3F &&
                  std::fabs(fb_rescue_session.character.position.z -
                            kMissionPlayerColliderRadius) <= 0.05F,
            "empty-PLR:/NOD:/INV: .POP rescues sub-floor fallback_spawn (-8.8m) onto z=0 atrium floor");

        TacticalMissionWorld empty_bvh_fb_world;
        TacticalGameplaySession empty_bvh_fb_session;
        empty_bvh_fb_world.InitializeFromPop(
            empty_plr_pop, std::span<const SpatialMeshIR>{}, sub_floor_fallback,
            empty_bvh_fb_session);
        Check(std::fabs(empty_bvh_fb_session.character.position.x - 0.04F) <= 1.0e-5F &&
                  std::fabs(empty_bvh_fb_session.character.position.z - (-8.8F)) <= 1.0e-5F,
            "empty collision_bvh with empty PLR: preserves exact raw fallback_spawn");
    }
}

void TestWave51CoopRemoteNpcDamageAndSharedObjectiveMaskSync()
{
    const std::array<SpatialMeshIR, 1U> meshes{MakeArenaSpatialMesh(false, false)};
    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(meshes);
    world.ConfigureDefaultMissionGraph(
        {20.0F, 0.0F, kMissionPlayerColliderRadius},
        {80.0F, 0.0F, kMissionPlayerColliderRadius});
    world.AddPatrolNpc(
        {40.0F, 0.0F, kMissionPlayerColliderRadius},
        {40.0F, 0.0F, kMissionPlayerColliderRadius}, 40.0F);
    world.AddPatrolNpc(
        {48.0F, 0.0F, kMissionPlayerColliderRadius},
        {48.0F, 0.0F, kMissionPlayerColliderRadius}, 40.0F);

    TacticalGameplaySession session;
    session.Initialize({0.0F, 0.0F, kMissionPlayerColliderRadius});

    // 1. Out-of-bounds, negative, zero, and NaN remote NPC damage fail closed cleanly.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    Check(!world.ApplyRemoteNpcDamage(99U, 15.0F, false) &&
              !world.ApplyRemoteNpcDamage(0U, -5.0F, false) &&
              !world.ApplyRemoteNpcDamage(0U, 0.0F, false) &&
              !world.ApplyRemoteNpcDamage(0U, nan, false) &&
              world.live_npc_count() == 2U && world.npcs_neutralized() == 0U,
        "ApplyRemoteNpcDamage fails closed on OOB, negative, zero, and NaN inputs");

    // 2. Partial remote hit lowers HP without neutralizing.
    const float hp0_before = world.npcs()[0U].health.hitpoints;
    Check(world.ApplyRemoteNpcDamage(0U, 12.0F, false) &&
              std::fabs(world.npcs()[0U].health.hitpoints - (hp0_before - 12.0F)) <= 1.0e-4F &&
              !world.npcs()[0U].defeated && world.live_npc_count() == 2U &&
              world.npcs_neutralized() == 0U,
        "ApplyRemoteNpcDamage applies bounded non-lethal hit cleanly");

    // 3. Lethal remote neutralization + duplicate call on already-defeated NPC.
    Check(world.ApplyRemoteNpcDamage(0U, 2000.0F, false) &&
              world.npcs()[0U].defeated && !world.npcs()[0U].health.alive &&
              world.npcs()[0U].health.hitpoints == 0.0F &&
              world.live_npc_count() == 1U && world.npcs_neutralized() == 1U &&
              !world.ApplyRemoteNpcDamage(0U, 10.0F, true) &&
              world.npcs_neutralized() == 1U,
        "ApplyRemoteNpcDamage clamps lethal damage, neutralizes once, and ignores already-defeated NPC");

    // 4. SyncSharedObjectiveMask unlocks chained prerequisites cleanly and is idempotent.
    // Advance Infiltrate (bit 0) -> unlocks Neutralize (bit 1), which is still blocked by 1 live NPC,
    // then neutralizing the last NPC via ApplyRemoteNpcDamage completes Neutralize (bit 1)!
    Check(world.SyncSharedObjectiveMask(session, 0U) == 0U &&
              world.SyncSharedObjectiveMask(session, 0x1U) == 1U &&
              world.active_checkpoint_mask() == 0x1U &&
              world.SyncSharedObjectiveMask(session, 0x1U) == 0U &&
              !session.mission_completed,
        "SyncSharedObjectiveMask completes root Infiltrate bit and is idempotent on repeat");

    Check(world.ApplyRemoteNpcDamage(1U, 0.0F, true) &&
              world.live_npc_count() == 0U && world.npcs_neutralized() == 2U &&
              (world.active_checkpoint_mask() & 0x3U) == 0x3U &&
              !session.mission_completed,
        "ApplyRemoteNpcDamage neutralizing last hostile advances active Neutralize objective");

    // Syncing bit 2 (Extract) + bit 0/1 chained on a fresh world verifies fixed-point chained unlock.
    Check(world.SyncSharedObjectiveMask(session, 0x4U) == 1U &&
              world.mission_completed() && session.mission_completed &&
              world.active_checkpoint_mask() == 0x7U &&
              world.SyncSharedObjectiveMask(session, 0x7U) == 0U,
        "SyncSharedObjectiveMask completes Extract bit and latches mission_completed");

    // Chained multi-bit sync on fresh world + untouched deterministic checkpoint replay.
    TacticalMissionWorld chained_world;
    chained_world.BuildCollisionFromSpatialMeshes(meshes);
    chained_world.ConfigureDefaultMissionGraph(
        {20.0F, 0.0F, kMissionPlayerColliderRadius},
        {80.0F, 0.0F, kMissionPlayerColliderRadius});
    TacticalGameplaySession chained_session;
    chained_session.Initialize({0.0F, 0.0F, kMissionPlayerColliderRadius});
    const TacticalWorldSnapshot before_sync = chained_world.CaptureCheckpoint(chained_session);

    Check(chained_world.SyncSharedObjectiveMask(chained_session, 0x3U) == 2U &&
              chained_world.active_checkpoint_mask() == 0x3U &&
              !chained_session.mission_completed,
        "SyncSharedObjectiveMask unlocks chained Infiltrate->Neutralize in one call");

    Check(chained_world.RestoreCheckpoint(chained_session, before_sync) &&
              chained_world.active_checkpoint_mask() == 0U &&
              !chained_world.mission_completed(),
        "RestoreCheckpoint rolls back SyncSharedObjectiveMask deterministically");

    const TacticalWorldStepResult step_a = chained_world.StepWorld(
        chained_session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 32U},
        {0.0F, 1.0F, 0.0F}, false);
    Check(chained_world.RestoreCheckpoint(chained_session, before_sync),
        "RestoreCheckpoint succeeds before deterministic replay check");
    const TacticalWorldStepResult step_b = chained_world.StepWorld(
        chained_session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 32U},
        {0.0F, 1.0F, 0.0F}, false);
    Check(step_a == step_b,
        "single-player StepWorld replay remains bit-exact after checkpoint restore");
}

void TestWave52NonSandboxThrowablesBounceSplashAndCheckpoint()
{
    using omega::app::NonSandboxThrowableStepResult;
    using omega::gameplay::ProjectileHandle;

    const std::array<SpatialMeshIR, 1U> meshes{MakeArenaSpatialMesh(false, false)};
    auto make_world = [&](TacticalMissionWorld& w, TacticalGameplaySession& s) {
        w.BuildCollisionFromSpatialMeshes(meshes);
        w.ConfigureDefaultMissionGraph(
            {0.0F, 0.0F, kMissionPlayerColliderRadius},
            {0.0F, 80.0F, kMissionPlayerColliderRadius});
        // NPC stationary at y=22m (40 HP): inside bounce Impact noise radius and fuse detonation splash!
        w.AddPatrolNpc(
            {0.0F, 22.0F, kMissionPlayerColliderRadius},
            {0.0F, 22.0F, kMissionPlayerColliderRadius}, 40.0F);
        s.Initialize({0.0F, 0.0F, kMissionPlayerColliderRadius});
        // Complete Infiltrate so Neutralize (EliminateGroup) is Active when detonation lands.
        Check(w.SyncSharedObjectiveMask(s, 0x1U) == 1U,
            "pre-complete Infiltrate objective so Neutralize is Active");
    };

    TacticalMissionWorld world;
    TacticalGameplaySession session;
    make_world(world, session);

    // 1. Spawn throwable on throw_pressed == true and verify launch params + active count.
    const NonSandboxThrowableStepResult throw_step =
        world.StepThrowables(session, 0.05F, true, {0.0F, 1.0F, 0.0F});
    Check(throw_step.spawned && world.throwables_spawned() == 1U &&
              world.active_throwable_count() == 1U &&
              std::fabs(throw_step.fuse_seconds - 1.25F) <= 1.0e-5F &&
              std::fabs(throw_step.launch_velocity.y - 18.0F) <= 1.0e-4F,
        "StepThrowables spawns arcing throwable and tracks active count");

    const TacticalWorldSnapshot midflight_snap = world.CaptureCheckpoint(session);

    // 2. Step until bounce + fuse detonation; verify bounce distraction noise and splash kill.
    bool saw_bounce_alert = false;
    bool saw_detonation_kill = false;
    for (int i = 0; i < 30; ++i)
    {
        const NonSandboxThrowableStepResult step =
            world.StepThrowables(session, 0.05F, false, {0.0F, 1.0F, 0.0F});
        if (step.bounce_count > 0U && world.npcs()[0U].ai.state == NpcState::Alerted &&
            world.npcs()[0U].ai.has_last_seen)
        {
            saw_bounce_alert = true;
        }
        if (step.detonation_count > 0U && step.splash_npc_neutralized == 1U &&
            step.hit_npc_count == 1U && step.hit_npcs[0U].neutralized)
        {
            saw_detonation_kill = true;
            break;
        }
    }
    Check(saw_bounce_alert && world.throwable_bounces() >= 1U,
        "throwable bounce emits Impact noise stimulus alerting nearby patrolling NPC");
    Check(saw_detonation_kill && world.throwable_detonations() == 1U &&
              world.throwable_splash_hits() == 1U && world.active_throwable_count() == 0U &&
              world.live_npc_count() == 0U && world.npcs_neutralized() == 1U &&
              (world.active_checkpoint_mask() & 0x3U) == 0x3U,
        "throwable detonation applies BVH-occluded splash kill and advances EliminateGroup objective");

    // 3. RestoreCheckpoint clears mid-flight projectiles and restores live NPC cleanly.
    Check(world.RestoreCheckpoint(session, midflight_snap) &&
              world.active_throwable_count() == 0U &&
              world.live_npc_count() == 1U && !world.npcs()[0U].defeated,
        "RestoreCheckpoint clears active throwables and restores pre-detonation NPC state");

    // 4. SpawnRemoteThrowable is visual/audio-only (0 damage, 0 splash, does not inflate local counters).
    const std::optional<ProjectileHandle> remote_proj = world.SpawnRemoteThrowable(
        {0.0F, 22.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, 0.15F, 101U);
    Check(remote_proj.has_value() && world.active_throwable_count() == 1U &&
              world.throwables_spawned() == 1U,
        "SpawnRemoteThrowable spawns remote projectile without incrementing local throwables_spawned");
    bool remote_detonated = false;
    for (int i = 0; i < 6; ++i)
    {
        const NonSandboxThrowableStepResult step =
            world.StepThrowables(session, 0.05F, false, {0.0F, 1.0F, 0.0F});
        if (step.detonation_count > 0U)
        {
            remote_detonated = true;
            Check(step.splash_npc_hits == 0U && step.splash_npc_neutralized == 0U,
                "remote throwable detonation deals zero splash damage");
            break;
        }
    }
    Check(remote_detonated && world.active_throwable_count() == 0U &&
              world.live_npc_count() == 1U && world.throwable_detonations() == 1U,
        "remote throwable detonates cleanly leaving local NPCs and local detonation counters untouched");

    // 5. Bit-exact deterministic replay across two identical worlds stepping StepWorld + StepThrowables.
    TacticalMissionWorld world_a;
    TacticalGameplaySession session_a;
    make_world(world_a, session_a);

    TacticalMissionWorld world_b;
    TacticalGameplaySession session_b;
    make_world(world_b, session_b);

    bool replay_match = true;
    for (int i = 0; i < 30; ++i)
    {
        const TacticalWorldStepResult w_a = world_a.StepWorld(
            session_a, TacticalStepInput{.step_ms = 50U}, {0.0F, 1.0F, 0.0F}, false);
        const NonSandboxThrowableStepResult t_a =
            world_a.StepThrowables(session_a, 0.05F, i == 0, {0.0F, 1.0F, 0.0F});

        const TacticalWorldStepResult w_b = world_b.StepWorld(
            session_b, TacticalStepInput{.step_ms = 50U}, {0.0F, 1.0F, 0.0F}, false);
        const NonSandboxThrowableStepResult t_b =
            world_b.StepThrowables(session_b, 0.05F, i == 0, {0.0F, 1.0F, 0.0F});

        if (!(w_a == w_b) || !(t_a == t_b))
        {
            replay_match = false;
            break;
        }
    }
    Check(replay_match &&
              world_a.CaptureCheckpoint(session_a) == world_b.CaptureCheckpoint(session_b),
        "StepWorld + StepThrowables replay is bit-exact across identical worlds");
}

void TestWave60DownhillGroundContactRetentionJumpDropAndCheckpointReplay()
{
    // Build a synthetic Z-up .COL mesh:
    //   - Entry flat deck: y in [-10, 0], z = 10.0
    //   - Shallow downhill ramp: y in [0, 40], z descends linearly 10.0 -> 4.0 (slope = 0.15, ~8.5 deg)
    //   - Cliff drop at y = 40 onto lower floor at z = -20.0 (24.0-unit drop)
    SpatialMeshIR ramp_mesh{};
    AppendQuadToSpatialMesh(
        ramp_mesh,
        {.x = -20.0F, .y = -10.0F, .z = 10.0F},
        {.x = 20.0F, .y = -10.0F, .z = 10.0F},
        {.x = 20.0F, .y = 0.0F, .z = 10.0F},
        {.x = -20.0F, .y = 0.0F, .z = 10.0F});
    AppendQuadToSpatialMesh(
        ramp_mesh,
        {.x = -20.0F, .y = 0.0F, .z = 10.0F},
        {.x = 20.0F, .y = 0.0F, .z = 10.0F},
        {.x = 20.0F, .y = 40.0F, .z = 4.0F},
        {.x = -20.0F, .y = 40.0F, .z = 4.0F});
    AppendQuadToSpatialMesh(
        ramp_mesh,
        {.x = -20.0F, .y = 40.0F, .z = -20.0F},
        {.x = 20.0F, .y = 40.0F, .z = -20.0F},
        {.x = 20.0F, .y = 90.0F, .z = -20.0F},
        {.x = -20.0F, .y = 90.0F, .z = -20.0F});
    const std::array<SpatialMeshIR, 1U> meshes{ramp_mesh};

    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(meshes);

    TacticalGameplaySession session;
    session.Initialize({0.0F, -2.0F, 10.0F + kMissionPlayerColliderRadius});

    // 1. Settle on entry flat deck.
    for (int i = 0; i < 3; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false));
    }
    Check(session.character.grounded &&
              std::fabs(session.character.position.z - (10.0F + kMissionPlayerColliderRadius)) <=
                  0.05F,
        "Wave 60 downhill setup settles grounded on entry flat deck");

    // 2. Walk onto the shallow downhill ramp for 20 steps (16ms each) -> stays grounded every step.
    bool entry_ramp_all_grounded = true;
    for (int i = 0; i < 20; ++i)
    {
        const TacticalWorldStepResult step_res = world.StepWorld(
            session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 16U},
            {0.0F, 1.0F, 0.0F}, false);
        if (!session.character.grounded || !step_res.player_stepped_on_ground)
        {
            entry_ramp_all_grounded = false;
            break;
        }
    }
    Check(entry_ramp_all_grounded && session.character.position.y > 8.0F &&
              session.character.position.z < 10.0F + kMissionPlayerColliderRadius - 1.0F,
        "Wave 60 walking onto shallow downhill ramp retains ground contact on every 16ms step");

    // 3. Mid-ramp checkpoint save/restore replays 25 further downhill steps bit-identically.
    const TacticalWorldSnapshot mid_ramp_chk = world.CaptureCheckpoint(session);
    auto run_downhill_segment =
        [&](std::vector<TacticalWorldStepResult>& out, bool& all_grounded) -> TacticalWorldSnapshot
    {
        out.clear();
        out.reserve(25U);
        all_grounded = true;
        for (int i = 0; i < 25; ++i)
        {
            const TacticalWorldStepResult res = world.StepWorld(
                session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 16U},
                {0.0F, 1.0F, 0.0F}, false);
            out.push_back(res);
            if (!session.character.grounded || !res.player_stepped_on_ground)
                all_grounded = false;
        }
        return world.CaptureCheckpoint(session);
    };

    std::vector<TacticalWorldStepResult> run_a;
    bool run_a_grounded = false;
    const TacticalWorldSnapshot snap_a = run_downhill_segment(run_a, run_a_grounded);
    const float ramp_y_after_a = session.character.position.y;
    const float expected_surface_z = 10.0F - 0.15F * ramp_y_after_a;
    const float expected_center_z =
        expected_surface_z + kMissionPlayerColliderRadius * std::hypot(1.0F, 0.15F);
    Check(run_a_grounded && ramp_y_after_a > 24.0F && ramp_y_after_a < 38.0F &&
              std::fabs(session.character.position.z - expected_center_z) <= 0.12F,
        "Wave 60 25-step downhill ramp walk stays grounded and tracks sloped surface height");

    Check(world.RestoreCheckpoint(session, mid_ramp_chk),
        "Wave 60 RestoreCheckpoint restores mid-ramp state");
    std::vector<TacticalWorldStepResult> run_b;
    bool run_b_grounded = false;
    const TacticalWorldSnapshot snap_b = run_downhill_segment(run_b, run_b_grounded);
    Check(run_b_grounded && run_a == run_b && snap_a == snap_b,
        "Wave 60 downhill ramp walk replays bit-identically across checkpoint save/restore");

    // 4. Larger multi-substep (50ms) downhill walk also preserves ground contact every step.
    Check(world.RestoreCheckpoint(session, mid_ramp_chk),
        "Wave 60 RestoreCheckpoint restores mid-ramp state for 50ms substep check");
    bool substep_all_grounded = true;
    for (int i = 0; i < 10; ++i)
    {
        const TacticalWorldStepResult res = world.StepWorld(
            session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 50U},
            {0.0F, 1.0F, 0.0F}, false);
        if (!session.character.grounded || !res.player_stepped_on_ground)
        {
            substep_all_grounded = false;
            break;
        }
    }
    Check(substep_all_grounded && session.character.position.y > 28.0F &&
              session.character.position.y < 39.0F,
        "Wave 60 multi-substep 50ms downhill ramp walk retains ground contact on every step");

    // 5. Pressing Jump mid-ramp still launches airborne cleanly.
    Check(world.RestoreCheckpoint(session, mid_ramp_chk),
        "Wave 60 RestoreCheckpoint restores mid-ramp state for jump check");
    const TacticalWorldStepResult jump_res = world.StepWorld(
        session,
        TacticalStepInput{.move_forward = 1.0F, .jump_pressed = true, .step_ms = 16U},
        {0.0F, 1.0F, 0.0F}, false);
    Check(!session.character.grounded && !jump_res.player_stepped_on_ground &&
              session.character.velocity.z > 0.0F,
        "Wave 60 pressing Jump on shallow downhill ramp still launches airborne cleanly");

    // 6. Walking off the steep cliff drop at y = 40.0 still becomes airborne cleanly.
    Check(world.RestoreCheckpoint(session, snap_a),
        "Wave 60 RestoreCheckpoint restores near-ledge state for cliff drop check");
    bool saw_cliff_airborne = false;
    for (int i = 0; i < 40; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 16U},
            {0.0F, 1.0F, 0.0F}, false));
        if (session.character.position.y > 41.0F && !session.character.grounded &&
            session.character.velocity.z < 0.0F)
        {
            saw_cliff_airborne = true;
            break;
        }
    }
    Check(saw_cliff_airborne,
        "Wave 60 stepping off steep cliff drop past ramp edge becomes airborne cleanly");
}

void TestWave62PopNpcZUpFloorSnapGroundingAndCheckpointParity()
{
    // 1. Z-up .COL floor at z = 0.0F plus raised patrol deck at z = 2.0F.
    SpatialMeshIR z_up_mesh{};
    AppendQuadToSpatialMesh(
        z_up_mesh,
        {.x = -40.0F, .y = -20.0F, .z = 0.0F},
        {.x = 40.0F, .y = -20.0F, .z = 0.0F},
        {.x = 40.0F, .y = 40.0F, .z = 0.0F},
        {.x = -40.0F, .y = 40.0F, .z = 0.0F});
    AppendQuadToSpatialMesh(
        z_up_mesh,
        {.x = 10.0F, .y = 40.0F, .z = 2.0F},
        {.x = 40.0F, .y = 40.0F, .z = 2.0F},
        {.x = 40.0F, .y = 80.0F, .z = 2.0F},
        {.x = 10.0F, .y = 80.0F, .z = 2.0F});
    const std::array<SpatialMeshIR, 1U> z_up_meshes{z_up_mesh};

    omega::retail::PopGameObjectsIR pop{};
    omega::retail::PopPlayerSpawn plr{};
    plr.id = 1U;
    plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    pop.player_spawns.push_back(plr);
    pop.plr_section_count = 1U;

    // Linked NOD: waypoints authored at floor surface height (z = 0.0F -> z = 2.0F).
    pop.nav_nodes.push_back(omega::retail::PopNavNode{
        .id = 10U,
        .position = Float3IR{.x = 18.0F, .y = 24.0F, .z = 0.0F},
        .links = {omega::retail::PopNavLink{.neighbor = 1U, .weight = 1U}},
    });
    pop.nav_nodes.push_back(omega::retail::PopNavNode{
        .id = 11U,
        .position = Float3IR{.x = 18.0F, .y = 52.0F, .z = 2.0F},
        .links = {omega::retail::PopNavLink{.neighbor = 0U, .weight = 1U}},
    });
    pop.nav_node_count = 2U;

    // NPC 0 authored at z = 0.0F (linked to raised NOD: 11 at z = 2.0F).
    pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
        .id = 100U,
        .model = "arctic_guard.skl",
        .position = Float3IR{.x = 18.0F, .y = 24.0F, .z = 0.0F},
    });
    pop.npc_section_count = 1U;

    TacticalMissionWorld world;
    TacticalGameplaySession session;
    world.InitializeFromPop(pop, z_up_meshes, Float3IR{}, session);

    Check(world.npcs().size() == 1U,
        "Wave 62 InitializeFromPop populates floor-authored linked Z-up NPC");
    if (world.npcs().size() == 1U)
    {
        const auto& npc0 = world.npcs()[0U];
        const float npc0_feet_z = npc0.character.position.z - kMissionPlayerColliderRadius;
        Check(std::fabs(npc0.character.position.z - kMissionPlayerColliderRadius) <= 1.0e-4F &&
                  std::fabs(npc0_feet_z) <= 1.0e-4F &&
                  std::fabs(npc0.patrol_a[2] - kMissionPlayerColliderRadius) <= 1.0e-4F &&
                  std::fabs(npc0.patrol_b[2] - (2.0F + kMissionPlayerColliderRadius)) <= 1.0e-4F,
            "Wave 62 Z-up .POP NPC: authored at floor height spawns at z=1.6F (feet flush at z=0) and snaps raised patrol_end to z=3.6F");
    }

    // Unlinked Z-up .POP NPC (empty nav_nodes -> default y + 8.0F patrol) also snaps both endpoints.
    {
        omega::retail::PopGameObjectsIR unlinked_pop{};
        unlinked_pop.player_spawns.push_back(plr);
        unlinked_pop.plr_section_count = 1U;
        unlinked_pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
            .id = 101U,
            .model = "arctic_scout.skl",
            .position = Float3IR{.x = -24.0F, .y = 18.0F, .z = 0.0F},
        });
        unlinked_pop.npc_section_count = 1U;

        TacticalMissionWorld unlinked_world;
        TacticalGameplaySession unlinked_session;
        unlinked_world.InitializeFromPop(unlinked_pop, z_up_meshes, Float3IR{}, unlinked_session);
        Check(unlinked_world.npcs().size() == 1U,
            "Wave 62 unlinked Z-up .POP populates 1 NPC");
        if (unlinked_world.npcs().size() == 1U)
        {
            const auto& npc1 = unlinked_world.npcs()[0U];
            const float npc1_feet_z = npc1.character.position.z - kMissionPlayerColliderRadius;
            Check(std::fabs(npc1.character.position.z - kMissionPlayerColliderRadius) <= 1.0e-4F &&
                      std::fabs(npc1_feet_z) <= 1.0e-4F &&
                      std::fabs(npc1.patrol_a[2] - kMissionPlayerColliderRadius) <= 1.0e-4F &&
                      std::fabs(npc1.patrol_b[2] - kMissionPlayerColliderRadius) <= 1.0e-4F,
                "Wave 62 unlinked Z-up .POP NPC: snaps both start and default patrol_end to floor_z + 1.6F");
        }
    }

    // 2. Mid-patrol checkpoint save/restore replays 20 steps bit-identically.
    for (int i = 0; i < 5; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.step_ms = 50U}, {0.0F, 1.0F, 0.0F}, false));
    }
    Check(world.npcs().size() == 1U &&
              world.npcs()[0U].character.position.z >= kMissionPlayerColliderRadius - 0.05F,
        "Wave 62 floor-snapped NPC stays above Z-up floor during active patrol");

    const TacticalWorldSnapshot mid_patrol_chk = world.CaptureCheckpoint(session);
    auto run_patrol_replay =
        [&](std::vector<TacticalWorldStepResult>& out) -> TacticalWorldSnapshot
    {
        out.clear();
        out.reserve(20U);
        for (int i = 0; i < 20; ++i)
        {
            out.push_back(world.StepWorld(
                session, TacticalStepInput{.step_ms = 50U}, {0.0F, 1.0F, 0.0F}, false));
        }
        return world.CaptureCheckpoint(session);
    };

    std::vector<TacticalWorldStepResult> run_a;
    const TacticalWorldSnapshot snap_a = run_patrol_replay(run_a);
    Check(world.RestoreCheckpoint(session, mid_patrol_chk),
        "Wave 62 RestoreCheckpoint restores mid-patrol NPC floor-snap state");
    std::vector<TacticalWorldStepResult> run_b;
    const TacticalWorldSnapshot snap_b = run_patrol_replay(run_b);
    Check(run_a == run_b && snap_a == snap_b,
        "Wave 62 floor-snapped NPC patrol replays bit-identically across checkpoint restore");

    // 3. Y-up synthetic fixture (XZ floor at y = 0, normal = +Y -> normal.z == 0) stays untouched.
    SpatialMeshIR y_up_mesh{};
    AppendQuadToSpatialMesh(
        y_up_mesh,
        {.x = -50.0F, .y = 0.0F, .z = -50.0F},
        {.x = 50.0F, .y = 0.0F, .z = -50.0F},
        {.x = 50.0F, .y = 0.0F, .z = 50.0F},
        {.x = -50.0F, .y = 0.0F, .z = 50.0F});
    const std::array<SpatialMeshIR, 1U> y_up_meshes{y_up_mesh};

    omega::retail::PopGameObjectsIR y_up_pop{};
    omega::retail::PopPlayerSpawn y_up_plr{};
    y_up_plr.id = 1U;
    y_up_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    y_up_pop.player_spawns.push_back(y_up_plr);
    y_up_pop.plr_section_count = 1U;

    y_up_pop.nav_nodes.push_back(omega::retail::PopNavNode{
        .id = 20U,
        .position = Float3IR{.x = 12.0F, .y = 0.0F, .z = 5.25F},
        .links = {omega::retail::PopNavLink{.neighbor = 1U, .weight = 1U}},
    });
    y_up_pop.nav_nodes.push_back(omega::retail::PopNavNode{
        .id = 21U,
        .position = Float3IR{.x = 12.0F, .y = 0.0F, .z = 14.75F},
        .links = {omega::retail::PopNavLink{.neighbor = 0U, .weight = 1U}},
    });
    y_up_pop.nav_node_count = 2U;

    y_up_pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
        .id = 200U,
        .model = "yup_guard.skl",
        .position = Float3IR{.x = 12.0F, .y = 0.0F, .z = 5.25F},
    });
    y_up_pop.npc_section_count = 1U;

    TacticalMissionWorld y_up_world;
    TacticalGameplaySession y_up_session;
    y_up_world.InitializeFromPop(y_up_pop, y_up_meshes, Float3IR{}, y_up_session);

    Check(y_up_world.npcs().size() == 1U &&
              std::fabs(y_up_world.npcs()[0U].character.position.z - 5.25F) <= 1.0e-5F &&
              std::fabs(y_up_world.npcs()[0U].patrol_a[2] - 5.25F) <= 1.0e-5F &&
              std::fabs(y_up_world.npcs()[0U].patrol_b[2] - 14.75F) <= 1.0e-5F,
        "Wave 62 Y-up synthetic fixture (normal.z == 0) leaves NPC spawn and patrol Z untouched");
}

void TestBuriedNpcSpawnUsesSupportedPatrolFloor()
{
    const auto pop_at = [](float authored_z) {
        omega::retail::PopGameObjectsIR pop{};
        omega::retail::PopPlayerSpawn player{};
        player.id = 1U;
        player.position = {0, 0, 0};
        player.basis_3x3 = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        pop.player_spawns.push_back(player);
        pop.plr_section_count = 1U;
        pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
            .id = 100U, .model = "supported_patrol_guard.skl", .position = {18, 0, authored_z}});
        pop.npc_section_count = 1U;
        pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 10U, .position = {18, 0, 0},
            .links = {omega::retail::PopNavLink{.neighbor = 1U, .weight = 1U}}});
        pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 11U, .position = {28, 10, 0},
            .links = {omega::retail::PopNavLink{.neighbor = 0U, .weight = 1U}}});
        pop.nav_node_count = 2U;
        return pop;
    };
    const auto quad = [](SpatialMeshIR& mesh, float x0, float y0, float x1, float y1, float z) {
        AppendQuadToSpatialMesh(mesh, {x0, y0, z}, {x1, y0, z}, {x1, y1, z}, {x0, y1, z});
    };
    const auto near = [](float actual, float expected) { return std::fabs(actual - expected) <= 1e-4F; };
    SpatialMeshIR floor{};
    quad(floor, -60, -60, 60, 60, 0);
    const std::array<SpatialMeshIR, 1> meshes{floor};
    for (const float authored_z : {-3.8F, 0.0F})
    {
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(pop_at(authored_z), meshes, Float3IR{}, session);
        Check(world.npcs().size() == 1U && world.nav_linked_npc_count() == 1U,
            "a buried NPC retains its distinct authored neighbor within the nav range");
        if (world.npcs().size() != 1U)
            continue;
        const auto& npc = world.npcs()[0];
        Check(near(npc.character.position.x, 18) && near(npc.character.position.y, 0) &&
                  near(npc.character.position.z, kMissionPlayerColliderRadius) &&
                  near(npc.patrol_a[0], 18) && near(npc.patrol_a[1], 0) &&
                  near(npc.patrol_a[2], kMissionPlayerColliderRadius) &&
                  near(npc.patrol_b[0], 28) && near(npc.patrol_b[1], 10) &&
                  near(npc.patrol_b[2], kMissionPlayerColliderRadius),
            "an NPC authored 3.8 units under a broad floor joins its supported patrol with feet on the surface");
    }
    {
        // The lower room lies beyond the normal snap probe and covers only
        // the far side of the test map.
        auto layers = floor;
        quad(layers, -55, -55, -15, -15, -30.0F);
        const std::array<SpatialMeshIR, 1> layered{layers};
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(pop_at(-3.8F), layered, Float3IR{}, session);
        auto saved = world.CaptureCheckpoint(session);
        if (saved.npcs.size() != 1U)
        {
            Check(false, "buried guard fixture loaded");
            return;
        }
        auto& guard = saved.npcs.front();
        guard.character.position.z = -400.0F;
        guard.character.velocity.z = -25.0F;
        guard.health.hitpoints = 61.0F;
        guard.weapon.cooldown_seconds = 0.4F;
        Check(world.RestoreCheckpoint(session, saved) &&
                  near(world.npcs().front().character.position.z, kMissionPlayerColliderRadius) &&
                  world.npcs().front().character.grounded &&
                  near(world.npcs().front().character.velocity.z, 0.0F) &&
                  near(world.npcs().front().health.hitpoints, 61.0F) &&
                  near(world.npcs().front().weapon.cooldown_seconds, 0.4F) &&
                  near(guard.character.position.z, -400.0F),
            "a fallen guard recovers without healing, resetting weapon timers or modifying the input");
        // Just touching the underside is not below the recovery threshold.
        // The next physics step crosses it over a column without a lower floor.
        guard.character.position = {18, 0, -kMissionPlayerColliderRadius};
        guard.character.grounded = false;
        Check(world.RestoreCheckpoint(session, saved) &&
                  world.npcs().front().character.position == guard.character.position,
            "a guard at the boundary is not prematurely moved");
        static_cast<void>(world.StepWorld(session, {.step_ms = 16U}, {1, 0, 0}, false));
        const auto& recovered = world.npcs().front().character;
        Check(recovered.grounded && near(recovered.velocity.z, 0.0F) &&
                  near(recovered.position.z, kMissionPlayerColliderRadius),
            "a live downward step below the repaired floor recovers from the void");

        guard.character.grounded = true;
        guard.character.position = {-25, -25, -30.0F + kMissionPlayerColliderRadius};
        guard.character.velocity = {};
        Check(world.RestoreCheckpoint(session, saved) && world.npcs().front() == guard,
            "a guard standing on an actual lower floor stays in place");
        guard.character.position.z = -12.0F;
        guard.character.grounded = false;
        guard.character.velocity.z = -10.0F;
        Check(world.RestoreCheckpoint(session, saved) && world.npcs().front() == guard,
            "a falling guard with a landing surface below stays airborne");
        guard.character.position = {18, 0, -400};
        guard.health = {.hitpoints = 0, .alive = false};
        guard.defeated = true;
        Check(world.RestoreCheckpoint(session, saved) && world.npcs().front() == guard,
            "recovery does not move or revive a defeated guard");
    }
    {
        auto overhang = floor;
        quad(overhang, 16, -3, 20, 3, 3.8F);
        const std::array<SpatialMeshIR, 1> overhang_meshes{overhang};
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(pop_at(0), overhang_meshes, Float3IR{}, session);
        Check(world.npcs().size() == 1U &&
                  near(world.npcs()[0].character.position.z, kMissionPlayerColliderRadius) &&
                  near(world.npcs()[0].patrol_a[2], kMissionPlayerColliderRadius) &&
                  near(world.npcs()[0].patrol_b[2], kMissionPlayerColliderRadius),
            "a valid lower floor keeps the guard beneath the overhead deck");
    }
    {
        // Both endpoints missed the ordinary probe and share a supported deck.
        auto buried = pop_at(-4.5F);
        buried.nav_nodes.clear();
        buried.nav_node_count = 0U;
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(buried, meshes, Float3IR{}, session);
        Check(world.npcs().size() == 1U &&
                  near(world.npcs()[0].patrol_a[2], kMissionPlayerColliderRadius) &&
                  near(world.npcs()[0].patrol_b[2], kMissionPlayerColliderRadius),
            "a continuous deck above both patrol points supports the default route");
    }
    {
        // A same-level route starts just outside its deck. The near quarter
        // of the segment lies inside it and has room for the collider.
        SpatialMeshIR edge{};
        quad(edge, -5, -5, 5, 5, 0);
        quad(edge, 18.6F, -8, 48, 34, 0);
        const std::array<SpatialMeshIR, 1> ledge{edge};
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(pop_at(kMissionPlayerColliderRadius), ledge, Float3IR{}, session);
        Check(world.npcs().size() == 1U && near(world.npcs()[0].patrol_a[0], 20.5F) &&
                  near(world.npcs()[0].patrol_a[1], 2.5F) &&
                  near(world.npcs()[0].patrol_a[2], kMissionPlayerColliderRadius) &&
                  near(world.npcs()[0].patrol_b[0], 28.0F),
            "a supported point slightly inward rescues an otherwise unsupported ledge start");
    }
    {
        SpatialMeshIR shelf{};
        quad(shelf, -5, -5, 5, 5, 0); // Supported player start.
        quad(shelf, 25, 7, 31, 13, 0); // Supported linked endpoint.
        quad(shelf, 17.8F, -0.2F, 18.2F, 0.2F, 0); // No capsule-sized support at the NPC.
        const std::array<SpatialMeshIR, 1> shelf_meshes{shelf};
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(pop_at(-3.8F), shelf_meshes, Float3IR{}, session);
        Check(world.npcs().size() == 1U &&
                  near(world.npcs()[0].character.position.z, -3.8F) &&
                  near(world.npcs()[0].patrol_a[2], -3.8F) &&
                  near(world.npcs()[0].patrol_b[2], kMissionPlayerColliderRadius),
            "an isolated overhead shelf too narrow for the collider cannot lift a buried guard");
    }
}

void TestWave63EnclosedClutterAndCoverBoxSpawnAvoidance()
{
    // Large flat Z-up floor [-80, 80] x [-80, 80] at z = 0, plus a 4-walled
    // open-topped rock/foliage clutter cage around (0, 0) at +-1.2m (height 0..3.5m)
    // so +Z headroom and 8-point floor continuity look clean while radial waist/chest
    // rays are blocked on all 8 directions.
    SpatialMeshIR mesh{};
    AppendQuadToSpatialMesh(
        mesh,
        {.x = -80.0F, .y = -80.0F, .z = 0.0F},
        {.x = 80.0F, .y = -80.0F, .z = 0.0F},
        {.x = 80.0F, .y = 80.0F, .z = 0.0F},
        {.x = -80.0F, .y = 80.0F, .z = 0.0F});
    // +X wall (x = 1.2)
    AppendQuadToSpatialMesh(
        mesh,
        {.x = 1.2F, .y = -1.2F, .z = 0.0F},
        {.x = 1.2F, .y = 1.2F, .z = 0.0F},
        {.x = 1.2F, .y = 1.2F, .z = 3.5F},
        {.x = 1.2F, .y = -1.2F, .z = 3.5F});
    // -X wall (x = -1.2)
    AppendQuadToSpatialMesh(
        mesh,
        {.x = -1.2F, .y = 1.2F, .z = 0.0F},
        {.x = -1.2F, .y = -1.2F, .z = 0.0F},
        {.x = -1.2F, .y = -1.2F, .z = 3.5F},
        {.x = -1.2F, .y = 1.2F, .z = 3.5F});
    // +Y wall (y = 1.2)
    AppendQuadToSpatialMesh(
        mesh,
        {.x = 1.2F, .y = 1.2F, .z = 0.0F},
        {.x = -1.2F, .y = 1.2F, .z = 0.0F},
        {.x = -1.2F, .y = 1.2F, .z = 3.5F},
        {.x = 1.2F, .y = 1.2F, .z = 3.5F});
    // -Y wall (y = -1.2)
    AppendQuadToSpatialMesh(
        mesh,
        {.x = -1.2F, .y = -1.2F, .z = 0.0F},
        {.x = 1.2F, .y = -1.2F, .z = 0.0F},
        {.x = 1.2F, .y = -1.2F, .z = 3.5F},
        {.x = -1.2F, .y = -1.2F, .z = 3.5F});
    const std::array<SpatialMeshIR, 1U> meshes{mesh};

    // 1. Enclosed PLR:[0] must NOT prematurely win; open-air PLR:[1] at (30, 0) wins.
    omega::retail::PopGameObjectsIR pop{};
    omega::retail::PopPlayerSpawn enclosed_plr{};
    enclosed_plr.id = 1U;
    enclosed_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.2F};
    enclosed_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    pop.player_spawns.push_back(enclosed_plr);

    omega::retail::PopPlayerSpawn open_plr{};
    open_plr.id = 2U;
    open_plr.position = Float3IR{.x = 30.0F, .y = 0.0F, .z = 0.2F};
    open_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    pop.player_spawns.push_back(open_plr);
    pop.plr_section_count = 2U;

    TacticalMissionWorld world;
    TacticalGameplaySession session;
    world.InitializeFromPop(pop, meshes, Float3IR{}, session);

    Check(std::fabs(session.character.position.x - 30.0F) <= 1.0e-3F &&
              std::fabs(session.character.position.y) <= 1.0e-3F &&
              std::fabs(session.character.position.z - kMissionPlayerColliderRadius) <= 0.05F,
        "Wave 63 skips enclosed clutter PLR:[0] and selects open-air PLR:[1]");

    // Verify checkpoint capture/restore + 10-step replay remains bit-exact.
    const TacticalWorldSnapshot chk = world.CaptureCheckpoint(session);
    auto run_10 = [&](std::vector<TacticalWorldStepResult>& out) -> TacticalWorldSnapshot
    {
        out.clear();
        for (int i = 0; i < 10; ++i)
        {
            out.push_back(world.StepWorld(
                session,
                TacticalStepInput{.move_forward = 1.0F, .step_ms = 32U},
                {0.0F, 1.0F, 0.0F},
                false));
        }
        return world.CaptureCheckpoint(session);
    };
    std::vector<TacticalWorldStepResult> run_a;
    const TacticalWorldSnapshot snap_a = run_10(run_a);
    Check(world.RestoreCheckpoint(session, chk),
        "Wave 63 RestoreCheckpoint succeeds after clutter-avoiding spawn");
    std::vector<TacticalWorldStepResult> run_b;
    const TacticalWorldSnapshot snap_b = run_10(run_b);
    Check(run_a == run_b && snap_a == snap_b,
        "Wave 63 clutter-avoiding spawn preserves bit-exact checkpoint replay");

    // 2. When ALL PLR: candidates are enclosed, fall back to clean open-air NOD: anchor.
    omega::retail::PopGameObjectsIR nod_pop{};
    nod_pop.player_spawns.push_back(enclosed_plr);
    nod_pop.plr_section_count = 1U;
    nod_pop.nav_nodes.push_back(omega::retail::PopNavNode{
        .id = 10U,
        .position = Float3IR{.x = -30.0F, .y = 0.0F, .z = 0.2F},
    });
    nod_pop.nav_node_count = 1U;

    TacticalMissionWorld nod_world;
    TacticalGameplaySession nod_session;
    nod_world.InitializeFromPop(nod_pop, meshes, Float3IR{}, nod_session);
    Check(std::fabs(nod_session.character.position.x - (-30.0F)) <= 1.0e-3F &&
              std::fabs(nod_session.character.position.y) <= 1.0e-3F &&
              std::fabs(nod_session.character.position.z - kMissionPlayerColliderRadius) <= 0.05F,
        "Wave 63 falls back from enclosed single PLR: to open-air NOD: anchor");

    // 3. INL: cover-box overlap penalizes PLR:[0] embedded in prop box in favor of open PLR:[1].
    SpatialMeshIR open_floor_mesh{};
    AppendQuadToSpatialMesh(
        open_floor_mesh,
        {.x = -80.0F, .y = -80.0F, .z = 0.0F},
        {.x = 80.0F, .y = -80.0F, .z = 0.0F},
        {.x = 80.0F, .y = 80.0F, .z = 0.0F},
        {.x = -80.0F, .y = 80.0F, .z = 0.0F});
    const std::array<SpatialMeshIR, 1U> open_meshes{open_floor_mesh};

    omega::retail::PopGameObjectsIR box_pop{};
    omega::retail::PopPlayerSpawn box_plr{};
    box_plr.id = 3U;
    box_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.2F};
    box_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    box_pop.player_spawns.push_back(box_plr);

    omega::retail::PopPlayerSpawn clear_plr{};
    clear_plr.id = 4U;
    clear_plr.position = Float3IR{.x = 0.0F, .y = 30.0F, .z = 0.2F};
    clear_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    box_pop.player_spawns.push_back(clear_plr);
    box_pop.plr_section_count = 2U;

    omega::retail::PopInstanceLink cover_inl{};
    cover_inl.id = 50U;
    cover_inl.aabb_min = Float3IR{.x = -1.0F, .y = -1.0F, .z = 0.0F};
    cover_inl.aabb_max = Float3IR{.x = 1.0F, .y = 1.0F, .z = 2.0F};
    cover_inl.position = cover_inl.aabb_max;
    box_pop.instance_links.push_back(cover_inl);

    TacticalMissionWorld box_world;
    TacticalGameplaySession box_session;
    box_world.InitializeFromPop(box_pop, open_meshes, Float3IR{}, box_session);
    Check(box_world.pop_cover_box_count() == 1U &&
              std::fabs(box_session.character.position.x) <= 1.0e-3F &&
              std::fabs(box_session.character.position.y - 30.0F) <= 1.0e-3F &&
              std::fabs(box_session.character.position.z - kMissionPlayerColliderRadius) <= 0.05F,
        "Wave 63 penalizes PLR: overlapping INL: cover box and picks open-air PLR:[1]");
}

void TestWave64JumpLandNpcFloorOverhangThrowableBounceAndCoverBreak()
{
    // 1. Jump / land / landing_speed transient events + bit-exact checkpoint replay.
    const std::array<SpatialMeshIR, 1U> floor_meshes{MakeArenaSpatialMesh(false, false)};
    TacticalMissionWorld jump_world;
    jump_world.BuildCollisionFromSpatialMeshes(floor_meshes);
    TacticalGameplaySession jump_session;
    jump_session.Initialize({0.0F, 0.0F, kMissionPlayerColliderRadius});

    // Crouching blocks jump.
    const TacticalWorldStepResult crouch_jump = jump_world.StepWorld(
        jump_session,
        TacticalStepInput{.jump_pressed = true, .crouch_held = true, .step_ms = 32U},
        {0.0F, 1.0F, 0.0F},
        false);
    Check(!crouch_jump.player_jumped && !crouch_jump.player_landed &&
              crouch_jump.player_landing_speed == 0.0F,
        "Wave 64 crouching suppresses player_jumped");

    const TacticalWorldSnapshot pre_jump_chk = jump_world.CaptureCheckpoint(jump_session);
    auto run_jump_arc = [&](std::vector<TacticalWorldStepResult>& out,
                            bool& saw_jump,
                            bool& saw_land,
                            float& land_speed) -> TacticalWorldSnapshot
    {
        out.clear();
        saw_jump = false;
        saw_land = false;
        land_speed = 0.0F;
        for (int i = 0; i < 40; ++i)
        {
            const TacticalWorldStepResult r = jump_world.StepWorld(
                jump_session,
                TacticalStepInput{.jump_pressed = (i == 0), .step_ms = 32U},
                {0.0F, 1.0F, 0.0F},
                false);
            if (r.player_jumped)
                saw_jump = true;
            if (r.player_landed)
            {
                saw_land = true;
                land_speed = r.player_landing_speed;
            }
            out.push_back(r);
        }
        return jump_world.CaptureCheckpoint(jump_session);
    };

    std::vector<TacticalWorldStepResult> jump_run_a;
    bool saw_jump_a = false;
    bool saw_land_a = false;
    float land_speed_a = 0.0F;
    const TacticalWorldSnapshot jump_snap_a =
        run_jump_arc(jump_run_a, saw_jump_a, saw_land_a, land_speed_a);
    Check(saw_jump_a && saw_land_a && std::isfinite(land_speed_a) && land_speed_a > 5.0F,
        "Wave 64 jump/land sets player_jumped, player_landed, and positive player_landing_speed");

    Check(jump_world.RestoreCheckpoint(jump_session, pre_jump_chk),
        "Wave 64 RestoreCheckpoint succeeds before jump arc replay");
    std::vector<TacticalWorldStepResult> jump_run_b;
    bool saw_jump_b = false;
    bool saw_land_b = false;
    float land_speed_b = 0.0F;
    const TacticalWorldSnapshot jump_snap_b =
        run_jump_arc(jump_run_b, saw_jump_b, saw_land_b, land_speed_b);
    Check(jump_run_a == jump_run_b && jump_snap_a == jump_snap_b,
        "Wave 64 jump/land transient fields replay bit-identically across checkpoint restore");

    // 2. SnapNpcFloorZ skips steep angled overhang and retries under downward horizontal arch.
    SpatialMeshIR overhang_mesh{};
    AppendQuadToSpatialMesh(
        overhang_mesh,
        {.x = -60.0F, .y = -60.0F, .z = 0.0F},
        {.x = 60.0F, .y = -60.0F, .z = 0.0F},
        {.x = 60.0F, .y = 60.0F, .z = 0.0F},
        {.x = -60.0F, .y = 60.0F, .z = 0.0F});
    // Steep angled beam above (12, 0, 0) at z in [1.0, 2.8] (normal.z ~ 0.24 < 0.55).
    AppendQuadToSpatialMesh(
        overhang_mesh,
        {.x = 11.5F, .y = -2.0F, .z = 1.0F},
        {.x = 12.5F, .y = -2.0F, .z = 2.8F},
        {.x = 12.5F, .y = 2.0F, .z = 2.8F},
        {.x = 11.5F, .y = 2.0F, .z = 1.0F});
    // Downward-facing horizontal arch above (24, 0, 0) at z = 2.0 (normal.z == -1.0).
    AppendQuadToSpatialMesh(
        overhang_mesh,
        {.x = 22.0F, .y = 2.0F, .z = 2.0F},
        {.x = 26.0F, .y = 2.0F, .z = 2.0F},
        {.x = 26.0F, .y = -2.0F, .z = 2.0F},
        {.x = 22.0F, .y = -2.0F, .z = 2.0F});
    const std::array<SpatialMeshIR, 1U> overhang_meshes{overhang_mesh};

    omega::retail::PopGameObjectsIR overhang_pop{};
    omega::retail::PopPlayerSpawn o_plr{};
    o_plr.id = 1U;
    o_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.2F};
    overhang_pop.player_spawns.push_back(o_plr);
    overhang_pop.plr_section_count = 1U;
    overhang_pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
        .id = 10U,
        .model = "steep_overhang_guard.skl",
        .position = Float3IR{.x = 12.0F, .y = 0.0F, .z = 0.0F},
    });
    overhang_pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
        .id = 11U,
        .model = "arch_guard.skl",
        .position = Float3IR{.x = 24.0F, .y = 0.0F, .z = 0.0F},
    });
    overhang_pop.npc_section_count = 2U;

    TacticalMissionWorld overhang_world;
    TacticalGameplaySession overhang_session;
    overhang_world.InitializeFromPop(overhang_pop, overhang_meshes, Float3IR{}, overhang_session);
    Check(overhang_world.npcs().size() == 2U &&
              std::fabs(overhang_world.npcs()[0U].character.position.z -
                        kMissionPlayerColliderRadius) <= 0.05F &&
              std::fabs(overhang_world.npcs()[1U].character.position.z -
                        kMissionPlayerColliderRadius) <= 0.05F,
        "Wave 64 SnapNpcFloorZ ignores steep overhang and retries under horizontal arch");

    // 3. Throwable bounce reports last_bounce_pos and sets alerted_npc on patrolling NPC.
    TacticalMissionWorld throw_world;
    throw_world.BuildCollisionFromSpatialMeshes(floor_meshes);
    throw_world.AddPatrolNpc({14.0F, 0.0F, kMissionPlayerColliderRadius},
        {18.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);
    TacticalGameplaySession throw_session;
    throw_session.Initialize({0.0F, 0.0F, kMissionPlayerColliderRadius});

    bool saw_bounce_pos = false;
    bool saw_throw_alert = false;
    for (int i = 0; i < 40; ++i)
    {
        const omega::app::NonSandboxThrowableStepResult tr = throw_world.StepThrowables(
            throw_session, 0.05F, (i == 0), {1.0F, 0.0F, 0.0F});
        if (tr.bounce_count > 0U && tr.last_bounce_pos.has_value() &&
            std::isfinite(tr.last_bounce_pos->x) && std::isfinite(tr.last_bounce_pos->y) &&
            std::isfinite(tr.last_bounce_pos->z))
        {
            saw_bounce_pos = true;
        }
        if (tr.alerted_npc)
            saw_throw_alert = true;
    }
    Check(saw_bounce_pos && saw_throw_alert,
        "Wave 64 throwable bounce reports finite last_bounce_pos and alerted_npc");

    // 4. AI close-quarters cover break (< 2.2F) when player approaches front of cover box.
    omega::retail::PopGameObjectsIR cqb_pop{};
    omega::retail::PopPlayerSpawn cqb_plr{};
    cqb_plr.id = 1U;
    cqb_plr.position = Float3IR{.x = 22.0F, .y = 0.0F, .z = 2.0F};
    cqb_pop.player_spawns.push_back(cqb_plr);
    cqb_pop.plr_section_count = 1U;
    omega::retail::PopInstanceLink cqb_box{};
    cqb_box.id = 30U;
    cqb_box.aabb_min = Float3IR{.x = 10.0F, .y = -2.5F, .z = 0.0F};
    cqb_box.aabb_max = Float3IR{.x = 12.0F, .y = 2.5F, .z = 1.6F};
    cqb_box.position = cqb_box.aabb_max;
    cqb_pop.instance_links.push_back(cqb_box);
    cqb_pop.inl_section_count = 1U;

    TacticalMissionWorld cqb_world;
    TacticalGameplaySession cqb_session;
    cqb_world.InitializeFromPop(cqb_pop, floor_meshes, Float3IR{}, cqb_session);
    cqb_world.ClearNpcs();
    cqb_world.AddPatrolNpc({4.0F, 0.0F, kMissionPlayerColliderRadius},
        {5.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);

    bool cqb_in_cover = false;
    for (int i = 0; i < 16; ++i)
    {
        static_cast<void>(cqb_world.StepWorld(
            cqb_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false));
        if (cqb_world.npcs()[0U].in_cover)
        {
            cqb_in_cover = true;
            break;
        }
    }
    Check(cqb_in_cover, "Wave 64 CQB setup: NPC enters cover on opposite side of box");
    // Rush straight up to front face (x = 13.5 -> dist 1.5 < 2.2F, NOT flanked).
    cqb_session.character.position = {.x = 13.5F, .y = 0.0F, .z = kMissionPlayerColliderRadius};
    static_cast<void>(cqb_world.StepWorld(
        cqb_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false));
    Check(!cqb_world.npcs()[0U].in_cover && cqb_world.npcs()[0U].cover_box_index == -1,
        "Wave 64 NPC breaks cover at close quarters (< 2.2F) even from front face");

    // 5. AI npc_re_alerted fires on second Patrol -> Alerted/Chasing transition.
    const std::array<SpatialMeshIR, 1U> wall_meshes{MakeArenaSpatialMesh(true, false)};
    TacticalMissionWorld realert_world;
    realert_world.BuildCollisionFromSpatialMeshes(wall_meshes);
    realert_world.AddPatrolNpc({45.0F, 24.0F, kMissionPlayerColliderRadius},
        {35.0F, 24.0F, kMissionPlayerColliderRadius}, 100.0F);
    TacticalGameplaySession realert_session;
    realert_session.Initialize({30.0F, 24.0F, kMissionPlayerColliderRadius});

    const TacticalWorldStepResult first_spot = realert_world.StepWorld(
        realert_session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false);
    Check(first_spot.npc_alerted && !first_spot.npc_re_alerted,
        "Wave 64 first detection sets npc_alerted and leaves npc_re_alerted false");

    // Hide behind solid wall (x=25) until NPC cools down to Patrol.
    realert_session.character.position = {.x = 10.0F, .y = 0.0F, .z = kMissionPlayerColliderRadius};
    bool cooled_to_patrol = false;
    for (int i = 0; i < 160; ++i)
    {
        static_cast<void>(realert_world.StepWorld(
            realert_session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false));
        if (realert_world.npcs()[0U].ai.state == NpcState::Patrol)
        {
            cooled_to_patrol = true;
            break;
        }
    }
    Check(cooled_to_patrol, "Wave 64 NPC returns to Patrol after losing LOS behind wall");

    // Step back into direct LOS right in front of the NPC's current facing -> npc_re_alerted fires.
    const auto& cooled_npc = realert_world.npcs()[0U];
    realert_session.character.position = {
        .x = cooled_npc.character.position.x + cooled_npc.facing.x * 8.0F,
        .y = cooled_npc.character.position.y + cooled_npc.facing.y * 8.0F,
        .z = kMissionPlayerColliderRadius,
    };
    bool saw_re_alert = false;
    bool saw_duplicate_first_alert = false;
    for (int i = 0; i < 20; ++i)
    {
        const TacticalWorldStepResult r = realert_world.StepWorld(
            realert_session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false);
        if (r.npc_alerted)
            saw_duplicate_first_alert = true;
        if (r.npc_re_alerted)
        {
            saw_re_alert = true;
            break;
        }
    }
    Check(saw_re_alert && !saw_duplicate_first_alert,
        "Wave 64 re-detection after Patrol cooldown sets npc_re_alerted without re-firing npc_alerted");
}

void TestShortGuardPatrolAndSparseFalls()
{
    const std::array<SpatialMeshIR, 1> floor{MakeArenaSpatialMesh(false, false)};
    constexpr float radius = kMissionPlayerColliderRadius;
    for (const float span : {3.0F, 8.0F, 10.5F, 40.0F})
    {
        TacticalMissionWorld world;
        world.BuildCollisionFromSpatialMeshes(floor);
        world.AddPatrolNpc({0, 0, radius}, {span, 0, radius}, 100.0F);
        TacticalGameplaySession session;
        session.Initialize({-150, 150, radius});
        const auto start = world.CaptureCheckpoint(session);
        const auto run = [&] {
            int turns = 0;
            float furthest = 0.0F;
            bool bounded = true;
            for (int i = 0; i < 240; ++i)
            {
                const auto facing = world.npcs().front().facing.x;
                static_cast<void>(world.StepWorld(session, {.step_ms = 16U}, {0, 1, 0}, false));
                const auto& guard = world.npcs().front();
                if (guard.facing.x * facing < 0.0F)
                    ++turns;
                const float x = guard.character.position.x;
                furthest = std::max(furthest, x);
                bounded = bounded && x >= -0.001F && x <= span + 0.001F;
                if (span == 40.0F && i == 0)
                    Check(std::fabs(x - 0.384F) < 0.001F, "long patrol keeps its existing pace");
            }
            Check(bounded && furthest >= span * 0.8F && turns >= 1 && turns <= 4,
                "short patrol traverses the route without reversing every few ticks");
            return world.CaptureCheckpoint(session);
        };
        const auto finished = run();
        Check(world.RestoreCheckpoint(session, start) && run() == finished,
            "patrol motion replays from the original checkpoint");
    }

    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(floor);
    world.AddPatrolNpc({0, 0, radius}, {0, 0, radius}, 100.0F);
    TacticalGameplaySession session;
    session.Initialize({-150, 150, radius});
    auto saved = world.CaptureCheckpoint(session);
    auto& guard = saved.npcs.front();
    guard.character.position = {5, 0, 36};
    guard.character.grounded = false;
    guard.health.hitpoints = 61.0F;
    Check(world.RestoreCheckpoint(session, saved), "restore ordinary guard over a lower floor");
    const auto step = [&](std::uint32_t ms) {
        static_cast<void>(world.StepWorld(session, {.step_ms = ms}, {0, 1, 0}, false));
    };
    step(16U);
    const auto& live = world.npcs().front().character;
    Check(!live.grounded && live.position.z < 36.0F && live.velocity.z < 0.0F,
        "an ordinary guard does not hover during an empty local query");
    for (int i = 0; i < 120; ++i)
        step(16U);
    Check(live.grounded && std::fabs(live.position.z - radius) < 0.001F,
        "guard falls across a sparse gap and lands on a real floor");
    guard.character.position = {30, 0, 30};
    guard.character.velocity.z = -1000.0F;
    Check(world.RestoreCheckpoint(session, saved), "restore fast guard fall");
    step(250U);
    Check(world.npcs().front().character.grounded &&
              world.npcs().front().character.position.x > 20.0F &&
              std::fabs(world.npcs().front().character.position.z - radius) < 0.001F,
        "fast guard fall hits the lower floor rather than tunneling past it");
    guard.character.position = {200, 0, 3};
    guard.character.velocity.z = -30.0F;
    Check(world.RestoreCheckpoint(session, saved), "restore ordinary guard at an open edge");
    step(250U);
    const auto& recovered = world.npcs().front();
    Check(recovered.character.position == Float3IR{0, 0, radius} &&
              recovered.character.velocity == Float3IR{} && recovered.character.grounded &&
              recovered.health.hitpoints == 61.0F,
        "a live guard below the whole level returns to its supported patrol without healing");
}

void TestPlayerFallAcrossSparseCollision()
{
    SpatialMeshIR mesh{};
    AppendQuadToSpatialMesh(mesh, {-40, -40, 0}, {40, -40, 0}, {40, 40, 0}, {-40, 40, 0});
    const std::array<SpatialMeshIR, 1> decks{mesh};
    TacticalMissionWorld world;
    TacticalGameplaySession session;
    world.InitializeFromPop(omega::retail::PopGameObjectsIR{}, decks, {0, 0, 0}, session);
    const Float3IR spawn{8, 0, kMissionPlayerColliderRadius};
    world.ConfirmPlayerSpawnFloor(spawn);
    world.ConfirmPlayerSpawnFloor({80, 0, 35});
    const auto step = [&](std::uint32_t ms) {
        return world.StepWorld(session, TacticalStepInput{.step_ms = ms}, {0, 1, 0}, false);
    };

    // A local query can be empty between a cliff edge and the lower storey.
    session.character.position = {5, 0, 36};
    session.character.velocity.z = -2.0F;
    session.character.grounded = false;
    const auto falling = step(16U);
    Check(!falling.player_landed && !session.character.grounded &&
              session.character.velocity.z < -2.0F && session.character.position.z < 36.0F,
        "an empty query above a lower deck keeps gravity and airborne state");
    for (int i = 0; i < 120; ++i)
        static_cast<void>(step(16U));
    Check(session.character.grounded && session.character.position.x == 5.0F &&
              std::fabs(session.character.position.z - kMissionPlayerColliderRadius) < 0.001F,
        "a long fall lands on the lower deck without returning to spawn");

    session.character.position = {5, 0, 30};
    session.character.velocity.z = -125.0F;
    session.character.grounded = false;
    const auto landing = step(250U);
    Check(landing.player_landed && session.character.grounded &&
              std::fabs(session.character.position.z - kMissionPlayerColliderRadius) < 0.001F,
        "the player query includes the vertical path of a fast fall");

    // A distant floor inside the sweep is not contact at the start of the tick.
    for (const float vz : {-125.0F, -1000.0F})
    {
        session.character.position = {5, 0, 30};
        session.character.velocity.z = vz;
        session.character.grounded = true;
        const auto restored = world.CaptureCheckpoint(session);
        Check(world.RestoreCheckpoint(session, restored), "restore unsupported jump case");
        const auto drop = world.StepWorld(session,
            TacticalStepInput{.jump_pressed = true, .step_ms = 250U}, {0, 1, 0}, false);
        Check(!drop.player_jumped && drop.player_landed && session.character.grounded &&
                  session.character.position.x == 5.0F &&
                  std::fabs(session.character.position.z - kMissionPlayerColliderRadius) < 0.001F,
            "a restored fast drop cannot jump in air or tunnel through the lower floor");
    }

    // A legacy slot can claim the player is grounded in open air.
    session.character.position = {80, 0, 35};
    session.character.velocity.z = -1.36F;
    session.character.grounded = true;
    const auto slot = world.CaptureCheckpoint(session);
    const auto recover = [&] {
        const auto first = world.StepWorld(session,
            TacticalStepInput{.jump_pressed = true, .step_ms = 16U}, {0, 1, 0}, false);
        Check(!session.character.grounded && !first.player_jumped &&
                  session.character.velocity.z < -1.36F,
            "unsupported saved ground contact cannot launch a jump");
        for (int i = 0; i < 130; ++i)
        {
            const auto result = step(16U);
            if (session.character.grounded)
            {
                Check(result.player_recovered && !result.player_landed &&
                          result.player_travel == std::array<float, 2>{},
                    "void recovery does not emit landing or walking motion");
                break;
            }
        }
        Check(session.character.grounded && session.character.position == spawn &&
                  session.character.velocity == Float3IR{} && session.loadout == slot.loadout &&
                  session.mission_elapsed_ms > slot.mission_elapsed_ms,
            "a fall past the level returns the player to the supported spawn without reset");
        return world.CaptureCheckpoint(session);
    };
    const auto recovered = recover();
    Check(world.RestoreCheckpoint(session, slot) && recover() == recovered,
        "void recovery replays from the saved state");
}

void TestWave65StairRampGroundingAndAiSuppressionCoverTransitions()
{
    // 1. ~29 deg downhill stair-ramp (slope = 0.55, normal.z ~ 0.876 >= 0.85) retains ground
    //    contact across downhill descent, then cleanly drops off a cliff edge, with bit-exact replay.
    SpatialMeshIR stair_mesh{};
    AppendQuadToSpatialMesh(
        stair_mesh,
        {.x = -20.0F, .y = -10.0F, .z = 22.0F},
        {.x = 20.0F, .y = -10.0F, .z = 22.0F},
        {.x = 20.0F, .y = 0.0F, .z = 22.0F},
        {.x = -20.0F, .y = 0.0F, .z = 22.0F});
    // Downhill stair-ramp: y in [0, 30], z descends 22.0 -> 5.5 (slope = 0.55, ~28.8 deg).
    AppendQuadToSpatialMesh(
        stair_mesh,
        {.x = -20.0F, .y = 0.0F, .z = 22.0F},
        {.x = 20.0F, .y = 0.0F, .z = 22.0F},
        {.x = 20.0F, .y = 30.0F, .z = 5.5F},
        {.x = -20.0F, .y = 30.0F, .z = 5.5F});
    // Cliff drop at y = 30 onto lower floor at z = -20.0.
    AppendQuadToSpatialMesh(
        stair_mesh,
        {.x = -20.0F, .y = 30.0F, .z = -20.0F},
        {.x = 20.0F, .y = 30.0F, .z = -20.0F},
        {.x = 20.0F, .y = 70.0F, .z = -20.0F},
        {.x = -20.0F, .y = 70.0F, .z = -20.0F});
    const std::array<SpatialMeshIR, 1U> stair_meshes{stair_mesh};

    TacticalMissionWorld stair_world;
    stair_world.BuildCollisionFromSpatialMeshes(stair_meshes);
    TacticalGameplaySession stair_session;
    stair_session.Initialize({0.0F, -2.0F, 22.0F + kMissionPlayerColliderRadius});

    for (int i = 0; i < 3; ++i)
    {
        static_cast<void>(stair_world.StepWorld(
            stair_session, TacticalStepInput{.step_ms = 16U}, {0.0F, 1.0F, 0.0F}, false));
    }
    const TacticalWorldSnapshot stair_chk = stair_world.CaptureCheckpoint(stair_session);

    auto run_stair_descent =
        [&](std::vector<TacticalWorldStepResult>& out, int& ramp_steps, int& ramp_grounded,
            bool& saw_cliff_airborne) -> TacticalWorldSnapshot
    {
        out.clear();
        ramp_steps = 0;
        ramp_grounded = 0;
        saw_cliff_airborne = false;
        for (int i = 0; i < 70; ++i)
        {
            const TacticalWorldStepResult r = stair_world.StepWorld(
                stair_session,
                TacticalStepInput{.move_forward = 1.0F, .step_ms = 16U},
                {0.0F, 1.0F, 0.0F},
                false);
            if (stair_session.character.position.y > 2.0F &&
                stair_session.character.position.y < 27.0F)
            {
                ++ramp_steps;
                if (stair_session.character.grounded)
                    ++ramp_grounded;
            }
            if (stair_session.character.position.y > 31.5F &&
                !stair_session.character.grounded)
            {
                saw_cliff_airborne = true;
            }
            out.push_back(r);
        }
        return stair_world.CaptureCheckpoint(stair_session);
    };

    std::vector<TacticalWorldStepResult> stair_run_a;
    int ramp_steps_a = 0;
    int ramp_grounded_a = 0;
    bool cliff_airborne_a = false;
    const TacticalWorldSnapshot stair_snap_a =
        run_stair_descent(stair_run_a, ramp_steps_a, ramp_grounded_a, cliff_airborne_a);
    Check(ramp_steps_a >= 15 && ramp_grounded_a == ramp_steps_a && cliff_airborne_a,
        "Wave 65 ~29 deg stair-ramp keeps 100% grounded descent and drops cleanly at cliff edge");

    Check(stair_world.RestoreCheckpoint(stair_session, stair_chk),
        "Wave 65 RestoreCheckpoint succeeds before stair-ramp replay");
    std::vector<TacticalWorldStepResult> stair_run_b;
    int ramp_steps_b = 0;
    int ramp_grounded_b = 0;
    bool cliff_airborne_b = false;
    const TacticalWorldSnapshot stair_snap_b =
        run_stair_descent(stair_run_b, ramp_steps_b, ramp_grounded_b, cliff_airborne_b);
    Check(stair_run_a == stair_run_b && stair_snap_a == stair_snap_b,
        "Wave 65 stair-ramp descent replays bit-identically across checkpoint restore");

    // 2. AI cover-transition & peek-suppression transient flags (outside TacticalWorldSnapshot).
    const std::array<SpatialMeshIR, 1U> floor_meshes{MakeArenaSpatialMesh(false, false)};
    omega::retail::PopGameObjectsIR pop{};
    omega::retail::PopPlayerSpawn plr{};
    plr.id = 1U;
    plr.position = Float3IR{.x = 22.0F, .y = 0.0F, .z = 2.0F};
    pop.player_spawns.push_back(plr);
    pop.plr_section_count = 1U;
    omega::retail::PopInstanceLink cover_box{};
    cover_box.id = 40U;
    cover_box.aabb_min = Float3IR{.x = 10.0F, .y = -2.5F, .z = 0.0F};
    cover_box.aabb_max = Float3IR{.x = 12.0F, .y = 2.5F, .z = 1.6F};
    cover_box.position = cover_box.aabb_max;
    pop.instance_links.push_back(cover_box);
    pop.inl_section_count = 1U;

    TacticalMissionWorld cover_world;
    TacticalGameplaySession cover_session;
    cover_world.InitializeFromPop(pop, floor_meshes, Float3IR{}, cover_session);
    cover_world.ClearNpcs();
    cover_world.AddPatrolNpc({4.0F, 0.0F, kMissionPlayerColliderRadius},
        {5.0F, 0.0F, kMissionPlayerColliderRadius}, 100.0F);

    bool saw_entered_cover = false;
    for (int i = 0; i < 16; ++i)
    {
        const TacticalWorldStepResult r = cover_world.StepWorld(
            cover_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
        if (r.npc_entered_cover)
        {
            saw_entered_cover = true;
            break;
        }
    }
    Check(saw_entered_cover && cover_world.npcs()[0U].in_cover,
        "Wave 65 NPC arrival in cover sets transient npc_entered_cover");

    // Advance until NPC enters Peek phase (1.35s).
    bool reached_peek = false;
    for (int i = 0; i < 35; ++i)
    {
        static_cast<void>(cover_world.StepWorld(
            cover_session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false));
        if (cover_world.npcs()[0U].peeking_from_cover)
        {
            reached_peek = true;
            break;
        }
    }
    Check(reached_peek, "Wave 65 cover NPC reaches Peek phase before suppression shot");

    // Non-lethal shot hitting peeking NPC immediately ducks it back into Hide phase + npc_suppressed.
    const std::array<float, 3> aim_peeking =
        AimFromTo(cover_session.character.position, cover_world.npcs()[0U].character.position);
    const TacticalWorldStepResult sup_step = cover_world.StepWorld(
        cover_session,
        TacticalStepInput{.fire_pressed = true, .step_ms = 50U},
        aim_peeking,
        false);
    Check(sup_step.hit_npc && sup_step.npc_suppressed &&
              cover_world.npcs()[0U].in_cover &&
              !cover_world.npcs()[0U].peeking_from_cover &&
              cover_world.npcs()[0U].cover_cycle_seconds < 0.1F &&
              cover_world.npcs()[0U].burst_shots_remaining == 0U,
        "Wave 65 non-lethal shot on peeking cover NPC sets npc_suppressed and ducks back to Hide");

    // Flank past cover normal -> npc_flanked_out_of_cover fires.
    cover_session.character.position = {.x = 3.0F, .y = 1.0F, .z = kMissionPlayerColliderRadius};
    const TacticalWorldStepResult flank_step = cover_world.StepWorld(
        cover_session, TacticalStepInput{.step_ms = 50U}, {1.0F, 0.0F, 0.0F}, false);
    Check(flank_step.npc_flanked_out_of_cover && !cover_world.npcs()[0U].in_cover &&
              cover_world.npcs()[0U].cover_box_index == -1,
        "Wave 65 flanking cover NPC sets transient npc_flanked_out_of_cover");
}

void AppendBoxTop(
    SpatialMeshIR& mesh,
    const float x0,
    const float x1,
    const float y0,
    const float y1,
    const float z)
{
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back(Float3IR{.x = x0, .y = y0, .z = z});
    mesh.vertices.push_back(Float3IR{.x = x1, .y = y0, .z = z});
    mesh.vertices.push_back(Float3IR{.x = x1, .y = y1, .z = z});
    mesh.vertices.push_back(Float3IR{.x = x0, .y = y1, .z = z});
    mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {base, base + 1U, base + 2U}});
    mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {base, base + 2U, base + 3U}});
}

void AppendVerticalWallX(
    SpatialMeshIR& mesh,
    const float x,
    const float y0,
    const float y1,
    const float z0,
    const float z1)
{
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back(Float3IR{.x = x, .y = y0, .z = z0});
    mesh.vertices.push_back(Float3IR{.x = x, .y = y1, .z = z0});
    mesh.vertices.push_back(Float3IR{.x = x, .y = y1, .z = z1});
    mesh.vertices.push_back(Float3IR{.x = x, .y = y0, .z = z1});
    mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {base, base + 1U, base + 2U}});
    mesh.triangles.push_back(SpatialTriangleIR{.vertex_indices = {base, base + 2U, base + 3U}});
}

void TestLadderRungStackLedgeMantleAndShortPortalInteract()
{
    SpatialMeshIR mesh = MakeArenaSpatialMesh(false, false);

    // 1. Climbable 11-rung vertical ladder at x=[10.0, 10.5], y=[-1.0, 1.0], z=1.0..11.0
    //    leading to an upper walkable deck at x=[10.5, 20.0], y=[-3.0, 3.0], z=11.0.
    for (int i = 0; i < 11; ++i)
        AppendBoxTop(mesh, 10.0F, 10.5F, -1.0F, 1.0F, 1.0F + static_cast<float>(i));
    AppendBoxTop(mesh, 10.5F, 20.0F, -3.0F, 3.0F, 11.0F);

    // 2. Non-ladder 3-rung stack (must be rejected: < 4 rungs).
    for (int i = 0; i < 3; ++i)
        AppendBoxTop(mesh, 30.0F, 30.5F, -1.0F, 1.0F, 1.0F + static_cast<float>(i));

    // 3. Sloped 5-step staircase (must be rejected: horizontal drift > 1.0).
    for (int i = 0; i < 5; ++i)
    {
        const float x0 = 40.0F + static_cast<float>(i) * 1.2F;
        AppendBoxTop(mesh, x0, x0 + 0.8F, -1.0F, 1.0F, 1.0F + static_cast<float>(i));
    }

    // 4. Vaultable dumpster-height box (z=4.2) and too-tall wall (z=8.5).
    AppendVerticalWallX(mesh, -10.0F, -3.0F, 3.0F, 0.0F, 4.2F);
    AppendBoxTop(mesh, -15.0F, -10.0F, -3.0F, 3.0F, 4.2F);
    AppendVerticalWallX(mesh, -30.0F, -3.0F, 3.0F, 0.0F, 8.5F);
    AppendBoxTop(mesh, -35.0F, -30.0F, -3.0F, 3.0F, 8.5F);

    TacticalMissionWorld world;
    world.BuildCollisionFromSpatialMeshes(std::span<const SpatialMeshIR>(&mesh, 1U));
    Check(world.ladders().size() == 1U,
        "only the 11-rung vertical stack is detected as a ladder (3-rung and stairs rejected)");
    if (world.ladders().size() == 1U)
    {
        const auto& lad = world.ladders()[0U];
        Check(lad.rung_count == 11U && std::fabs(lad.base_z - 1.0F) < 0.05F &&
                  std::fabs(lad.top_z - 11.0F) < 0.05F,
            "detected ladder matches exact rung count and vertical span");
    }

    // Live climb up to upper deck.
    TacticalGameplaySession session;
    session.Initialize({8.3F, 0.0F, kMissionPlayerColliderRadius});
    session.character.grounded = true;
    for (int i = 0; i < 20; ++i)
    {
        static_cast<void>(world.StepWorld(
            session,
            TacticalStepInput{.move_right = 1.0F, .step_ms = 50U},
            {1.0F, 0.0F, 0.0F},
            false));
        if (session.character.grounded && session.character.position.x > 10.5F)
            break;
    }
    Check(session.character.grounded && session.character.position.x > 10.5F &&
              std::fabs((session.character.position.z - kMissionPlayerColliderRadius) - 11.0F) < 0.5F,
        "player climbs 11-rung ladder and steps cleanly onto the upper deck");

    // Controlled descent back down when airborne adjacent to ladder pushing away.
    // Assert exact constant ladder velocity and step size (distinguishing from free-fall gravity).
    session.character.position = {.x = 8.3F, .y = 0.0F, .z = 6.0F + kMissionPlayerColliderRadius};
    session.character.grounded = false;
    session.character.velocity = {};
    static_cast<void>(world.StepWorld(
        session,
        TacticalStepInput{.move_right = -1.0F, .step_ms = 50U},
        {1.0F, 0.0F, 0.0F},
        false));
    Check(std::fabs(session.character.velocity.z + omega::app::kMissionLadderClimbSpeed) < 1.0e-3F &&
              std::fabs(session.character.position.z -
                        (6.0F + kMissionPlayerColliderRadius - 0.9F)) < 0.05F &&
              !session.character.grounded,
        "pulling away mid-ladder performs exact constant-speed controlled descent");
    for (int i = 0; i < 8; ++i)
    {
        static_cast<void>(world.StepWorld(
            session,
            TacticalStepInput{.move_right = -1.0F, .step_ms = 50U},
            {1.0F, 0.0F, 0.0F},
            false));
        if (session.character.velocity.z == 0.0F)
            break;
    }
    Check(std::fabs(session.character.position.z - (1.0F + kMissionPlayerColliderRadius)) < 0.05F &&
              !session.character.grounded,
        "unsupported ladder base stops cleanly without fabricating grounded=true");

    // Ceiling above ladder blocks vertical climb-up.
    SpatialMeshIR blocked_mesh = MakeArenaSpatialMesh(false, false);
    for (int i = 0; i < 6; ++i)
        AppendBoxTop(blocked_mesh, 10.0F, 10.5F, -1.0F, 1.0F, 1.0F + static_cast<float>(i));
    AppendBoxTop(blocked_mesh, 7.0F, 10.0F, -2.0F, 2.0F, 4.0F);
    TacticalMissionWorld blocked_world;
    blocked_world.BuildCollisionFromSpatialMeshes(std::span<const SpatialMeshIR>(&blocked_mesh, 1U));
    TacticalGameplaySession blocked_session;
    blocked_session.Initialize({8.3F, 0.0F, kMissionPlayerColliderRadius});
    blocked_session.character.grounded = true;
    static_cast<void>(blocked_world.StepWorld(
        blocked_session,
        TacticalStepInput{.move_right = 1.0F, .step_ms = 50U},
        {1.0F, 0.0F, 0.0F},
        false));
    Check(blocked_session.character.velocity.z <= 0.0F &&
              std::fabs(blocked_session.character.position.z - kMissionPlayerColliderRadius) < 0.05F,
        "ceiling slab above climber blocks ladder climb-up");

    // Wall between ladder and deck blocks horizontal top dismount.
    SpatialMeshIR walled_mesh = MakeArenaSpatialMesh(false, false);
    for (int i = 0; i < 6; ++i)
        AppendBoxTop(walled_mesh, 10.0F, 10.5F, -1.0F, 1.0F, 1.0F + static_cast<float>(i));
    AppendBoxTop(walled_mesh, 10.5F, 18.0F, -3.0F, 3.0F, 6.0F);
    AppendVerticalWallX(walled_mesh, 10.6F, -3.0F, 3.0F, 6.0F, 10.0F);
    TacticalMissionWorld walled_world;
    walled_world.BuildCollisionFromSpatialMeshes(std::span<const SpatialMeshIR>(&walled_mesh, 1U));
    TacticalGameplaySession walled_session;
    walled_session.Initialize({8.3F, 0.0F, 5.6F + kMissionPlayerColliderRadius});
    walled_session.character.grounded = false;
    static_cast<void>(walled_world.StepWorld(
        walled_session,
        TacticalStepInput{.move_right = 1.0F, .step_ms = 50U},
        {1.0F, 0.0F, 0.0F},
        false));
    Check(walled_session.character.position.x < 10.5F && !walled_session.character.grounded,
        "wall between ladder top and deck blocks top dismount and avoids floating grounded");

    // Mantle onto 4.2-unit ledge succeeds on jump + forward.
    session.character.position = {.x = -7.8F, .y = 0.0F, .z = kMissionPlayerColliderRadius};
    session.character.grounded = true;
    session.character.velocity = {};
    static_cast<void>(world.StepWorld(
        session,
        TacticalStepInput{.move_right = -1.0F, .jump_pressed = true, .step_ms = 50U},
        {-1.0F, 0.0F, 0.0F},
        false));
    Check(session.character.grounded && session.character.position.x < -10.0F &&
              std::fabs((session.character.position.z - kMissionPlayerColliderRadius) - 4.2F) < 0.25F,
        "jump+forward mantles onto reachable 4.2-unit ledge");

    // Mantle onto 8.5-unit tall wall is rejected.
    session.character.position = {.x = -27.8F, .y = 0.0F, .z = kMissionPlayerColliderRadius};
    session.character.grounded = true;
    session.character.velocity = {};
    static_cast<void>(world.StepWorld(
        session,
        TacticalStepInput{.move_right = -1.0F, .jump_pressed = true, .step_ms = 50U},
        {-1.0F, 0.0F, 0.0F},
        false));
    Check(session.character.position.x > -30.0F &&
              (session.character.position.z - kMissionPlayerColliderRadius) < 4.0F,
        "jump+forward rejects mantling an out-of-reach 8.5-unit wall");

    // Short framed portal (head_max_z - sill_min_z < 1.5F) + overflow-safe midpoint.
    SpatialMeshIR door_mesh = MakeArenaSpatialMesh(false, false);
    AppendVerticalWallX(door_mesh, 5.0F, -2.0F, 2.0F, 0.0F, 1.0F);
    TacticalMissionWorld door_world;
    door_world.BuildCollisionFromSpatialMeshes(std::span<const SpatialMeshIR>(&door_mesh, 1U));
    const std::array<omega::app::pop_objects::FramedCellPortalSpec, 1U> portals{{
        omega::app::pop_objects::FramedCellPortalSpec{
            .portal_id = 0x80000001U,
            .leaf_mesh_index = 0U,
            .center = {5.0F, 0.0F, 0.5F},
            .axis_u = {0.0F, 1.0F, 0.0F},
            .normal_n = {1.0F, 0.0F, 0.0F},
            .half_span = 2.0F,
            .sill_min_z = 0.0F,
            .head_max_z = 1.0F,
        },
    }};
    door_world.RegisterFramedCellPortals(portals);
    TacticalGameplaySession door_session;
    door_session.Initialize({2.0F, 0.0F, kMissionPlayerColliderRadius});
    door_session.character.grounded = true;
    const TacticalWorldStepResult door_res = door_world.StepWorld(
        door_session,
        TacticalStepInput{.interact_pressed = true, .step_ms = 50U},
        {1.0F, 0.0F, 0.0F},
        false);
    Check(door_res.door_opened && door_res.opened_door_id == 0x80000001U,
        "short framed portal opens safely via overflow-safe midpoint probe without clamp assert");

    // Inner-rung descent: airborne player inside ladder XY footprint (offset slightly from center
    // so pulling away has dot_toward=-1.0F) must not snag on an inner rung at z=6.0F.
    session.character.position = {.x = 10.10F, .y = 0.0F, .z = 6.0F + kMissionPlayerColliderRadius};
    session.character.grounded = false;
    session.character.velocity = {};
    static_cast<void>(world.StepWorld(
        session,
        TacticalStepInput{.move_right = -1.0F, .step_ms = 50U},
        {1.0F, 0.0F, 0.0F},
        false));
    Check(std::fabs(session.character.velocity.z + omega::app::kMissionLadderClimbSpeed) < 1.0e-3F &&
              std::fabs(session.character.position.z -
                        (6.0F + kMissionPlayerColliderRadius - 0.9F)) < 0.05F &&
              !session.character.grounded,
        "inner-rung descent skips intermediate rungs inside ladder XY footprint");

    // Radial top-dismount headroom: off-center low overhang at x=[12.8, 13.6], z=8.0 leaves
    // tx=12.25 directly clear overhead while clipping tx+1.2=13.45 (and blocks offsets 3/4 too).
    SpatialMeshIR overhang_mesh = MakeArenaSpatialMesh(false, false);
    for (int i = 0; i < 6; ++i)
        AppendBoxTop(overhang_mesh, 10.0F, 10.5F, -1.0F, 1.0F, 1.0F + static_cast<float>(i));
    AppendBoxTop(overhang_mesh, 10.5F, 18.0F, -3.0F, 3.0F, 6.0F);
    AppendBoxTop(overhang_mesh, 12.8F, 13.6F, -1.5F, 1.5F, 8.0F);
    TacticalMissionWorld overhang_world;
    overhang_world.BuildCollisionFromSpatialMeshes(
        std::span<const SpatialMeshIR>(&overhang_mesh, 1U));
    TacticalGameplaySession overhang_session;
    overhang_session.Initialize({8.3F, 0.0F, 5.6F + kMissionPlayerColliderRadius});
    overhang_session.character.grounded = false;
    static_cast<void>(overhang_world.StepWorld(
        overhang_session,
        TacticalStepInput{.move_right = 1.0F, .step_ms = 50U},
        {1.0F, 0.0F, 0.0F},
        false));
    Check(overhang_session.character.position.x < 10.5F && !overhang_session.character.grounded,
        "off-center low overhang rejects top dismount via radial headroom check");

    // Positive control: overhang far past dismount spot allows clean top dismount.
    SpatialMeshIR clear_oh_mesh = MakeArenaSpatialMesh(false, false);
    for (int i = 0; i < 6; ++i)
        AppendBoxTop(clear_oh_mesh, 10.0F, 10.5F, -1.0F, 1.0F, 1.0F + static_cast<float>(i));
    AppendBoxTop(clear_oh_mesh, 10.5F, 18.0F, -3.0F, 3.0F, 6.0F);
    AppendBoxTop(clear_oh_mesh, 16.0F, 17.0F, -1.5F, 1.5F, 8.0F);
    TacticalMissionWorld clear_oh_world;
    clear_oh_world.BuildCollisionFromSpatialMeshes(
        std::span<const SpatialMeshIR>(&clear_oh_mesh, 1U));
    TacticalGameplaySession clear_oh_session;
    clear_oh_session.Initialize({8.3F, 0.0F, 5.6F + kMissionPlayerColliderRadius});
    clear_oh_session.character.grounded = false;
    static_cast<void>(clear_oh_world.StepWorld(
        clear_oh_session,
        TacticalStepInput{.move_right = 1.0F, .step_ms = 50U},
        {1.0F, 0.0F, 0.0F},
        false));
    Check(clear_oh_session.character.position.x > 10.5F && clear_oh_session.character.grounded,
        "distant overhang clear of radial dismount ring allows top dismount");

    // Spatial-hash rung clustering: centroid drifting across integer cell x=10.0 + >4096 disjoint
    // single rungs stay bounded and preserve the real multi-rung ladder.
    SpatialMeshIR hash_mesh = MakeArenaSpatialMesh(false, false);
    for (int i = 0; i < 6; ++i)
    {
        const float cx = (i < 2) ? 9.75F : 10.25F;
        AppendBoxTop(hash_mesh, cx - 0.25F, cx + 0.25F, -1.0F, 1.0F, 1.0F + static_cast<float>(i));
    }
    for (int i = 0; i < 4200; ++i)
    {
        const float bx = 100.0F + static_cast<float>(i % 200) * 3.0F;
        const float by = 100.0F + static_cast<float>(i / 200) * 3.0F;
        AppendBoxTop(hash_mesh, bx, bx + 0.5F, by, by + 2.0F, 2.0F);
    }
    TacticalMissionWorld hash_world;
    hash_world.BuildCollisionFromSpatialMeshes(std::span<const SpatialMeshIR>(&hash_mesh, 1U));
    Check(hash_world.ladders().size() == 1U && hash_world.ladders()[0U].rung_count == 6U,
        "spatial-hash clustering tracks cell boundary drift and caps disjoint clusters cleanly");
}

void TestPlayerStartNpcPriorityAlleyPreservationAndParExclusion()
{
    // 1. Alley geometry around (0, 0): walkable floor at z = 0, side walls at y = +/-1.35
    //    (1.35 / sqrt(0.5) ~= 1.91 < kMissionSpawnRadialClearanceDist = 2.0 so 7/8 radial rays
    //    are blocked -> is_enclosed_clutter == true, while shoulder sightline rays at +/-0.55
    //    stay clear down the open -X alley), back wall at x = +1.35.
    SpatialMeshIR alley_mesh{};
    AppendQuadToSpatialMesh(
        alley_mesh,
        {.x = -100.0F, .y = -100.0F, .z = 0.0F},
        {.x = 100.0F, .y = -100.0F, .z = 0.0F},
        {.x = 100.0F, .y = 100.0F, .z = 0.0F},
        {.x = -100.0F, .y = 100.0F, .z = 0.0F});
    // +Y side wall (y = +1.35)
    AppendQuadToSpatialMesh(
        alley_mesh,
        {.x = -18.0F, .y = 1.35F, .z = 0.0F},
        {.x = 1.35F, .y = 1.35F, .z = 0.0F},
        {.x = 1.35F, .y = 1.35F, .z = 10.0F},
        {.x = -18.0F, .y = 1.35F, .z = 10.0F});
    // -Y side wall (y = -1.35)
    AppendQuadToSpatialMesh(
        alley_mesh,
        {.x = 1.35F, .y = -1.35F, .z = 0.0F},
        {.x = -18.0F, .y = -1.35F, .z = 0.0F},
        {.x = -18.0F, .y = -1.35F, .z = 10.0F},
        {.x = 1.35F, .y = -1.35F, .z = 10.0F});
    // +X back wall (x = +1.35)
    AppendQuadToSpatialMesh(
        alley_mesh,
        {.x = 1.35F, .y = -1.35F, .z = 0.0F},
        {.x = 1.35F, .y = 1.35F, .z = 0.0F},
        {.x = 1.35F, .y = 1.35F, .z = 10.0F},
        {.x = 1.35F, .y = -1.35F, .z = 10.0F});
    const std::array<SpatialMeshIR, 1U> alley_meshes{alley_mesh};

    {
        // Control: verify that a plain PLR: at (0, 0) in this alley triggers is_enclosed_clutter
        // and relocates to the open NOD: anchor (-40, 0), proving the alley test is non-vacuous.
        omega::retail::PopGameObjectsIR control_pop{};
        omega::retail::PopPlayerSpawn alley_plr{};
        alley_plr.id = 1U;
        alley_plr.name = "CONTROL_PLR";
        alley_plr.position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.9F};
        alley_plr.basis_3x3 = {0.0F, 1.0F, 0.0F, -1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        control_pop.player_spawns.push_back(alley_plr);
        control_pop.plr_section_count = 1U;
        control_pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 1U,
            .position = Float3IR{.x = -40.0F, .y = 0.0F, .z = 0.2F},
        });
        control_pop.nav_node_count = 1U;

        TacticalMissionWorld control_world;
        TacticalGameplaySession control_session;
        control_world.InitializeFromPop(control_pop, alley_meshes, Float3IR{}, control_session);
        Check(std::fabs(control_session.character.position.x - (-40.0F)) <= 1.0e-3F,
            "control: enclosed alley triggers is_enclosed_clutter relocation for plain PLR:");

        omega::retail::PopGameObjectsIR pop{};
        // Distractor .par particle emitter in open air.
        omega::retail::PopPlayerSpawn par_plr{};
        par_plr.id = 500U;
        par_plr.name = "vent_steam.par";
        par_plr.position = Float3IR{.x = 45.0F, .y = 35.0F, .z = 1.0F};
        par_plr.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        pop.player_spawns.push_back(par_plr);
        pop.plr_section_count = 1U;

        // Authoritative 0x0801U player-start NPC inside the alley facing -X (yaw = -pi/2).
        pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
            .id = omega::retail::kPopPlayerStartNpcId,
            .model = "operative.skl",
            .position = Float3IR{.x = 0.0F, .y = 0.0F, .z = 0.9F},
            .basis_3x3 = {0.0F, 1.0F, 0.0F, -1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F},
            .has_basis_3x3 = true,
            .is_player_start = true,
        });
        // Two genuine hostile NPCs downrange.
        pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
            .id = 0x0802U,
            .model = "patrol_a.skl",
            .position = Float3IR{.x = -30.0F, .y = 0.0F, .z = 0.2F},
        });
        pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
            .id = 0x0803U,
            .model = "patrol_b.skl",
            .position = Float3IR{.x = -45.0F, .y = 10.0F, .z = 0.2F},
        });
        pop.npc_section_count = 3U;

        // Distant open-air NOD: nodes that would attract an enclosed-clutter relocation if buggy.
        pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 1U,
            .position = Float3IR{.x = -40.0F, .y = 0.0F, .z = 0.2F},
        });
        pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 2U,
            .position = Float3IR{.x = -60.0F, .y = 0.0F, .z = 0.2F},
        });
        pop.nav_node_count = 2U;

        TacticalMissionWorld world;
        TacticalGameplaySession session;
        world.InitializeFromPop(
            pop, alley_meshes, Float3IR{.x = 80.0F, .y = 80.0F, .z = 5.0F}, session);

        Check(world.used_pop_player_spawn(),
            "InitializeFromPop adopts 0x0801U player-start NPC over .par PLR: emitter");
        Check(std::fabs(session.character.position.x) <= 1.0e-3F &&
                  std::fabs(session.character.position.y) <= 1.0e-3F &&
                  std::fabs(session.character.position.z - kMissionPlayerColliderRadius) <= 0.05F,
            "0x0801U player-start NPC preserves alley (x, y) without relocating to distant NOD: and snaps Z to local floor");
        Check(std::fabs(world.resolved_initial_yaw_radians() - (-1.5707963F)) <= 1.0e-3F,
            "0x0801U player-start NPC extracts facing yaw from basis_3x3 down the open alley");
        Check(world.npcs().size() == 2U,
            "0x0801U player-start NPC is excluded from hostile npcs_ roster");
        bool any_npc_at_player_start = false;
        for (const auto& npc : world.npcs())
        {
            if (std::hypot(npc.character.position.x, npc.character.position.y) < 5.0F)
                any_npc_at_player_start = true;
        }
        Check(!any_npc_at_player_start,
            "no hostile NPC is spawned at the 0x0801U player-start coordinates");
    }

    const std::array<SpatialMeshIR, 1U> open_meshes{MakeArenaSpatialMesh(false, false)};

    // 2. POP containing ONLY .par PLR: entries and no 0x0801U NPC ignores all .par entries.
    {
        omega::retail::PopGameObjectsIR par_only_nod_pop{};
        omega::retail::PopPlayerSpawn p0{};
        p0.id = 10U;
        p0.name = "steam_jet.par";
        p0.position = Float3IR{.x = 35.0F, .y = 25.0F, .z = 0.5F};
        p0.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        par_only_nod_pop.player_spawns.push_back(p0);

        omega::retail::PopPlayerSpawn p1{};
        p1.id = 11U;
        p1.name = "SMOKE_VENT.PAR";
        p1.position = Float3IR{.x = 40.0F, .y = -20.0F, .z = 0.5F};
        p1.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        par_only_nod_pop.player_spawns.push_back(p1);
        par_only_nod_pop.plr_section_count = 2U;

        par_only_nod_pop.nav_nodes.push_back(omega::retail::PopNavNode{
            .id = 1U,
            .position = Float3IR{.x = -22.0F, .y = 14.0F, .z = 0.5F},
        });
        par_only_nod_pop.nav_node_count = 1U;

        TacticalMissionWorld nod_world;
        TacticalGameplaySession nod_session;
        nod_world.InitializeFromPop(
            par_only_nod_pop, open_meshes, Float3IR{.x = -10.0F, .y = -12.0F, .z = 0.5F},
            nod_session);
        Check(!nod_world.used_pop_player_spawn() &&
                  std::fabs(nod_session.character.position.x - (-22.0F)) <= 1.0e-3F &&
                  std::fabs(nod_session.character.position.y - 14.0F) <= 1.0e-3F &&
                  std::fabs(nod_session.character.position.z - kMissionPlayerColliderRadius) <=
                      0.05F,
            "POP with only .par PLR: entries ignores emitters and falls back to walkable NOD: anchor");

        omega::retail::PopGameObjectsIR par_only_fb_pop{};
        par_only_fb_pop.player_spawns = par_only_nod_pop.player_spawns;
        par_only_fb_pop.plr_section_count = 2U;

        TacticalMissionWorld fb_world;
        TacticalGameplaySession fb_session;
        fb_world.InitializeFromPop(
            par_only_fb_pop, open_meshes, Float3IR{.x = -10.0F, .y = -12.0F, .z = 0.5F},
            fb_session);
        Check(!fb_world.used_pop_player_spawn() &&
                  std::fabs(fb_session.character.position.x - (-10.0F)) <= 1.0e-3F &&
                  std::fabs(fb_session.character.position.y - (-12.0F)) <= 1.0e-3F &&
                  std::fabs(fb_session.character.position.z - kMissionPlayerColliderRadius) <=
                      0.05F,
            "POP with only .par PLR: entries and no anchors falls back to floor-snapped fallback_spawn");
    }

    // 3. Synthetic non-.par PLR: ("OPERATIVE_START") still works alongside a leading .par entry,
    //    and a 12x scaled-orthogonal 0x0801U NPC basis extracts exact yaw.
    {
        omega::retail::PopGameObjectsIR mixed_plr_pop{};
        omega::retail::PopPlayerSpawn par_first{};
        par_first.id = 1U;
        par_first.name = "smoke_emitter.par";
        par_first.position = Float3IR{.x = 50.0F, .y = 50.0F, .z = 0.5F};
        par_first.basis_3x3 = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        mixed_plr_pop.player_spawns.push_back(par_first);

        omega::retail::PopPlayerSpawn op_start{};
        op_start.id = 2U;
        op_start.name = "OPERATIVE_START";
        op_start.position = Float3IR{.x = 6.0F, .y = -4.0F, .z = 0.5F};
        op_start.basis_3x3 = {0.0F, -1.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        mixed_plr_pop.player_spawns.push_back(op_start);
        mixed_plr_pop.plr_section_count = 2U;

        TacticalMissionWorld op_world;
        TacticalGameplaySession op_session;
        op_world.InitializeFromPop(mixed_plr_pop, open_meshes, Float3IR{}, op_session);
        Check(op_world.used_pop_player_spawn() &&
                  std::fabs(op_session.character.position.x - 6.0F) <= 1.0e-3F &&
                  std::fabs(op_session.character.position.y - (-4.0F)) <= 1.0e-3F &&
                  std::fabs(op_world.resolved_initial_yaw_radians() - 1.5707963F) <= 1.0e-3F,
            "synthetic OPERATIVE_START PLR: is adopted after skipping leading .par emitter");

        omega::retail::PopGameObjectsIR scaled_npc_pop{};
        scaled_npc_pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
            .id = omega::retail::kPopPlayerStartNpcId,
            .model = "operative.skl",
            .position = Float3IR{.x = -8.0F, .y = 12.0F, .z = 0.5F},
            .basis_3x3 = {6.0F, 10.392304F, 0.0F, -10.392304F, 6.0F, 0.0F, 0.0F, 0.0F, 12.0F},
            .has_basis_3x3 = true,
            .is_player_start = true,
        });
        scaled_npc_pop.npc_section_count = 1U;

        TacticalMissionWorld scaled_world;
        TacticalGameplaySession scaled_session;
        scaled_world.InitializeFromPop(scaled_npc_pop, open_meshes, Float3IR{}, scaled_session);
        Check(scaled_world.used_pop_player_spawn() &&
                  std::fabs(scaled_session.character.position.x - (-8.0F)) <= 1.0e-3F &&
                  std::fabs(scaled_session.character.position.y - 12.0F) <= 1.0e-3F &&
                  std::fabs(scaled_world.resolved_initial_yaw_radians() - (-1.0471976F)) <=
                      1.0e-3F,
            "scaled-orthogonal 0x0801U NPC basis extracts scale-invariant yaw cleanly");
    }
}
} // namespace

int main()
{
    TestCollisionBvhBuildWallBlockingAndHitscanOcclusion();
    TestStealthCoverSnapReleaseAndAuditoryAlertPropagation();
    TestExtractionWaitsForLanding();
    TestFullThreePhaseObjectiveDagAndCampaignPersistence();
    TestGoldenCheckpointCaptureDivergeRestoreAndBitExactReplay();
    TestPopDrivenWorldAndCheckpointReplay();
    TestNpcAwarenessProgressionAndObjectiveTarget();
    TestNpcMuzzleBlockedBelowSightline();
    TestNpcReturnFireCoverMitigationDefeatAndWeaponCheckpointDeterminism();
    TestPopCoverVolumesHitMarkersAndGroundSteps();
    TestPlayerArmorAbsorptionPickupRefillDangerMeterAndCheckpoint();
    TestWeaponCurvesRangeSpreadAndApplyWeaponSpecsDeterminism();
    TestInlNpcCoverClaimHideMitigationPeekBurstAndFlankRelease();
    TestMultiStagePopObjectiveDagOptionalBonusAndTelemetryCheckpoint();
    TestFiringNpcMuzzlePosAndObjectiveStageLabels();
    TestWave32ZUpPlrYawExtractionAndWallDeckEdgeAutoOrientation();
    TestWave32UnflooredPlrFallbackCrateAvoidanceAndCorridorRadius();
    TestWave32DeterministicStaggeredNpcCoverPhasesAnimPosesAndReplay();
    TestWave32UndersideSlabSubFloorRescueTableStepOffAndDeadEndYawGuard();
    TestWave51CoopRemoteNpcDamageAndSharedObjectiveMaskSync();
    TestWave52NonSandboxThrowablesBounceSplashAndCheckpoint();
    TestWave60DownhillGroundContactRetentionJumpDropAndCheckpointReplay();
    TestWave62PopNpcZUpFloorSnapGroundingAndCheckpointParity();
    TestBuriedNpcSpawnUsesSupportedPatrolFloor();
    TestWave63EnclosedClutterAndCoverBoxSpawnAvoidance();
    TestWave64JumpLandNpcFloorOverhangThrowableBounceAndCoverBreak();
    TestShortGuardPatrolAndSparseFalls();
    TestPlayerFallAcrossSparseCollision();
    TestWave65StairRampGroundingAndAiSuppressionCoverTransitions();
    TestLadderRungStackLedgeMantleAndShortPortalInteract();
    TestPlayerStartNpcPriorityAlleyPreservationAndParExclusion();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " mission checkpoint golden test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_mission_checkpoint_golden_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
