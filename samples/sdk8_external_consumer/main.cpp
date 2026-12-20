// Standalone External-Consumer Sample for the OpenOmegaSDK CMake Package (M10 / SDK-8)
//
// Consumes the installed OpenOmegaSDK package purely via find_package(OpenOmegaSDK)
// and exercises all five promoted retail-independent engine layers end-to-end:
//   1. OpenOmega::omega_assets       (SpatialMeshIR / geometry IR)
//   2. OpenOmega::omega_simulation   (SimulationWorld + positioned entity stepping)
//   3. OpenOmega::omega_gameplay     (SpatialBvh, CharacterController, MissionGraphRuntime)
//   4. OpenOmega::omega_persistence  (SaveDatabase in a cleaned-up temp directory)
//   5. OpenOmega::omega_profiles     (ProfileCatalog, CharacterCatalog, CampaignProgressStore,
//                                     ComputeCampaignSummary)

#include "omega/asset/spatial_mesh_ir.h"
#include "omega/gameplay/character_controller.h"
#include "omega/gameplay/mission_graph.h"
#include "omega/gameplay/spatial_bvh.h"
#include "omega/persistence/save_database.h"
#include "omega/profiles/campaign_progress.h"
#include "omega/profiles/character_catalog.h"
#include "omega/profiles/profile_catalog.h"
#include "omega/simulation/simulation_world.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace
{
using omega::asset::Bounds3IR;
using omega::asset::Float3IR;
using omega::asset::SpatialElementKind;
using omega::asset::SpatialElementRefIR;
using omega::asset::SpatialLeafIR;
using omega::asset::SpatialMeshIR;
using omega::asset::SpatialTriangleIR;
using omega::gameplay::BuildSpatialBvh;
using omega::gameplay::CharacterControllerParams;
using omega::gameplay::CharacterInput;
using omega::gameplay::CharacterState;
using omega::gameplay::CollisionTriangle;
using omega::gameplay::MissionCheckpointSnapshot;
using omega::gameplay::MissionGraphDefinition;
using omega::gameplay::MissionGraphRuntime;
using omega::gameplay::MissionObjectiveKind;
using omega::gameplay::MissionObjectiveNode;
using omega::gameplay::MissionObjectiveState;
using omega::gameplay::MissionOutcome;
using omega::gameplay::SpatialBvh;
using omega::gameplay::StepCharacter;
using omega::persistence::SaveDatabase;
using omega::persistence::SaveDatabaseConfig;
using omega::profiles::CampaignProgress;
using omega::profiles::CampaignProgressStore;
using omega::profiles::CampaignSummary;
using omega::profiles::CharacterCatalog;
using omega::profiles::CharacterId;
using omega::profiles::CharacterMetadata;
using omega::profiles::ComputeCampaignSummary;
using omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
using omega::profiles::MissionProgressRecord;
using omega::profiles::MissionProgressStatus;
using omega::profiles::ProfileCatalog;
using omega::profiles::ProfileId;
using omega::profiles::ProfileMetadata;
using omega::simulation::EntityTranslation;
using omega::simulation::Position3;
using omega::simulation::SimulationStepInput;
using omega::simulation::SimulationStepResult;
using omega::simulation::SimulationWorld;
using omega::simulation::SimulationWorldConfig;
using omega::simulation::Translation3;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

struct ScopedTempDirectory final
{
    std::filesystem::path path;

    explicit ScopedTempDirectory(const std::string_view tag)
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

    ScopedTempDirectory(const ScopedTempDirectory&) = delete;
    ScopedTempDirectory& operator=(const ScopedTempDirectory&) = delete;
    ScopedTempDirectory(ScopedTempDirectory&&) = delete;
    ScopedTempDirectory& operator=(ScopedTempDirectory&&) = delete;

    ~ScopedTempDirectory() noexcept
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

SpatialMeshIR BuildSyntheticArenaFloor()
{
    SpatialMeshIR mesh;
    mesh.vertices = {
        Float3IR{-50.0F, -50.0F, 0.0F},
        Float3IR{50.0F, -50.0F, 0.0F},
        Float3IR{50.0F, 50.0F, 0.0F},
        Float3IR{-50.0F, 50.0F, 0.0F},
    };
    mesh.triangles = {
        SpatialTriangleIR{.vertex_indices = {0U, 1U, 2U}},
        SpatialTriangleIR{.vertex_indices = {0U, 2U, 3U}},
    };
    mesh.leaf_triangle_references = {0U, 1U};
    mesh.leaves = {
        SpatialLeafIR{
            .bounds =
                Bounds3IR{
                    .minimum = Float3IR{-50.0F, -50.0F, 0.0F},
                    .maximum = Float3IR{50.0F, 50.0F, 0.0F},
                },
            .first_triangle_reference = 0U,
            .triangle_reference_count = 2U,
        },
    };
    mesh.root = SpatialElementRefIR{.kind = SpatialElementKind::Leaf, .index = 0U};
    return mesh;
}

std::vector<CollisionTriangle> ExtractTriangles(const SpatialMeshIR& mesh)
{
    std::vector<CollisionTriangle> triangles;
    triangles.reserve(mesh.triangles.size());
    for (const SpatialTriangleIR& tri : mesh.triangles)
    {
        triangles.push_back(CollisionTriangle{
            .a = mesh.vertices[tri.vertex_indices[0]],
            .b = mesh.vertices[tri.vertex_indices[1]],
            .c = mesh.vertices[tri.vertex_indices[2]],
        });
    }
    return triangles;
}

void RunExternalConsumerScenario()
{
    // 1. omega_assets + omega_gameplay: spatial mesh IR -> SpatialBvh broadphase/raycast.
    const SpatialMeshIR arena_floor = BuildSyntheticArenaFloor();
    const std::vector<CollisionTriangle> collision = ExtractTriangles(arena_floor);
    Check(collision.size() == 2U, "synthetic floor produces 2 collision triangles");

    auto bvh_result = BuildSpatialBvh(arena_floor);
    Check(bvh_result.has_value() && bvh_result->triangle_count() == 2U,
          "SpatialBvh builds from synthetic SpatialMeshIR");
    if (!bvh_result)
    {
        return;
    }
    const SpatialBvh bvh = std::move(*bvh_result);

    const auto ray_hit =
        bvh.Raycast(Float3IR{0.0F, 0.0F, 5.0F}, Float3IR{0.0F, 0.0F, -1.0F}, 10.0F);
    Check(ray_hit.has_value() && ray_hit->distance > 4.99F && ray_hit->distance < 5.01F,
          "SpatialBvh raycast intersects synthetic floor at distance 5");

    std::vector<std::uint32_t> overlapping;
    bvh.QueryAabb(Float3IR{-2.0F, -2.0F, -1.0F}, Float3IR{2.0F, 2.0F, 1.0F}, overlapping);
    Check(!overlapping.empty(), "SpatialBvh AABB query finds overlapping floor triangles");

    // 2. omega_simulation: deterministic SimulationWorld entity & position advancement.
    auto world_result = SimulationWorld::Create(SimulationWorldConfig{
        .fixed_step = std::chrono::milliseconds{16},
        .maximum_entities = 8U,
        .maximum_positioned_entities = 8U,
    });
    Check(world_result.has_value(), "SimulationWorld::Create succeeds");
    if (!world_result)
    {
        return;
    }
    SimulationWorld world = std::move(*world_result);

    auto actor_entity = world.CreatePositionedEntity(Position3{.x = 0, .y = 0, .z = 3});
    Check(actor_entity.has_value(), "SimulationWorld creates positioned actor entity");
    if (!actor_entity)
    {
        return;
    }

    // 3. omega_gameplay: CharacterController stepping synchronized with SimulationWorld.
    CharacterState actor_state{
        .position = Float3IR{0.0F, 0.0F, 3.0F},
        .velocity = Float3IR{0.0F, 0.0F, 0.0F},
        .grounded = false,
    };
    const CharacterControllerParams controller_params{};
    constexpr int kSteps = 12;
    constexpr float kDt = 0.05F;
    for (int step = 0; step < kSteps; ++step)
    {
        actor_state = StepCharacter(
            actor_state,
            CharacterInput{.move = Float3IR{1.0F, 0.0F, 0.0F}},
            controller_params,
            collision,
            kDt);
        const SimulationStepResult step_result = world.AdvanceOneStep(SimulationStepInput{
            .translation =
                EntityTranslation{
                    .entity = *actor_entity,
                    .delta = Translation3{.dx = 2, .dy = 0, .dz = 0},
                },
        });
        Check(step_result == SimulationStepResult::Advanced, "SimulationWorld step advances");
    }

    const auto final_position = world.PositionOf(*actor_entity);
    Check(final_position.has_value() && *final_position == Position3{.x = 24, .y = 0, .z = 3},
          "SimulationWorld tracks exact translated entity position");
    Check(world.Snapshot().completed_steps == static_cast<std::uint64_t>(kSteps),
          "SimulationWorld snapshot reflects exact completed step count");
    Check(actor_state.grounded && actor_state.position.x > 0.0F,
          "CharacterController grounds on synthetic floor and advances along +X");

    // 4. omega_gameplay: MissionGraphRuntime DAG + transactional checkpoint round-trip.
    MissionGraphDefinition graph_def{};
    Check(graph_def
              .AddNode(MissionObjectiveNode{
                  .id = 100U,
                  .kind = MissionObjectiveKind::ReachZone,
                  .target_id = 1U,
                  .prerequisite_ids = {},
                  .prerequisite_count = 0U,
                  .required = true,
                  .time_limit_seconds = 0.0F,
                  .checkpoint_bit = static_cast<std::uint8_t>(0U),
              })
              .has_value(),
          "MissionGraphDefinition adds root ReachZone node");
    Check(graph_def
              .AddNode(MissionObjectiveNode{
                  .id = 200U,
                  .kind = MissionObjectiveKind::Interact,
                  .target_id = 2U,
                  .prerequisite_ids = {100U},
                  .prerequisite_count = 1U,
                  .required = true,
                  .time_limit_seconds = 0.0F,
                  .checkpoint_bit = static_cast<std::uint8_t>(1U),
              })
              .has_value(),
          "MissionGraphDefinition adds dependent Interact node");

    auto graph_result = MissionGraphRuntime::Create(graph_def);
    Check(graph_result.has_value(), "MissionGraphRuntime::Create succeeds");
    if (!graph_result)
    {
        return;
    }
    MissionGraphRuntime mission_graph = std::move(*graph_result);

    Check(mission_graph.Step(0.6F) == MissionOutcome::InProgress,
          "MissionGraphRuntime remains InProgress while root objective is active");
    Check(mission_graph.NotifyZoneReached(1U) == 1U,
          "MissionGraphRuntime completes ReachZone objective 100");
    Check(mission_graph.StateOf(100U) == MissionObjectiveState::Completed &&
              mission_graph.StateOf(200U) == MissionObjectiveState::Active &&
              mission_graph.CheckpointMask() == 0x1U,
          "MissionGraphRuntime unlocks dependent node and records checkpoint bit 0");

    const MissionCheckpointSnapshot phase1_snapshot = mission_graph.CaptureCheckpoint();
    MissionCheckpointSnapshot tampered_snapshot = phase1_snapshot;
    tampered_snapshot.topology_fingerprint ^= 0x1ULL;
    Check(!mission_graph.RestoreCheckpoint(tampered_snapshot).has_value(),
          "MissionGraphRuntime rejects tampered checkpoint snapshot fail-closed");

    Check(mission_graph.NotifyInteracted(2U) == 1U &&
              mission_graph.Outcome() == MissionOutcome::Succeeded &&
              mission_graph.CheckpointMask() == 0x3U,
          "MissionGraphRuntime completes Interact objective and reaches Succeeded");

    Check(mission_graph.RestoreCheckpoint(phase1_snapshot).has_value() &&
              mission_graph.Outcome() == MissionOutcome::InProgress &&
              mission_graph.StateOf(200U) == MissionObjectiveState::Active &&
              mission_graph.CheckpointMask() == 0x1U,
          "MissionGraphRuntime restores phase-1 checkpoint deterministically");
    Check(mission_graph.NotifyInteracted(2U) == 1U &&
              mission_graph.Outcome() == MissionOutcome::Succeeded &&
              mission_graph.CheckpointMask() == 0x3U,
          "MissionGraphRuntime re-completes mission cleanly after checkpoint restore");
    const std::uint32_t checkpoint_mask = mission_graph.CheckpointMask();

    // 5. omega_persistence + omega_profiles: durable SaveDatabase, catalogs,
    //    CampaignProgressStore round-trip, and ComputeCampaignSummary.
    ScopedTempDirectory temp_dir("sdk8-external-consumer");
    SaveDatabaseConfig db_config;
    db_config.directory = temp_dir.path;
    db_config.limits.max_key_bytes = kCampaignProgressRecommendedMaxKeyBytes;

    const ProfileId profile_id = ProfileId::FromBytes(
        {0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18,
         0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20});
    const CharacterId character_id = CharacterId::FromBytes(
        {0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38,
         0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40});

    std::uint64_t expected_revision = 0U;
    {
        auto db_result = SaveDatabase::Open(db_config);
        Check(db_result.has_value(), "SaveDatabase::Open succeeds in isolated temp dir");
        if (!db_result)
        {
            return;
        }
        SaveDatabase& db = *db_result;

        ProfileCatalog profiles(db);
        Check(profiles
                  .Create(profile_id, ProfileMetadata{.display_name = "ExternalSdkProfile",
                                                      .created_unix_milliseconds = 1'000U,
                                                      .modified_unix_milliseconds = 1'000U})
                  .has_value(),
              "ProfileCatalog creates profile");

        CharacterCatalog characters(db);
        Check(characters
                  .Create(profile_id, character_id,
                          CharacterMetadata{.display_name = "ExternalSdkRunner",
                                            .created_unix_milliseconds = 2'000U,
                                            .modified_unix_milliseconds = 2'000U})
                  .has_value(),
              "CharacterCatalog creates character");

        CampaignProgressStore progress_store(db);
        auto save_result = progress_store.Save(
            profile_id, character_id,
            CampaignProgress{
                .missions =
                    {
                        MissionProgressRecord{
                            .mission_slot = 0U,
                            .status = MissionProgressStatus::Completed,
                            .best_score = 2'400U,
                            .best_time_milliseconds = 4'000U,
                            .checkpoint_mask = checkpoint_mask,
                        },
                        MissionProgressRecord{
                            .mission_slot = 1U,
                            .status = MissionProgressStatus::Unlocked,
                            .best_score = 0U,
                            .best_time_milliseconds = 0U,
                            .checkpoint_mask = 0U,
                        },
                    },
                .updated_unix_milliseconds = 5'000U,
            });
        Check(save_result.has_value(), "CampaignProgressStore::Save succeeds");
        if (!save_result)
        {
            return;
        }
        expected_revision = save_result->revision;
    }

    {
        auto reopened = SaveDatabase::Open(db_config);
        Check(reopened.has_value(), "SaveDatabase::Open reopens persisted database");
        if (!reopened)
        {
            return;
        }

        CampaignProgressStore progress_store(*reopened);
        auto loaded = progress_store.Load(profile_id, character_id);
        Check(loaded.has_value() && loaded->has_value() &&
                  (*loaded)->revision == expected_revision,
              "CampaignProgressStore::Load recovers saved revision");
        if (!loaded || !*loaded)
        {
            return;
        }

        const CampaignSummary summary = ComputeCampaignSummary((*loaded)->progress);
        Check(summary.total_missions_recorded == 2U &&
                  summary.completed_missions == 1U &&
                  summary.unlocked_missions == 1U &&
                  summary.total_checkpoints_reached == 2U &&
                  summary.total_objectives_completed == 2U &&
                  summary.total_best_score == 2'400U &&
                  summary.total_play_milliseconds == 4'000U &&
                  summary.total_play_seconds == 4U,
              "ComputeCampaignSummary aggregates persisted campaign records accurately");
    }
}
} // namespace

int main()
{
    RunExternalConsumerScenario();
    if (g_failures != 0)
    {
        std::cerr << g_failures << " external consumer SDK check failure(s)\n";
        return 1;
    }
    std::cout << "openomega_sdk8_external_consumer: all checks passed\n";
    return 0;
}
