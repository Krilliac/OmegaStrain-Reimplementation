// M10 Retail-Independent Engine Proof Sample (SDK-8)
//
// Proves that OpenOmega's promoted engine libraries (omega_assets,
// omega_simulation, omega_gameplay, omega_persistence, omega_profiles) compose
// an end-to-end synthetic micro-scenario — spatial geometry + SpatialBvh
// broadphase/raycast, validated skeletal ModelIR/PoseIR/ClipIR & MonoPcm16IR
// asset IRs, fixed-step simulation, character controller, inventory loadout,
// stealth noise & zero-heap BallisticProjectilePool/splash physics, NPC
// vision/AI, hitscan combat, MissionGraphRuntime objective DAG + transactional
// checkpoints, legacy mission triggers/objectives, and durable OOCAMP01
// campaign progress persistence — with ZERO retail formats, content loaders,
// core wrappers, frontend presentation, runtime, or SDL dependencies in its
// link graph.

#include "omega/asset/audio_ir.h"
#include "omega/asset/model_ir.h"
#include "omega/asset/spatial_mesh_ir.h"
#include "omega/gameplay/character_controller.h"
#include "omega/gameplay/combat.h"
#include "omega/gameplay/inventory_loadout.h"
#include "omega/gameplay/mission_data.h"
#include "omega/gameplay/mission_graph.h"
#include "omega/gameplay/mission_trigger.h"
#include "omega/gameplay/npc_ai.h"
#include "omega/gameplay/objective_tracker.h"
#include "omega/gameplay/spatial_bvh.h"
#include "omega/gameplay/stealth_cover.h"
#include "omega/persistence/save_database.h"
#include "omega/profiles/campaign_progress.h"
#include "omega/profiles/character_catalog.h"
#include "omega/profiles/profile_catalog.h"
#include "omega/simulation/simulation_world.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
using omega::asset::Bounds3IR;
using omega::asset::ClipIR;
using omega::asset::ClipKeyframeIR;
using omega::asset::Float3IR;
using omega::asset::JointIR;
using omega::asset::kIdentityMatrix4x4IR;
using omega::asset::ModelIR;
using omega::asset::MonoPcm16IR;
using omega::asset::PoseIR;
using omega::asset::SkeletonIR;
using omega::asset::SkinInfluenceIR;
using omega::asset::SpatialElementKind;
using omega::asset::SpatialElementRefIR;
using omega::asset::SpatialLeafIR;
using omega::asset::SpatialMeshIR;
using omega::asset::SpatialTriangleIR;
using omega::gameplay::ApplyDamageToHealth;
using omega::gameplay::AdvanceObjectives;
using omega::gameplay::BallisticProjectilePool;
using omega::gameplay::BuildSpatialBvh;
using omega::gameplay::CharacterControllerParams;
using omega::gameplay::CharacterInput;
using omega::gameplay::CharacterState;
using omega::gameplay::CollisionTriangle;
using omega::gameplay::CoverHeight;
using omega::gameplay::CoverSegment;
using omega::gameplay::DefaultNoiseRadius;
using omega::gameplay::EquipItem;
using omega::gameplay::EvaluateCoverSnap;
using omega::gameplay::EvaluateMissionOutcome;
using omega::gameplay::EvaluateNoiseStimulus;
using omega::gameplay::FireActiveWeapon;
using omega::gameplay::HealthState;
using omega::gameplay::InitialObjectiveState;
using omega::gameplay::InventoryItem;
using omega::gameplay::InventoryItemSpec;
using omega::gameplay::InventoryLoadout;
using omega::gameplay::IsFireBlockedByCover;
using omega::gameplay::LoadoutSlot;
using omega::gameplay::MissionCheckpointSnapshot;
using omega::gameplay::MissionData;
using omega::gameplay::MissionGraphDefinition;
using omega::gameplay::MissionGraphRuntime;
using omega::gameplay::MissionObjectiveKind;
using omega::gameplay::MissionObjectiveNode;
using omega::gameplay::MissionObjectiveState;
using omega::gameplay::MissionOutcome;
using omega::gameplay::MissionTrigger;
using omega::gameplay::NpcAwarenessParams;
using omega::gameplay::NpcAwarenessState;
using omega::gameplay::NpcSeesPlayer;
using omega::gameplay::NpcState;
using omega::gameplay::NpcVisionParams;
using omega::gameplay::ObjectiveChoice;
using omega::gameplay::ObjectiveDef;
using omega::gameplay::ObjectiveEvent;
using omega::gameplay::ObjectiveKind;
using omega::gameplay::PickupItem;
using omega::gameplay::ProjectileDesc;
using omega::gameplay::ProjectileEvent;
using omega::gameplay::ProjectileEventKind;
using omega::gameplay::ProjectileKind;
using omega::gameplay::QuerySplashRadius;
using omega::gameplay::ReloadActiveWeapon;
using omega::gameplay::ResolveHitscan;
using omega::gameplay::SpatialBvh;
using omega::gameplay::SplashHit;
using omega::gameplay::StealthNoiseEvent;
using omega::gameplay::StealthNoiseKind;
using omega::gameplay::StepCharacter;
using omega::gameplay::StepMissionTriggers;
using omega::gameplay::StepNpcAwarenessLoop;
using omega::persistence::SaveDatabase;
using omega::persistence::SaveDatabaseConfig;
using omega::profiles::CampaignProgress;
using omega::profiles::CampaignProgressStore;
using omega::profiles::CharacterCatalog;
using omega::profiles::CharacterId;
using omega::profiles::CharacterMetadata;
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

