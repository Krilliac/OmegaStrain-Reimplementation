// M10 Retail-Independent Engine Proof Sample (SDK-8)
//
// Proves that OpenOmega's promoted engine libraries (omega_assets,
// omega_simulation, omega_gameplay, omega_persistence, omega_profiles) compose
// an end-to-end synthetic micro-scenario — spatial geometry, fixed-step
// simulation, character controller, inventory loadout, NPC vision/AI, hitscan
// combat, mission triggers/objectives, and durable OOCAMP01 campaign progress
// persistence — with ZERO retail formats, content loaders, core wrappers,
// frontend presentation, or SDL dependencies in its link graph.

#include "omega/asset/spatial_mesh_ir.h"
#include "omega/gameplay/character_controller.h"
#include "omega/gameplay/combat.h"
#include "omega/gameplay/inventory_loadout.h"
#include "omega/gameplay/mission_data.h"
#include "omega/gameplay/mission_trigger.h"
#include "omega/gameplay/npc_ai.h"
#include "omega/gameplay/objective_tracker.h"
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
using omega::asset::Float3IR;
using omega::asset::SpatialElementKind;
using omega::asset::SpatialElementRefIR;
using omega::asset::SpatialLeafIR;
using omega::asset::SpatialMeshIR;
using omega::asset::SpatialTriangleIR;
using omega::gameplay::ApplyDamageToHealth;
using omega::gameplay::AdvanceObjectives;
using omega::gameplay::CharacterControllerParams;
using omega::gameplay::CharacterInput;
using omega::gameplay::CharacterState;
using omega::gameplay::CollisionTriangle;
using omega::gameplay::EquipItem;
using omega::gameplay::EvaluateMissionOutcome;
using omega::gameplay::FireActiveWeapon;
using omega::gameplay::HealthState;
using omega::gameplay::InitialObjectiveState;
using omega::gameplay::InventoryItem;
using omega::gameplay::InventoryItemSpec;
using omega::gameplay::InventoryLoadout;
using omega::gameplay::LoadoutSlot;
using omega::gameplay::MissionData;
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
using omega::gameplay::ReloadActiveWeapon;
using omega::gameplay::ResolveHitscan;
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
    // 1. Project-authored SpatialMeshIR -> collision triangles.
    const SpatialMeshIR floor_mesh = BuildSyntheticFloorMesh();
    const std::vector<CollisionTriangle> collision = ExtractCollisionTriangles(floor_mesh);
    Check(collision.size() == 2U, "synthetic SpatialMeshIR produces 2 floor triangles");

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

    // Complete second primary objective and verify MissionOutcome::Succeeded.
    auto pass2 = AdvanceObjectives(
        mission, obj_state, ObjectiveEvent{.choice = ObjectiveChoice::Pass, .id = 20U});
    Check(pass2.has_value(), "pass objective 20 succeeds");
    if (!pass2)
        return;
    obj_state = pass2->state;
    Check(EvaluateMissionOutcome(mission, obj_state) == MissionOutcome::Succeeded,
          "EvaluateMissionOutcome reaches Succeeded");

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
                            .checkpoint_mask = 0x3U,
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
                  (*loaded)->progress.missions[0].checkpoint_mask == 0x3U,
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