struct TempDir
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

SpatialMeshIR BuildSyntheticFloorMesh()
{
    SpatialMeshIR mesh;
    mesh.vertices = {
        Float3IR{-100.0F, -100.0F, 0.0F},
        Float3IR{100.0F, -100.0F, 0.0F},
        Float3IR{100.0F, 100.0F, 0.0F},
        Float3IR{-100.0F, 100.0F, 0.0F},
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
                    .minimum = Float3IR{-100.0F, -100.0F, 0.0F},
                    .maximum = Float3IR{100.0F, 100.0F, 0.0F},
                },
            .first_triangle_reference = 0U,
            .triangle_reference_count = 2U,
        },
    };
    mesh.root = SpatialElementRefIR{.kind = SpatialElementKind::Leaf, .index = 0U};
    return mesh;
}

std::vector<CollisionTriangle> ExtractCollisionTriangles(const SpatialMeshIR& mesh)
{
    std::vector<CollisionTriangle> out;
    out.reserve(mesh.triangles.size());
    for (const SpatialTriangleIR& tri : mesh.triangles)
    {
        out.push_back(CollisionTriangle{
            .a = mesh.vertices[tri.vertex_indices[0]],
            .b = mesh.vertices[tri.vertex_indices[1]],
            .c = mesh.vertices[tri.vertex_indices[2]],
        });
    }
    return out;
}

void RunRetailIndependentMicroScenario()
{
    // 1. Project-authored SpatialMeshIR -> collision triangles + SpatialBvh.
    const SpatialMeshIR floor_mesh = BuildSyntheticFloorMesh();
    const std::vector<CollisionTriangle> collision = ExtractCollisionTriangles(floor_mesh);
    Check(collision.size() == 2U, "synthetic SpatialMeshIR produces 2 floor triangles");

    auto bvh_res = BuildSpatialBvh(floor_mesh);
    Check(bvh_res.has_value() && bvh_res->triangle_count() == 2U,
          "SpatialBvh builds deterministically from synthetic SpatialMeshIR");
    if (!bvh_res)
        return;
    const SpatialBvh floor_bvh = std::move(*bvh_res);
    const auto floor_hit =
        floor_bvh.Raycast(Float3IR{0.0F, 0.0F, 4.0F}, Float3IR{0.0F, 0.0F, -1.0F}, 10.0F);
    Check(floor_hit.has_value() && floor_hit->distance > 3.99F && floor_hit->distance < 4.01F,
          "SpatialBvh downward raycast hits synthetic floor at distance 4");
    std::vector<std::uint32_t> overlap_indices;
    floor_bvh.QueryAabb(Float3IR{-5.0F, -5.0F, -1.0F}, Float3IR{5.0F, 5.0F, 1.0F}, overlap_indices);
    Check(!overlap_indices.empty(), "SpatialBvh AABB query reports overlapping floor triangles");

    // 1b. Project-authored skeletal ModelIR/PoseIR/ClipIR and MonoPcm16IR asset IRs.
    SkeletonIR actor_skeleton;
    actor_skeleton.joints.push_back(JointIR{
        .name = "root",
        .parent_index = std::nullopt,
        .local_bind_transform = kIdentityMatrix4x4IR,
    });
    actor_skeleton.joints.push_back(JointIR{
        .name = "torso",
        .parent_index = 0U,
        .local_bind_transform = kIdentityMatrix4x4IR,
    });

    ModelIR actor_model;
    actor_model.mesh.positions = {
        Float3IR{0.0F, 0.0F, 0.0F},
        Float3IR{0.5F, 0.0F, 0.0F},
        Float3IR{0.0F, 0.0F, 1.8F},
    };
    actor_model.mesh.triangle_indices = {0U, 1U, 2U};
    actor_model.skeleton = actor_skeleton;
    actor_model.skin_influences = std::vector<SkinInfluenceIR>{
        SkinInfluenceIR{.joint_indices = {0U, 0U, 0U, 0U}, .weights = {1.0F, 0.0F, 0.0F, 0.0F}, .used_influences = 1U},
        SkinInfluenceIR{.joint_indices = {0U, 0U, 0U, 0U}, .weights = {1.0F, 0.0F, 0.0F, 0.0F}, .used_influences = 1U},
        SkinInfluenceIR{.joint_indices = {1U, 0U, 0U, 0U}, .weights = {1.0F, 0.0F, 0.0F, 0.0F}, .used_influences = 1U},
    };
    const PoseIR bind_pose{.joint_local_transforms = {kIdentityMatrix4x4IR, kIdentityMatrix4x4IR}};
    const ClipIR idle_clip{
        .name = "proof_idle",
        .keyframes =
            {
                ClipKeyframeIR{.sample_time = 0.0F, .pose = bind_pose},
                ClipKeyframeIR{.sample_time = 1.0F, .pose = bind_pose},
            },
    };
    Check(actor_model.skeleton.has_value() && actor_model.skeleton->joints.size() == 2U &&
              actor_model.skin_influences.has_value() &&
              actor_model.skin_influences->size() == actor_model.mesh.positions.size() &&
              idle_clip.keyframes.size() == 2U,
          "synthetic rigged ModelIR/SkeletonIR/PoseIR/ClipIR values compose cleanly");

    const MonoPcm16IR synthetic_cue{
        .sample_rate_hz = 22050U,
        .samples = {0, 1200, 2400, 1200, 0, -1200, -2400, -1200},
    };
    Check(synthetic_cue.sample_rate_hz == 22050U && synthetic_cue.samples.size() == 8U,
          "synthetic MonoPcm16IR cue carries valid PCM samples");

    // 2. Deterministic SimulationWorld with player and NPC entities.
    auto world_res = SimulationWorld::Create(SimulationWorldConfig{
        .fixed_step = std::chrono::milliseconds{16},
        .maximum_entities = 16U,
        .maximum_positioned_entities = 16U,
    });
    Check(world_res.has_value(), "SimulationWorld::Create succeeds");
    if (!world_res)
        return;
    SimulationWorld world = std::move(*world_res);

    auto player_entity = world.CreatePositionedEntity(Position3{0, 0, 4});
    auto npc_entity = world.CreatePositionedEntity(Position3{60, 0, 4});
    Check(player_entity.has_value() && npc_entity.has_value(),
          "player and NPC positioned entities created");
    if (!player_entity || !npc_entity)
        return;

    // 3. Tactical InventoryLoadout setup (synthetic project-owned weapon).
    InventoryLoadout loadout{};
    auto picked = PickupItem(
        loadout,
        InventoryItem{
            .spec =
                InventoryItemSpec{
                    .item_id = 1U,
                    .slot = LoadoutSlot::Primary,
                    .magazine_capacity = 4U,
                    .max_reserve_ammo = 16U,
                    .max_uses = 0U,
                    .base_damage = 60.0F,
                },
            .magazine_ammo = 1U,
            .reserve_ammo = 8U,
            .uses_remaining = 0U,
        });
    Check(picked.has_value(), "loadout pickup succeeds");
    if (!picked)
        return;
    auto equipped = EquipItem(*picked, 1U);
    Check(equipped.has_value(), "loadout equip succeeds");
    if (!equipped)
        return;
    loadout = *equipped;

    // 4. Project-authored mission objectives & trigger volume.
    constexpr std::array<ObjectiveDef, 2U> kObjectives{
        ObjectiveDef{
            .id = 10U,
            .menu_key = "proof_obj_reach_zone",
            .map_key = "proof_map_zone",
            .voice_cue = "",
            .kind = ObjectiveKind::Primary,
        },
        ObjectiveDef{
            .id = 20U,
            .menu_key = "proof_obj_neutralize_target",
            .map_key = "proof_map_target",
            .voice_cue = "",
            .kind = ObjectiveKind::Primary,
        },
    };
    const MissionData mission{.label = "M10SyntheticProof", .objectives = kObjectives};
    auto obj_state = InitialObjectiveState(mission);
    auto act1 = AdvanceObjectives(
        mission, obj_state, ObjectiveEvent{.choice = ObjectiveChoice::Add, .id = 10U});
    Check(act1.has_value(), "activate objective 10");
    if (!act1)
        return;
    auto act2 = AdvanceObjectives(
        mission, act1->state, ObjectiveEvent{.choice = ObjectiveChoice::Add, .id = 20U});
    Check(act2.has_value(), "activate objective 20");
    if (!act2)
        return;
    obj_state = act2->state;

    // 4b. Deterministic multi-phase MissionGraphRuntime DAG + checkpoint verification.
    MissionGraphDefinition graph_def{};
    Check(graph_def
              .AddNode(MissionObjectiveNode{
                  .id = 10U,
                  .kind = MissionObjectiveKind::ReachZone,
                  .target_id = 1U,
                  .prerequisite_ids = {},
                  .prerequisite_count = 0U,
                  .required = true,
                  .time_limit_seconds = 0.0F,
                  .checkpoint_bit = static_cast<std::uint8_t>(0U),
              })
              .has_value(),
          "add phase-1 ReachZone node to MissionGraphDefinition");
    Check(graph_def
              .AddNode(MissionObjectiveNode{
                  .id = 20U,
                  .kind = MissionObjectiveKind::EliminateGroup,
                  .target_id = 1U,
                  .prerequisite_ids = {10U},
                  .prerequisite_count = 1U,
                  .required = true,
                  .time_limit_seconds = 0.0F,
                  .checkpoint_bit = static_cast<std::uint8_t>(1U),
              })
              .has_value(),
          "add phase-2 EliminateGroup node to MissionGraphDefinition");
    Check(graph_def
              .AddNode(MissionObjectiveNode{
                  .id = 30U,
                  .kind = MissionObjectiveKind::OptionalBonus,
                  .target_id = 1U,
                  .prerequisite_ids = {10U},
                  .prerequisite_count = 1U,
                  .required = false,
                  .time_limit_seconds = 0.0F,
                  .checkpoint_bit = static_cast<std::uint8_t>(2U),
              })
              .has_value(),
          "add phase-2 OptionalBonus node to MissionGraphDefinition");

    auto graph_res = MissionGraphRuntime::Create(graph_def);
    Check(graph_res.has_value(), "MissionGraphRuntime::Create succeeds");
    if (!graph_res)
        return;
    MissionGraphRuntime mission_graph = std::move(*graph_res);
    Check(mission_graph.ActivePhase() == 0U &&
              mission_graph.StateOf(10U) == MissionObjectiveState::Active &&
              mission_graph.StateOf(20U) == MissionObjectiveState::Locked,
          "MissionGraphRuntime starts with root node active and dependent node locked");

    std::array<MissionTrigger, 1U> triggers{
        MissionTrigger{
            .objective_id = 10U,
            .position = Float3IR{20.0F, 0.0F, 4.0F},
            .radius = 6.0F,
            .choice = ObjectiveChoice::Pass,
            .fired = false,
        },
    };

    // 5. Step CharacterController + SimulationWorld + MissionTrigger + NpcAi.
    CharacterState player_state{
        .position = Float3IR{0.0F, 0.0F, 4.0F},
        .velocity = Float3IR{0.0F, 0.0F, 0.0F},
        .grounded = false,
    };
    const CharacterControllerParams move_params{};
    const Float3IR npc_pos{60.0F, 0.0F, 4.0F};
    const Float3IR npc_facing{-1.0F, 0.0F, 0.0F};
    NpcAwarenessState npc_awareness{};
    const NpcVisionParams vision_params{};
    const NpcAwarenessParams awareness_params{};

    constexpr float kDt = 0.05F;
    for (int step = 0; step < 20; ++step)
    {
        player_state = StepCharacter(
            player_state,
            CharacterInput{.move = Float3IR{1.0F, 0.0F, 0.0F}},
            move_params,
            collision,
            kDt);
        const SimulationStepResult sim_res = world.AdvanceOneStep(SimulationStepInput{
            .translation =
                EntityTranslation{
                    .entity = *player_entity,
                    .delta = Translation3{.dx = 1, .dy = 0, .dz = 0},
                },
        });
        Check(sim_res == SimulationStepResult::Advanced, "SimulationWorld advances step");

        const auto trig_res =
            StepMissionTriggers(mission, obj_state, triggers, player_state.position);
        obj_state = trig_res.state;

        const bool sees = NpcSeesPlayer(
            npc_pos, npc_facing, player_state.position, vision_params, collision);
        npc_awareness = StepNpcAwarenessLoop(
            npc_awareness, sees, player_state.position, awareness_params, kDt);
    }

    Check(player_state.grounded, "player character grounds on synthetic SpatialMeshIR floor");
    Check(triggers[0].fired, "player movement fired reach-zone MissionTrigger");
    Check(npc_awareness.state == NpcState::Alerted || npc_awareness.state == NpcState::Chasing,
          "NPC vision and awareness escalated during micro-scenario");

    // Advance MissionGraphRuntime through phase 1, verify checkpoint capture/restore
    // round-trip and fail-closed tampered-snapshot rejection.
    Check(mission_graph.Step(1.0F) == MissionOutcome::InProgress,
          "MissionGraphRuntime steps elapsed time deterministically");
    Check(mission_graph.NotifyZoneReached(1U) == 1U,
          "MissionGraphRuntime completes ReachZone objective 10");
    Check(mission_graph.StateOf(10U) == MissionObjectiveState::Completed &&
              mission_graph.StateOf(20U) == MissionObjectiveState::Active &&
              mission_graph.StateOf(30U) == MissionObjectiveState::Active &&
              mission_graph.CheckpointMask() == 0x1U,
          "MissionGraphRuntime unlocks phase-2 nodes and sets checkpoint bit 0");

    const MissionCheckpointSnapshot phase1_checkpoint = mission_graph.CaptureCheckpoint();
    MissionCheckpointSnapshot tampered_checkpoint = phase1_checkpoint;
    tampered_checkpoint.topology_fingerprint ^= 0x1ULL;
    Check(!mission_graph.RestoreCheckpoint(tampered_checkpoint).has_value(),
          "MissionGraphRuntime rejects tampered checkpoint fail-closed");

    Check(mission_graph.NotifyOptionalBonusCompleted(1U) == 1U,
          "MissionGraphRuntime completes optional bonus objective 30");
    Check(mission_graph.RestoreCheckpoint(phase1_checkpoint).has_value() &&
              mission_graph.StateOf(30U) == MissionObjectiveState::Active &&
              mission_graph.CheckpointMask() == 0x1U,
          "MissionGraphRuntime restores phase-1 checkpoint deterministically");
    Check(mission_graph.NotifyOptionalBonusCompleted(1U) == 1U,
          "MissionGraphRuntime re-completes optional bonus after checkpoint restore");

    // 5b. Stealth auditory noise, tactical cover snapping/occlusion, and zero-heap
    // BallisticProjectilePool / splash query.
    const std::array<CoverSegment, 1U> cover_segments{
        CoverSegment{
            .id = 7U,
            .start = Float3IR{25.0F, -4.0F, 0.0F},
            .end = Float3IR{25.0F, 4.0F, 0.0F},
            .outward_normal = Float3IR{-1.0F, 0.0F, 0.0F},
            .height = CoverHeight::LowCover,
        },
    };
    const auto snapped =
        EvaluateCoverSnap(Float3IR{23.8F, 0.0F, 0.0F}, 0.4F, cover_segments, 2.5F);
    Check(snapped.has_value() && snapped->segment_id == 7U,
          "EvaluateCoverSnap binds actor to low cover segment");
    Check(IsFireBlockedByCover(npc_pos, Float3IR{24.0F, 0.0F, 0.0F}, cover_segments[0], true) &&
              !IsFireBlockedByCover(npc_pos, Float3IR{24.0F, 0.0F, 0.0F}, cover_segments[0], false),
          "LowCover blocks crouched incoming fire and exposes standing target");

    const auto noise = EvaluateNoiseStimulus(
        npc_pos,
        StealthNoiseEvent{
            .kind = StealthNoiseKind::UnsuppressedShot,
            .position = Float3IR{45.0F, 0.0F, 4.0F},
            .radius = DefaultNoiseRadius(StealthNoiseKind::UnsuppressedShot),
            .intensity_scale = 1.0F,
        });
    Check(noise.triggers_investigation && noise.intensity > 0.25F,
          "unsuppressed shot noise within hearing threshold triggers stealth investigation");
    const auto distant_noise = EvaluateNoiseStimulus(
        npc_pos,
        StealthNoiseEvent{
            .kind = StealthNoiseKind::Footstep,
            .position = Float3IR{0.0F, 0.0F, 4.0F},
            .radius = DefaultNoiseRadius(StealthNoiseKind::Footstep),
            .intensity_scale = 1.0F,
        });
    Check(!distant_noise.triggers_investigation && distant_noise.intensity == 0.0F,
          "distant footstep outside hearing radius does not trigger investigation");

    BallisticProjectilePool projectiles;
    const auto grenade = projectiles.Spawn(ProjectileDesc{
        .kind = ProjectileKind::ArcingThrowable,
        .position = Float3IR{55.0F, 0.0F, 2.0F},
        .velocity = Float3IR{2.5F, 0.0F, 3.0F},
        .gravity = 9.81F,
        .max_lifetime_seconds = 3.0F,
        .fuse_seconds = 0.5F,
        .restitution = 0.4F,
        .max_bounces = 2U,
        .splash_radius = 12.0F,
        .damage = 40.0F,
        .owner_id = 1U,
    });
    Check(grenade.has_value(), "BallisticProjectilePool spawns arcing throwable");
    std::optional<Float3IR> detonation_pos;
    std::array<ProjectileEvent, 16U> proj_events{};
    for (int step = 0; step < 30 && !detonation_pos.has_value(); ++step)
    {
        const std::size_t count = projectiles.StepProjectiles(0.05F, &floor_bvh, proj_events);
        for (std::size_t i = 0U; i < count; ++i)
        {
            if (proj_events[i].kind == ProjectileEventKind::Detonated)
                detonation_pos = proj_events[i].position;
        }
    }
    Check(detonation_pos.has_value(), "arcing throwable detonates cleanly against SpatialBvh");
    if (detonation_pos.has_value())
    {
        const std::array<Float3IR, 1U> splash_targets{npc_pos};
        std::array<SplashHit, 4U> splash_hits{};
        const std::size_t hit_count =
            QuerySplashRadius(*detonation_pos, 12.0F, splash_targets, &floor_bvh, splash_hits);
        Check(hit_count == 1U && splash_hits[0].damage_scale > 0.0F,
              "QuerySplashRadius resolves detonation splash damage against NPC");
    }

    // 6. Combat engagement using InventoryLoadout (fire -> reload -> fire) + ResolveHitscan.
    HealthState npc_health{.hitpoints = 100.0F, .alive = true};
    const std::array<Float3IR, 1U> targets{npc_pos};
    std::array<bool, 1U> alive_flags{true};

    auto shot1 = FireActiveWeapon(loadout);
    Check(shot1.has_value(), "first loadout shot succeeds");
    if (!shot1)
        return;
    loadout = shot1->loadout;
    const auto hit1 = ResolveHitscan(
        player_state.position, Float3IR{1.0F, 0.0F, 0.0F}, targets, alive_flags, 4.0F, 100.0F,
        collision);
    Check(hit1.hit && hit1.target == 0U, "first hitscan strikes NPC target");
    npc_health = ApplyDamageToHealth(npc_health, shot1->damage);
    Check(npc_health.alive && npc_health.hitpoints == 40.0F, "NPC takes 60 damage");

    auto reloaded = ReloadActiveWeapon(loadout);
    Check(reloaded.has_value() && reloaded->rounds_loaded == 4U, "loadout reloads from reserve");
    if (!reloaded)
        return;
    loadout = reloaded->loadout;

    auto shot2 = FireActiveWeapon(loadout);
    Check(shot2.has_value(), "second loadout shot after reload succeeds");
    if (!shot2)
        return;
    loadout = shot2->loadout;
    const auto hit2 = ResolveHitscan(
        player_state.position, Float3IR{1.0F, 0.0F, 0.0F}, targets, alive_flags, 4.0F, 100.0F,
        collision);
    Check(hit2.hit && hit2.target == 0U, "second hitscan strikes NPC target");
    npc_health = ApplyDamageToHealth(npc_health, shot2->damage);
    Check(!npc_health.alive && npc_health.hitpoints == 0.0F, "NPC neutralized at 0 HP");

    // Complete second primary objective and verify MissionOutcome::Succeeded
    // in both legacy ObjectiveTracker and MissionGraphRuntime.
    auto pass2 = AdvanceObjectives(
        mission, obj_state, ObjectiveEvent{.choice = ObjectiveChoice::Pass, .id = 20U});
    Check(pass2.has_value(), "pass objective 20 succeeds");
    if (!pass2)
        return;
    obj_state = pass2->state;
    Check(EvaluateMissionOutcome(mission, obj_state) == MissionOutcome::Succeeded,
          "EvaluateMissionOutcome reaches Succeeded");

    Check(mission_graph.NotifyGroupEliminated(1U) == 1U,
          "MissionGraphRuntime completes EliminateGroup objective 20");
    Check(mission_graph.Outcome() == MissionOutcome::Succeeded &&
              mission_graph.CheckpointMask() == 0x7U,
          "MissionGraphRuntime reaches Succeeded with checkpoint mask 0x7");
    const std::uint32_t persisted_checkpoint_mask = mission_graph.CheckpointMask();

    // 7. Persist completed mission through SaveDatabase + CampaignProgressStore and reload.
    TempDir temp_dir("m10-engine-proof");
    SaveDatabaseConfig db_cfg;
    db_cfg.directory = temp_dir.path;
    db_cfg.limits.max_key_bytes = kCampaignProgressRecommendedMaxKeyBytes;

    const ProfileId profile_id = ProfileId::FromBytes(
        {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
         0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10});
    const CharacterId character_id = CharacterId::FromBytes(
        {0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28,
         0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30});

    std::uint64_t expected_rev = 0U;
    {
        auto db_res = SaveDatabase::Open(db_cfg);
        Check(db_res.has_value(), "open isolated proof SaveDatabase");
        if (!db_res)
            return;
        SaveDatabase& db = *db_res;

        ProfileCatalog profiles(db);
        Check(profiles
                  .Create(profile_id, ProfileMetadata{.display_name = "M10ProofProfile",
                                                      .created_unix_milliseconds = 1000U,
                                                      .modified_unix_milliseconds = 1000U})
                  .has_value(),
              "create proof profile");
        CharacterCatalog characters(db);
        Check(characters
                  .Create(profile_id, character_id,
                          CharacterMetadata{.display_name = "M10ProofActor",
                                            .created_unix_milliseconds = 2000U,
                                            .modified_unix_milliseconds = 2000U})
                  .has_value(),
              "create proof character");

        CampaignProgressStore progress_store(db);
        auto saved = progress_store.Save(
            profile_id, character_id,
            CampaignProgress{
                .missions =
                    {
                        MissionProgressRecord{
                            .mission_slot = 0U,
                            .status = MissionProgressStatus::Completed,
                            .best_score = 1'500U,
                            .best_time_milliseconds = 1'000U,
                            .checkpoint_mask = persisted_checkpoint_mask,
                        },
                    },
                .updated_unix_milliseconds = 3'000U,
            });
        Check(saved.has_value(), "persist M10 mission completion");
        if (!saved)
            return;
        expected_rev = saved->revision;
    }

    {
        auto reopened = SaveDatabase::Open(db_cfg);
        Check(reopened.has_value(), "reopen proof SaveDatabase");
        if (!reopened)
            return;
        CampaignProgressStore progress_store(*reopened);
        auto loaded = progress_store.Load(profile_id, character_id);
        Check(loaded.has_value() && loaded->has_value() &&
                  (*loaded)->revision == expected_rev &&
                  (*loaded)->progress.missions.size() == 1U &&
                  (*loaded)->progress.missions[0].status == MissionProgressStatus::Completed &&
                  (*loaded)->progress.missions[0].best_score == 1'500U &&
                  (*loaded)->progress.missions[0].checkpoint_mask == persisted_checkpoint_mask,
              "reopened proof SaveDatabase retains durable OOCAMP01 completion state");
    }
}
} // namespace

int main()
{
    RunRetailIndependentMicroScenario();
    if (g_failures != 0)
    {
        std::cerr << g_failures << " M10 engine proof failure(s)\n";
        return 1;
    }
    std::cout << "omega_engine_proof_sample: all checks passed\n";
    return 0;
}
