#include "tactical_gameplay_session.h"
#include "tactical_mission_world.h"

#include "omega/content/actor_pose_blend.h"
#include "omega/gameplay/combat_audio_cues.h"
#include "omega/gameplay/debrief_objectives.h"
#include "omega/persistence/save_database.h"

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
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace
{
using omega::app::kMissionPlayerColliderRadius;
using omega::app::kTacticalGadgetItemId;
using omega::app::kTacticalMaxHitpoints;
using omega::app::kTacticalPrimaryItemId;
using omega::app::kTacticalSidearmItemId;
using omega::app::MissionNpcAwareness;
using omega::app::TacticalGameplaySession;
using omega::app::TacticalMissionWorld;
using omega::app::TacticalStepInput;
using omega::app::TacticalStepResult;
using omega::app::TacticalWorldStepResult;
using omega::gameplay::ApplyDamageToHealth;
using omega::gameplay::CollisionTriangle;
using omega::gameplay::GetActiveItem;
using omega::gameplay::GetEquippedItem;
using omega::gameplay::IsLoadoutValid;
using omega::gameplay::LoadoutSlot;
using omega::persistence::SaveDatabase;
using omega::persistence::SaveDatabaseConfig;
using omega::profiles::CampaignProgressStore;
using omega::profiles::CharacterCatalog;
using omega::profiles::CharacterId;
using omega::profiles::CharacterMetadata;
using omega::profiles::ComputeCampaignSummary;
using omega::profiles::IsMissionSlotUnlocked;
using omega::profiles::kCampaignProgressMaxMissions;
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

void TestMountedRadarNearestSelection()
{
    TacticalMissionWorld world;
    std::array<std::size_t, 16U> contacts{};
    Check(world.SelectRadarNpcs({}, contacts) == 0U, "empty world has no radar contacts");
    for (int i = 24; i > 0; --i)
    {
        const std::array<float, 3> point{static_cast<float>(i), 0, 0};
        world.AddPatrolNpc(point, point);
    }
    const auto count = world.SelectRadarNpcs({}, contacts);
    bool nearest = count == contacts.size();
    for (std::size_t i = 0; i < contacts.size(); ++i)
        nearest = nearest && contacts[i] == i + 8U;
    Check(nearest && world.npcs().front().character.position.x == 24.0F,
        "nearest 16 of 24 include late spawns and retain original draw order");
    Check(world.SelectRadarNpcs({}, {}) == 0U, "fully reserved radar admits no NPCs");
    Check(world.ApplyRemoteNpcDamage(23U, 100.0F, true) &&
              world.SelectRadarNpcs({}, std::span{contacts}.first(13U)) == 13U &&
              contacts[0] == 10U && contacts[12] == 22U && contacts[13] == 21U,
        "a defeated guard drops out and reserved co-op slots stay untouched");

    TacticalMissionWorld tied;
    tied.AddPatrolNpc({10, 20, 130}, {});
    tied.AddPatrolNpc({15, 20, 30}, {});
    tied.AddPatrolNpc({13, 20, 34}, {});
    const omega::asset::Float3IR player{10, 20, 30};
    Check(tied.SelectRadarNpcs(player, std::span{contacts}.first(1U)) == 1U &&
              contacts[0] == 1U,
        "height counts toward distance and the first of two equidistant guards wins");
    Check(tied.SelectRadarNpcs(player, contacts) == 3U && contacts[0] == 0U &&
              contacts[1] == 1U && contacts[2] == 2U,
        "without overflow the original order stays intact");
}

void TestInitializeAndInactiveGuard()
{
    TacticalGameplaySession session;
    Check(!session.active, "fresh session starts inactive");
    const TacticalStepResult inactive_step =
        session.Step(TacticalStepInput{.fire_pressed = true, .move_forward = 1.0F, .step_ms = 16U});
    Check(inactive_step == TacticalStepResult{} && session.shots_fired == 0U &&
              session.mission_elapsed_ms == 0U,
        "inactive session ignores Step calls cleanly");

    session.Initialize({10.0F, -5.0F, 2.0F});
    Check(session.active && session.health.alive &&
              session.health.hitpoints == kTacticalMaxHitpoints &&
              IsLoadoutValid(session.loadout) &&
              session.loadout.active_slot == LoadoutSlot::Primary &&
              session.character.position.x == 10.0F && session.character.position.y == -5.0F &&
              session.character.position.z == 2.0F && session.character.grounded,
        "Initialize activates session with valid loadout, full health, and spawn position");

    const auto primary = GetEquippedItem(session.loadout, LoadoutSlot::Primary);
    const auto sidearm = GetEquippedItem(session.loadout, LoadoutSlot::Sidearm);
    const auto gadget = GetEquippedItem(session.loadout, LoadoutSlot::Gadget);
    Check(primary && primary->spec.item_id == kTacticalPrimaryItemId &&
              primary->magazine_ammo == 30U && primary->reserve_ammo == 120U && sidearm &&
              sidearm->spec.item_id == kTacticalSidearmItemId && sidearm->magazine_ammo == 12U &&
              sidearm->reserve_ammo == 48U && gadget &&
              gadget->spec.item_id == kTacticalGadgetItemId && gadget->uses_remaining == 3U,
        "Initialize equips tactical primary, sidearm, and gadget in slots 0..2");

    // Non-finite spawn coordinates sanitize to zero rather than propagating NaN/Inf.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    session.Initialize({nan, inf, -inf});
    Check(std::isfinite(session.character.position.x) &&
              std::isfinite(session.character.position.y) &&
              std::isfinite(session.character.position.z) &&
              session.character.position.x == 0.0F && session.character.position.y == 0.0F &&
              session.character.position.z == 0.0F,
        "Initialize sanitizes non-finite spawn coordinates to zero");
}

void TestWeaponSwitchingFireDryFireAndReload()
{
    TacticalGameplaySession session;
    session.Initialize();

    const TacticalStepResult shot1 = session.Step(TacticalStepInput{.fire_pressed = true});
    const auto primary_after_shot = GetActiveItem(session.loadout);
    Check(shot1.fired && !shot1.dry_fire && session.shots_fired == 1U && primary_after_shot &&
              primary_after_shot->magazine_ammo == 29U,
        "firing primary consumes one round and increments shots_fired");

    const TacticalStepResult to_sidearm = session.Step(TacticalStepInput{.select_sidearm = true});
    Check(to_sidearm.slot_changed && session.loadout.active_slot == LoadoutSlot::Sidearm,
        "select_sidearm switches active slot to Sidearm");

    const TacticalStepResult repeat_sidearm =
        session.Step(TacticalStepInput{.select_sidearm = true});
    Check(!repeat_sidearm.slot_changed && session.loadout.active_slot == LoadoutSlot::Sidearm,
        "re-selecting already active slot reports slot_changed == false");

    bool all_twelve_fired = true;
    for (int i = 0; i < 12; ++i)
    {
        const TacticalStepResult r = session.Step(TacticalStepInput{.fire_pressed = true});
        all_twelve_fired = all_twelve_fired && r.fired && !r.dry_fire;
    }
    Check(all_twelve_fired && session.shots_fired == 13U,
        "emptying sidearm magazine fires exactly 12 rounds");

    const TacticalStepResult dry = session.Step(TacticalStepInput{.fire_pressed = true});
    Check(!dry.fired && dry.dry_fire && session.shots_fired == 13U,
        "firing with empty magazine reports dry_fire without incrementing shots_fired");

    const TacticalStepResult reloaded = session.Step(TacticalStepInput{.reload_pressed = true});
    const auto sidearm_after_reload = GetActiveItem(session.loadout);
    Check(reloaded.reloaded && session.reloads == 1U && sidearm_after_reload &&
              sidearm_after_reload->magazine_ammo == 12U &&
              sidearm_after_reload->reserve_ammo == 36U,
        "reloading sidearm refills magazine from reserve and increments reloads");

    const TacticalStepResult full_reload = session.Step(TacticalStepInput{.reload_pressed = true});
    Check(!full_reload.reloaded && session.reloads == 1U,
        "reloading a full magazine is a clean no-op");

    const TacticalStepResult back_primary = session.Step(TacticalStepInput{.select_primary = true});
    const auto primary_reselected = GetActiveItem(session.loadout);
    Check(back_primary.slot_changed && session.loadout.active_slot == LoadoutSlot::Primary &&
              primary_reselected && primary_reselected->magazine_ammo == 29U,
        "switching back to primary preserves its remaining magazine ammo");
}

void TestGadgetConsumptionHealingAndDeathGuard()
{
    TacticalGameplaySession session;
    session.Initialize();

    session.health = ApplyDamageToHealth(session.health, 40.0F);
    Check(session.health.alive && session.health.hitpoints == 60.0F,
        "applying non-lethal damage lowers hitpoints cleanly");

    const TacticalStepResult use1 = session.Step(TacticalStepInput{.use_gadget_pressed = true});
    const auto gadget1 = GetEquippedItem(session.loadout, LoadoutSlot::Gadget);
    Check(use1.gadget_used && session.items_used == 1U && gadget1 &&
              gadget1->uses_remaining == 2U && session.health.hitpoints == 85.0F,
        "using gadget consumes one charge and restores 25 HP");

    const TacticalStepResult use2 = session.Step(TacticalStepInput{.use_gadget_pressed = true});
    Check(use2.gadget_used && session.items_used == 2U &&
              session.health.hitpoints == kTacticalMaxHitpoints,
        "second gadget use clamps healed hitpoints at 100");

    const TacticalStepResult use3 = session.Step(TacticalStepInput{.use_gadget_pressed = true});
    const TacticalStepResult use4 = session.Step(TacticalStepInput{.use_gadget_pressed = true});
    Check(use3.gadget_used && !use4.gadget_used && session.items_used == 3U,
        "gadget stops activating once all 3 charges are exhausted");

    session.health = ApplyDamageToHealth(session.health, 200.0F);
    const std::uint32_t elapsed_before_death = session.mission_elapsed_ms;
    const TacticalStepResult dead_step = session.Step(TacticalStepInput{
        .fire_pressed = true, .move_forward = 1.0F, .step_ms = 32U});
    Check(!session.health.alive && dead_step == TacticalStepResult{} &&
              session.mission_elapsed_ms == elapsed_before_death,
        "dead actor ignores further TacticalGameplaySession::Step calls");
}

void TestLocomotionStancesAndElapsedSaturation()
{
    TacticalGameplaySession walk;
    walk.Initialize();
    static_cast<void>(walk.Step(TacticalStepInput{.move_forward = 1.0F, .step_ms = 100U}));

    TacticalGameplaySession crouch;
    crouch.Initialize();
    static_cast<void>(crouch.Step(
        TacticalStepInput{.move_forward = 1.0F, .sprint_held = true, .crouch_held = true, .step_ms = 100U}));

    TacticalGameplaySession sprint;
    sprint.Initialize();
    static_cast<void>(sprint.Step(
        TacticalStepInput{.move_forward = 1.0F, .sprint_held = true, .step_ms = 100U}));

    Check(crouch.crouching && !crouch.sprinting && sprint.sprinting && !sprint.crouching &&
              crouch.character.position.y > 0.0F &&
              crouch.character.position.y < walk.character.position.y &&
              walk.character.position.y < sprint.character.position.y,
        "crouch < walk < sprint movement speeds and crouch overrides sprint");

    // Non-finite movement input leaves character position finite.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto pos_before_nan = walk.character.position;
    static_cast<void>(
        walk.Step(TacticalStepInput{.move_forward = nan, .move_right = nan, .step_ms = 16U}));
    Check(std::isfinite(walk.character.position.x) && std::isfinite(walk.character.position.y) &&
              walk.character.position == pos_before_nan,
        "non-finite movement input is treated as zero movement");

    // Grounded jump over a real floor triangle imparts upward velocity.
    const std::array<CollisionTriangle, 1U> floor{{
        CollisionTriangle{
            .a = {.x = -50.0F, .y = -50.0F, .z = 0.0F},
            .b = {.x = 50.0F, .y = -50.0F, .z = 0.0F},
            .c = {.x = 0.0F, .y = 50.0F, .z = 0.0F},
        },
    }};
    TacticalGameplaySession jumper;
    jumper.Initialize({0.0F, 0.0F, 4.0F});
    static_cast<void>(jumper.Step(TacticalStepInput{.jump_pressed = true, .step_ms = 16U}, floor));
    Check(jumper.character.velocity.z > 0.0F,
        "grounded jump against floor triangles imparts positive vertical velocity");

    // Elapsed time saturates safely at UINT32_MAX without unsigned wraparound.
    walk.mission_elapsed_ms = std::numeric_limits<std::uint32_t>::max() - 10U;
    static_cast<void>(walk.Step(TacticalStepInput{.step_ms = 50U}));
    Check(walk.mission_elapsed_ms == std::numeric_limits<std::uint32_t>::max(),
        "mission_elapsed_ms saturates safely at UINT32_MAX");
}

void TestRecordMissionCompletionPersistence()
{
    TempDir dir("tactical-session-campaign");
    SaveDatabaseConfig cfg;
    cfg.directory = dir.path;
    cfg.limits.max_key_bytes = kCampaignProgressRecommendedMaxKeyBytes;

    auto opened = SaveDatabase::Open(cfg);
    Check(opened.has_value(), "open temporary SaveDatabase for campaign completion test");
    if (!opened)
        return;

    const ProfileId profile_id = ProfileId::FromBytes(
        {0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30});
    const CharacterId character_id = CharacterId::FromBytes(
        {0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf, 0xc0});

    ProfileCatalog profiles(*opened);
    Check(profiles
              .Create(profile_id, ProfileMetadata{.display_name = "TacticalProfile",
                                      .created_unix_milliseconds = 1000U,
                                      .modified_unix_milliseconds = 1000U})
              .has_value(),
        "create test profile");

    CharacterCatalog characters(*opened);
    Check(characters
              .Create(profile_id, character_id,
                  CharacterMetadata{.display_name = "TacticalOperative",
                      .created_unix_milliseconds = 2000U,
                      .modified_unix_milliseconds = 2000U})
              .has_value(),
        "create test character");

    CampaignProgressStore store(*opened);
    TacticalGameplaySession session;
    session.Initialize();
    session.mission_elapsed_ms = 5000U;

    // Out-of-bounds slot and missing character fail closed without marking mission_completed.
    const auto bad_slot = session.RecordMissionCompletion(
        store, profile_id, character_id, static_cast<std::uint16_t>(kCampaignProgressMaxMissions),
        0x1U, 3000U);
    Check(!bad_slot && !session.mission_completed,
        "RecordMissionCompletion rejects mission_slot >= 64");

    const CharacterId unknown_char = CharacterId::FromBytes(
        {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10});
    const auto missing_char =
        session.RecordMissionCompletion(store, profile_id, unknown_char, 0U, 0x1U, 3000U);
    Check(!missing_char && !session.mission_completed,
        "RecordMissionCompletion fails closed for unknown character");

    // 1. First completion of slot 0 at 5000ms with checkpoints 0x3.
    const auto first_save =
        session.RecordMissionCompletion(store, profile_id, character_id, 0U, 0x3U, 3000U);
    Check(first_save.has_value() && session.mission_completed,
        "first mission completion persists cleanly and latches mission_completed");

    // 2. Slower completion (9000ms) unions checkpoints (0x3 | 0x4 = 0x7) and preserves 5000ms best.
    session.mission_elapsed_ms = 9000U;
    const auto slower_save =
        session.RecordMissionCompletion(store, profile_id, character_id, 0U, 0x4U, 4000U);
    Check(slower_save.has_value(), "slower repeat completion updates checkpoint mask cleanly");
    const auto after_slower = store.Load(profile_id, character_id);
    Check(after_slower && after_slower->has_value() && (*after_slower)->progress.missions.size() == 1U &&
              (*after_slower)->progress.missions[0].status == MissionProgressStatus::Completed &&
              (*after_slower)->progress.missions[0].checkpoint_mask == 0x7U &&
              (*after_slower)->progress.missions[0].best_time_milliseconds == 5000U,
        "slower completion unions checkpoint_mask and retains faster best_time_milliseconds");

    // 3. Faster completion (3200ms) replaces best_time_milliseconds and unions 0x8 -> 0xF.
    session.mission_elapsed_ms = 3200U;
    const auto faster_save =
        session.RecordMissionCompletion(store, profile_id, character_id, 0U, 0x8U, 5000U);
    Check(faster_save.has_value(), "faster repeat completion updates best time");
    const auto after_faster = store.Load(profile_id, character_id);
    Check(after_faster && after_faster->has_value() &&
              (*after_faster)->progress.missions[0].checkpoint_mask == 0xFU &&
              (*after_faster)->progress.missions[0].best_time_milliseconds == 3200U,
        "faster completion lowers best_time_milliseconds and unions checkpoint_mask");

    // 4. Complete slot 1 as well and verify multi-level campaign summary + prereq unlock for slot 2.
    session.Initialize();
    session.mission_elapsed_ms = 4100U;
    const auto slot1_save =
        session.RecordMissionCompletion(store, profile_id, character_id, 1U, 0x1U, 6000U);
    Check(slot1_save.has_value(), "completing second mission slot succeeds");

    const auto final_loaded = store.Load(profile_id, character_id);
    Check(final_loaded && final_loaded->has_value(), "reload multi-level campaign progress");
    if (final_loaded && final_loaded->has_value())
    {
        const auto summary = ComputeCampaignSummary((*final_loaded)->progress);
        const std::array<std::uint16_t, 2U> prereqs{0U, 1U};
        Check(summary.completed_missions == 2U && summary.total_missions_recorded == 2U &&
                  IsMissionSlotUnlocked((*final_loaded)->progress, 2U, prereqs),
            "multi-level completion increments completed_missions and unlocks downstream slot");
    }
}

void TestFlatSessionClearsRetainedVerticalSpeed()
{
    for (const float vz : {-3.0F, 0.0F, 2.0F})
    {
        TacticalGameplaySession session;
        session.Initialize({0, 0, 12});
        session.character.velocity.z = vz;
        static_cast<void>(session.Step(TacticalStepInput{.step_ms = 16U}));
        Check(session.character.grounded && session.character.position.z == 12.0F &&
                  session.character.velocity.z == 0.0F,
            "flat sessions discard retained vertical speed while idle");
        session.character.velocity.z = vz;
        static_cast<void>(session.Step(TacticalStepInput{.move_forward = 1.0F, .step_ms = 16U}));
        Check(session.character.grounded && session.character.position.z == 12.0F &&
                  session.character.velocity.z == 0.0F && session.character.position.y > 0.0F,
            "flat sessions still allow horizontal travel");
    }
}

void TestUncoveredNpcSpacingSupportAndReplay()
{
    using namespace omega::app;
    using omega::asset::Float3IR;
    using omega::asset::SpatialMeshIR;
    const auto deck = [](float z) {
        SpatialMeshIR mesh{};
        mesh.vertices = {{-64, -64, z}, {64, -64, z}, {64, 64, z}, {-64, 64, z}};
        mesh.triangles.push_back({{0, 1, 2}});
        mesh.triangles.push_back({{0, 2, 3}});
        return mesh;
    };
    const auto horizontal = [](const MissionNpcEntry& a, const MissionNpcEntry& b) {
        return std::hypot(a.character.position.x - b.character.position.x,
            a.character.position.y - b.character.position.y);
    };
    for (const bool with_floor : {true, false})
    {
        TacticalMissionWorld world;
        const std::array<SpatialMeshIR, 1> floor{deck(0)};
        if (with_floor)
            world.BuildCollisionFromSpatialMeshes(floor);
        TacticalGameplaySession session;
        session.Initialize({-50, 0, kMissionPlayerColliderRadius});
        world.AddPatrolNpc({0, 0, kMissionPlayerColliderRadius}, {0, 0, kMissionPlayerColliderRadius});
        world.AddPatrolNpc({0, 0, kMissionPlayerColliderRadius}, {0, 0, kMissionPlayerColliderRadius});
        const auto checkpoint = world.CaptureCheckpoint(session);
        const auto run = [&](std::array<TacticalWorldStepResult, 25>& results, bool& supported) {
            supported = true;
            for (std::size_t step = 0; step < results.size(); ++step)
            {
                results[step] = world.StepWorld(session,
                    TacticalStepInput{.step_ms = 16U}, {-1, 0, 0}, false);
                for (const auto& npc : world.npcs())
                {
                    const auto p = npc.character.position;
                    supported = supported && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
                    if (with_floor)
                        supported = supported && npc.character.grounded &&
                            std::fabs(p.z - kMissionPlayerColliderRadius) < 0.05F;
                }
            }
            return world.CaptureCheckpoint(session);
        };
        std::array<TacticalWorldStepResult, 25> first_steps{};
        bool first_supported = false;
        const auto first = run(first_steps, first_supported);
        Check(first_supported && world.npcs().size() == 2U &&
                  horizontal(world.npcs()[0], world.npcs()[1]) >= 2.5F &&
                  world.npcs()[0].is_alive() && world.npcs()[1].is_alive(),
            with_floor
                ? "overlapping living guards separate horizontally on a supported floor within twenty-five ticks"
                : "overlapping living guards also separate in an empty diagnostic world");
        if (with_floor)
        {
            const bool restored = world.RestoreCheckpoint(session, checkpoint);
            Check(restored, "the overlapping-guard checkpoint restores before spacing replay");
            if (restored)
            {
                std::array<TacticalWorldStepResult, 25> replay_steps{};
                bool replay_supported = false;
                const auto replay = run(replay_steps, replay_supported);
                Check(replay_supported && first_steps == replay_steps && first == replay,
                    "guard spacing replays identical supported positions and step results after checkpoint restore");
            }
        }
    }
    {
        TacticalMissionWorld world;
        const std::array<SpatialMeshIR, 1> floor{deck(0)};
        world.BuildCollisionFromSpatialMeshes(floor);
        TacticalGameplaySession session;
        session.Initialize({-50, 0, kMissionPlayerColliderRadius});
        world.AddPatrolNpc({0, 0, kMissionPlayerColliderRadius}, {0, 0, kMissionPlayerColliderRadius});
        world.AddPatrolNpc({0, 0, kMissionPlayerColliderRadius}, {0, 0, kMissionPlayerColliderRadius});
        auto state = world.CaptureCheckpoint(session);
        state.npcs[1].health.hitpoints = 0;
        state.npcs[1].health.alive = false;
        state.npcs[1].defeated = true;
        const bool restored = world.RestoreCheckpoint(session, state);
        Check(restored, "a defeated overlapping guard is valid for the spacing control");
        if (!restored)
            return;
        for (int step = 0; step < 25; ++step)
            static_cast<void>(world.StepWorld(session, TacticalStepInput{.step_ms = 16U}, {-1, 0, 0}, false));
        Check(std::hypot(world.npcs()[0].character.position.x, world.npcs()[0].character.position.y) < 0.01F &&
                  std::hypot(world.npcs()[1].character.position.x, world.npcs()[1].character.position.y) < 0.01F &&
                  world.npcs()[0].character.grounded &&
                  std::fabs(world.npcs()[0].character.position.z - kMissionPlayerColliderRadius) < 0.05F,
            "a defeated body neither pushes a stationary living guard nor receives a spacing impulse");
    }
    {
        TacticalMissionWorld world;
        const std::array<SpatialMeshIR, 2> floors{deck(0), deck(12)};
        world.BuildCollisionFromSpatialMeshes(floors);
        TacticalGameplaySession session;
        session.Initialize({-50, 0, kMissionPlayerColliderRadius});
        world.AddPatrolNpc({0, 0, kMissionPlayerColliderRadius}, {0, 0, kMissionPlayerColliderRadius});
        world.AddPatrolNpc({0, 0, 12 + kMissionPlayerColliderRadius}, {0, 0, 12 + kMissionPlayerColliderRadius});
        bool supported = true;
        for (int step = 0; step < 25; ++step)
        {
            static_cast<void>(world.StepWorld(session, TacticalStepInput{.step_ms = 16U}, {-1, 0, 0}, false));
            for (std::size_t i = 0; i < 2; ++i)
                supported = supported && world.npcs()[i].character.grounded &&
                    std::fabs(world.npcs()[i].character.position.z - (12.0F * static_cast<float>(i) + kMissionPlayerColliderRadius)) < 0.05F;
        }
        Check(supported && horizontal(world.npcs()[0], world.npcs()[1]) < 0.01F &&
                  std::hypot(world.npcs()[0].character.position.x, world.npcs()[0].character.position.y) < 0.01F,
            "guards on separate supported decks do not repel each other merely because their XY coordinates match");
    }
    constexpr float r = kMissionPlayerColliderRadius;
    {
        // A 250 ms step covers six units. Looking only at the final point
        // could place the moving guard on the far side of the stationary one.
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        session.Initialize({-50, 0, r});
        world.AddPatrolNpc({-3.5F, 0, r}, {30, 0, r});
        world.AddPatrolNpc({0, 0, r}, {0, 0, r});
        static_cast<void>(world.StepWorld(session, TacticalStepInput{.step_ms = 250U}, {-1, 0, 0}, false));
        const auto first_x = world.npcs()[0].character.position.x;
        Check(first_x > -3.5F && first_x <= -2.0F * r + 0.001F &&
                  std::fabs(world.npcs()[1].character.position.x) < 0.001F,
            "long steps stop at contact without crossing or displacing a stationary neighbour");
    }
    {
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        session.Initialize({-50, 0, r});
        for (const float x : {-3.3F, 0.0F, 2.0F})
            world.AddPatrolNpc({x, 0, r}, {x, 0, r});
        bool left_clear = true;
        for (int tick = 0; tick < 25; ++tick)
        {
            static_cast<void>(world.StepWorld(session,
                TacticalStepInput{.step_ms = 16U}, {-1, 0, 0}, false));
            left_clear &= horizontal(world.npcs()[0], world.npcs()[1]) >= 2.0F * r - 0.001F;
        }
        Check(left_clear && horizontal(world.npcs()[1], world.npcs()[2]) >= 2.0F * r - 0.001F,
            "resolving one overlap never pushes a guard into a previously clear neighbour");
    }
    for (const bool wall : {false, true})
    {
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        const float x = wall ? -2.0F : -0.2F;
        SpatialMeshIR floor = deck(0);
        floor.vertices[0].x = floor.vertices[3].x = x;
        if (wall)
        {
            floor.vertices.push_back({x, -64, 10});
            floor.vertices.push_back({x, 64, 10});
            floor.triangles.push_back({{0, 3, 5}});
            floor.triangles.push_back({{0, 5, 4}});
        }
        world.BuildCollisionFromSpatialMeshes(std::span<const SpatialMeshIR>(&floor, 1));
        session.Initialize({1, -40, r});
        world.AddPatrolNpc({0, 0, r}, {0, 0, r});
        world.AddPatrolNpc({0, 0, r}, {0, 0, r});
        bool safe = true;
        for (int tick = 0; tick < 25; ++tick)
        {
            const auto a = world.npcs()[0].character.position;
            const auto b = world.npcs()[1].character.position;
            static_cast<void>(world.StepWorld(session, TacticalStepInput{.step_ms = 16U}, {-1, 0, 0}, false));
            for (std::size_t i = 0; i < 2; ++i)
            {
                const auto& actor = world.npcs()[i].character;
                const auto& prev = i ? b : a;
                safe = safe && actor.grounded && actor.position.x >= x + (wall ? r : 0.0F) - 0.001F &&
                    std::fabs(actor.position.z - r) < 0.05F &&
                    std::hypot(actor.position.x - prev.x, actor.position.y - prev.y) <=
                        kMissionNpcMoveSpeed * 0.016F + 0.001F;
            }
        }
        Check(safe && horizontal(world.npcs()[0], world.npcs()[1]) >= 2.0F * r - 0.01F,
            wall ? "guard separation cannot push through a wall" :
                   "guard separation cannot push a stationary guard off a ledge");
    }
}

void TestUncoveredChasingNpcClosesToEffectiveFireRange()
{
    using namespace omega::app;
    using omega::asset::Float3IR;
    const auto seed = [](TacticalMissionWorld& world, TacticalGameplaySession& session, Float3IR player) {
        session.Initialize({player.x, player.y, player.z});
        world.AddPatrolNpc({0, 0, kMissionPlayerColliderRadius},
            {0, 0, kMissionPlayerColliderRadius});
        auto state = world.CaptureCheckpoint(session);
        auto& npc = state.npcs[0];
        npc.ai.state = omega::gameplay::NpcState::Chasing;
        npc.ai.last_seen_player_pos = player;
        npc.ai.has_last_seen = true;
        npc.ai.timer = 0;
        npc.was_alerted = true;
        npc.facing = {1, 0, 0};
        return world.RestoreCheckpoint(session, state);
    };
    const auto distance = [](const TacticalGameplaySession& session, const MissionNpcEntry& npc) {
        return std::hypot(session.character.position.x - npc.character.position.x,
            session.character.position.y - npc.character.position.y,
            session.character.position.z - npc.character.position.z);
    };
    {
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        const bool seeded = seed(world, session, {60, 0, kMissionPlayerColliderRadius});
        Check(seeded, "distant uncovered chase fixture restores a valid last-seen target");
        if (!seeded)
            return;
        const auto first = world.StepWorld(session, TacticalStepInput{.step_ms = 16U}, {-1, 0, 0}, false);
        Check(world.npcs()[0].ai.has_last_seen &&
                  world.npcs()[0].ai.state == omega::gameplay::NpcState::Chasing &&
                  world.npcs()[0].character.position.x > 0.1F &&
                  world.npcs()[0].horizontal_speed() > 0.25F && !first.npc_fired,
            "a visible uncovered chasing guard advances instead of aiming from beyond weapon range");
        bool reached = false, no_distant_fire = !first.npc_fired;
        bool suppressed = false, advanced_during_cooldown = false;
        bool aimed_while_advancing = true;
        for (int step = 0; step < 80; ++step)
        {
            const auto result = world.StepWorld(session, TacticalStepInput{.step_ms = 50U}, {-1, 0, 0}, false);
            const auto& npc = world.npcs()[0];
            const float range = distance(session, npc);
            if (range > kMissionNpcWeaponRange)
                no_distant_fire = no_distant_fire && !result.npc_fired;
            if (range <= kMissionNpcWeaponRange && range > kMissionNpcDirectHitRange)
            {
                if (result.npc_fired && !result.player_hit)
                    suppressed = true;
                if (suppressed && npc.weapon.cooldown_seconds > 0.0F && npc.horizontal_speed() > 0.25F)
                {
                    advanced_during_cooldown = true;
                    aimed_while_advancing &= npc.anim_pose() == MissionNpcAnimPose::PeekAimFire;
                }
            }
            if (range <= kMissionNpcDirectHitRange)
            {
                reached = true;
                break;
            }
        }
        Check(no_distant_fire, "pursuit never fires while outside the twenty-eight-unit weapon gate");
        Check(suppressed && advanced_during_cooldown && reached,
            "the guard fires suppressively, advances during cooldown and reaches direct-hit distance");
        Check(advanced_during_cooldown && aimed_while_advancing,
            "a guard closing the gap with a live aim timer keeps the firing pose");
        bool stopped = false, engaged = false;
        if (reached)
        {
            static_cast<void>(world.StepWorld(session, TacticalStepInput{.step_ms = 50U}, {-1, 0, 0}, false));
            const auto stop = world.npcs()[0].character.position;
            stopped = world.npcs()[0].horizontal_speed() < 0.01F;
            for (int step = 0; step < 25; ++step)
            {
                const auto result = world.StepWorld(session, TacticalStepInput{.step_ms = 50U}, {-1, 0, 0}, false);
                const auto& npc = world.npcs()[0];
                stopped = stopped && std::hypot(npc.character.position.x - stop.x,
                    npc.character.position.y - stop.y) < 0.01F;
                engaged = engaged || (result.npc_fired && result.player_hit);
                if (engaged)
                    break;
            }
        }
        Check(stopped && engaged,
            "inside direct-hit distance the guard stops and completes a damaging return-fire cycle");
    }
    {
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        const bool seeded = seed(world, session, {20, 0, kMissionPlayerColliderRadius});
        Check(seeded, "near uncovered chase fixture restores cleanly");
        if (!seeded)
            return;
        bool stationary = true, engaged = false;
        for (int step = 0; step < 25; ++step)
        {
            const auto result = world.StepWorld(session, TacticalStepInput{.step_ms = 50U}, {-1, 0, 0}, false);
            const auto& npc = world.npcs()[0];
            stationary = stationary && std::hypot(npc.character.position.x, npc.character.position.y) < 0.01F;
            engaged = engaged || (result.npc_fired && result.player_hit);
            if (engaged)
                break;
        }
        Check(stationary && engaged,
            "a guard already twenty units away keeps aiming in place and firing rather than crowding the player");
    }
    {
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        const bool seeded = seed(world, session, {20, 0, kMissionPlayerColliderRadius + 24.0F});
        Check(seeded, "off-height chase fixture restores cleanly");
        if (!seeded)
            return;
        const auto result = world.StepWorld(session, TacticalStepInput{.step_ms = 50U}, {-1, 0, 0}, false);
        Check(world.npcs()[0].ai.has_last_seen && world.npcs()[0].character.position.x > 0.1F &&
                  distance(session, world.npcs()[0]) > kMissionNpcWeaponRange && !result.npc_fired,
            "a visible guard separated vertically uses three-dimensional range and keeps pursuing without distant fire");
    }
}

void TestSessionUnderNpcReturnFireGadgetRecoveryAndTelemetryAccessors()
{
    TacticalMissionWorld world;
    // Empty world has Hidden awareness, zero counts, full armor, zero danger, and no objective target.
    Check(world.max_npc_awareness() == MissionNpcAwareness::Hidden &&
              world.collected_pickup_count() == 0U && world.defeated_npc_count() == 0U &&
              world.pop_cover_box_count() == 0U && world.player_armor() == 100U &&
              world.player_armor_percent() == 100U && world.danger_level() == 0.0F &&
              world.collision_bvh().empty() &&
              TacticalMissionWorld::PlayerColliderRadius() == kMissionPlayerColliderRadius &&
              !world.active_objective_target().has_value(),
        "empty TacticalMissionWorld reports Hidden awareness, full armor, zero danger, empty collision_bvh, zero counts, and nullopt target");

    // Stationary hostile at origin facing +X toward player at x = 16.
    world.AddPatrolNpc({0.0F, 0.0F, kMissionPlayerColliderRadius},
        {0.0F, 0.0F, kMissionPlayerColliderRadius}, 40.0F);
    world.ConfigureDefaultMissionGraph(
        {50.0F, 0.0F, kMissionPlayerColliderRadius}, {90.0F, 0.0F, kMissionPlayerColliderRadius});

    TacticalGameplaySession session;
    session.Initialize({16.0F, 0.0F, kMissionPlayerColliderRadius});

    const auto obj_target = world.active_objective_target();
    Check(obj_target.has_value() && std::fabs(obj_target->x - 50.0F) <= 1.0e-3F,
        "active_objective_target returns initial Infiltrate waypoint before combat");

    // First return-fire shot is absorbed by player armor (100 -> 92) and escalates danger_level.
    TacticalWorldStepResult armored_hit_step{};
    for (int i = 0; i < 25; ++i)
    {
        const TacticalWorldStepResult step = world.StepWorld(
            session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
        if (step.player_hit)
        {
            armored_hit_step = step;
            break;
        }
    }
    Check(armored_hit_step.npc_fired && armored_hit_step.player_hit &&
              world.max_npc_awareness() == MissionNpcAwareness::Alert &&
              world.player_armor() == 92U && session.health.hitpoints == kTacticalMaxHitpoints &&
              world.danger_level() >= 0.99F,
        "first hostile return shot depletes 8 player armor while keeping HP intact and raising danger");

    // Deplete armor to 0 and take one unarmored hit (-8 HP -> 92 HP), then heal with medkit gadget.
    omega::app::TacticalWorldSnapshot unarmored_snap = world.CaptureCheckpoint(session);
    unarmored_snap.player_armor = 0U;
    Check(world.RestoreCheckpoint(session, unarmored_snap) && world.player_armor() == 0U,
        "deplete player armor to 0 before unarmored return-fire hit");

    TacticalWorldStepResult unarmored_hit_step{};
    for (int i = 0; i < 25; ++i)
    {
        const TacticalWorldStepResult step = world.StepWorld(
            session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false);
        if (step.player_hit)
        {
            unarmored_hit_step = step;
            break;
        }
    }
    Check(unarmored_hit_step.npc_fired && unarmored_hit_step.player_hit &&
              std::fabs(session.health.hitpoints - 92.0F) <= 1.0e-3F,
        "unarmored session loses 8 HP to alerted hostile return fire");

    // Use medkit gadget to recover back to full health, then neutralize the hostile.
    const TacticalWorldStepResult heal_step = world.StepWorld(
        session, TacticalStepInput{.use_gadget_pressed = true, .step_ms = 16U},
        {-1.0F, 0.0F, 0.0F}, false);
    Check(heal_step.player_result.gadget_used && !heal_step.player_stepped_on_ground &&
              session.health.hitpoints == kTacticalMaxHitpoints,
        "using gadget medkit heals session back to full HP after NPC return fire");

    // Verify ground step flag triggers when moving on ground.
    const auto previous_y = session.character.position.y;
    const TacticalWorldStepResult move_step = world.StepWorld(
        session, TacticalStepInput{.move_forward = 1.0F, .step_ms = 16U},
        {-1.0F, 0.0F, 0.0F}, false);
    Check(move_step.player_travel[1] > 0.1F &&
              std::fabs(move_step.player_travel[1] - (session.character.position.y - previous_y)) < 1e-4F,
        "mounted travel reports this step's actual accepted displacement");
    Check(move_step.player_stepped_on_ground,
        "moving on ground sets player_stepped_on_ground");

    // Shot 1 (non-lethal, 40 -> 18 HP) and Shot 2 (lethal, 18 -> 0 HP).
    const std::array<float, 3> aim_to_npc{
        world.npcs()[0].character.position.x - session.character.position.x,
        world.npcs()[0].character.position.y - session.character.position.y,
        world.npcs()[0].character.position.z - session.character.position.z,
    };
    const TacticalWorldStepResult shot1 = world.StepWorld(
        session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim_to_npc, false);
    const TacticalWorldStepResult shot2 = world.StepWorld(
        session, TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, aim_to_npc, false);
    Check(shot1.player_hit_enemy && !shot1.player_eliminated_enemy &&
              shot2.player_hit_enemy && shot2.player_eliminated_enemy &&
              world.defeated_npc_count() == 1U && world.live_npc_count() == 0U &&
              world.max_npc_awareness() == MissionNpcAwareness::Hidden,
        "neutralizing hostile reports hit/elimination flags, increments defeated_npc_count, and drops awareness to Hidden");

    for (int i = 0; i < 20; ++i)
    {
        static_cast<void>(world.StepWorld(
            session, TacticalStepInput{.step_ms = 50U}, {-1.0F, 0.0F, 0.0F}, false));
    }
    Check(world.danger_level() == 0.0F,
        "danger_level decays cleanly to 0.0 after all hostiles are neutralized");
}

void TestMountedPlayerShotSegments()
{
    using namespace omega::app;
    using omega::asset::SpatialMeshIR;
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.02F; };
    const auto fire = [](TacticalMissionWorld& world, TacticalGameplaySession& session) {
        return world.StepWorld(session,
            TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, {1, 0, 0}, false);
    };
    const auto initialize = [](TacticalGameplaySession& session) {
        session.Initialize({0, 0, kMissionPlayerColliderRadius});
    };
    {
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        initialize(session);
        const auto idle = world.StepWorld(session, TacticalStepInput{.step_ms = 16U},
            {1, 0, 0}, false);
        Check(!idle.player_shot, "an unfired step has no player shot segment");
        const auto shot = fire(world, session);
        Check(shot.player_result.fired && shot.player_shot &&
                  near(shot.player_shot->start.x, 1.4F) &&
                  near(shot.player_shot->end.x, 25.4F) &&
                  near(shot.player_shot->end.y, 0) &&
                  near(shot.player_shot->start.z, shot.player_shot->end.z),
            "an unobstructed shot uses the finite presentation range along its actual direction");
        const auto quiet = world.StepWorld(session, TacticalStepInput{.step_ms = 16U},
            {1, 0, 0}, false);
        Check(!quiet.player_shot, "shot segments do not persist into subsequent unfired steps");
        for (int i = 1; i < 30; ++i)
            static_cast<void>(fire(world, session));
        const auto dry = fire(world, session);
        Check(dry.player_result.dry_fire && !dry.player_result.fired && !dry.player_shot,
            "an empty magazine creates no player shot segment");
    }
    {
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        initialize(session);
        // Center the synthetic NPC's target sphere at the standing shot height.
        constexpr float target_z = kMissionPlayerStandingMuzzleHeightAboveFeet -
            kMissionActorTorsoTargetHeightAboveFeet + kMissionPlayerColliderRadius;
        world.AddPatrolNpc({20, 0, target_z}, {20, 0, target_z});
        const auto shot = fire(world, session);
        Check(shot.player_hit_enemy && world.npcs()[0].health.hitpoints < 100 &&
                  shot.player_shot && near(shot.player_shot->end.x, 20 - kMissionNpcHitRadius) &&
                  near(shot.player_shot->start.x, 1.4F),
            "a clear shot damages the NPC and stops the visible segment at its first sphere contact");
    }
    {
        TacticalMissionWorld world;
        TacticalGameplaySession session;
        initialize(session);
        SpatialMeshIR mesh{};
        // Two vertical walls cross the shot. The first wall is closer than
        // the regular tracer start offset, so both visible endpoints must fit.
        for (const float x : {0.8F, 8.0F})
        {
            const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
            mesh.vertices.insert(mesh.vertices.end(),
                {{x, -20, -20}, {x, 20, -20}, {x, 20, 20}, {x, -20, 20}});
            mesh.triangles.push_back({{first, first + 1U, first + 2U}});
            mesh.triangles.push_back({{first, first + 2U, first + 3U}});
        }
        world.BuildCollisionFromSpatialMeshes(std::span<const SpatialMeshIR>(&mesh, 1));
        constexpr float target_z = kMissionPlayerStandingMuzzleHeightAboveFeet -
            kMissionActorTorsoTargetHeightAboveFeet + kMissionPlayerColliderRadius;
        world.AddPatrolNpc({20, 0, target_z}, {20, 0, target_z});
        const auto shot = fire(world, session);
        Check(shot.player_result.fired && !shot.player_hit_enemy &&
                  near(world.npcs()[0].health.hitpoints, 100) && shot.player_shot &&
                  near(shot.player_shot->end.x, 0.8F) &&
                  shot.player_shot->start.x < shot.player_shot->end.x &&
                  near(shot.player_shot->start.x,
                      (session.character.position.x + shot.player_shot->end.x) * 0.5F),
            "the first wall blocks NPC damage and keeps the entire visible shot before contact");
    }
}

void TestMountedTargetLockSelection()
{
    using namespace omega::app;
    using omega::asset::Float3IR;
    using omega::asset::SpatialMeshIR;
    constexpr float z = kMissionPlayerStandingMuzzleHeightAboveFeet -
        kMissionActorTorsoTargetHeightAboveFeet + kMissionPlayerColliderRadius;
    TacticalGameplaySession session;
    session.Initialize({0, 0, kMissionPlayerColliderRadius});
    {
        TacticalMissionWorld world;
        SpatialMeshIR wall{};
        wall.vertices = {{6, 1, 0}, {6, 5, 0}, {6, 5, 8}, {6, 1, 8}};
        wall.triangles.push_back({{0, 1, 2}});
        wall.triangles.push_back({{0, 2, 3}});
        world.BuildCollisionFromSpatialMeshes(std::span<const SpatialMeshIR>(&wall, 1));
        world.AddPatrolNpc({12, 4, z}, {12, 4, z});
        world.AddPatrolNpc({24, 0, z}, {24, 0, z});
        const auto selected = world.SelectTargetLock(session, {1, 0, 0});
        Check(selected && *selected == 1U,
            "a hidden broad candidate cannot mask a farther hittable guard");
        Check(!world.SelectTargetLock(session, {1, 0, 0}, std::nullopt, Float3IR{0, 4, 4}) &&
                  world.SelectTargetLock(session, {1, 0, 0}, std::nullopt, Float3IR{0, -4, 4}) == selected,
            "the follow camera must also have a clear segment to the guard");
        auto firing = session;
        const auto shot = world.StepWorld(firing,
            TacticalStepInput{.fire_pressed = true, .step_ms = 16U}, {1, 0, 0}, false);
        Check(selected && *selected == 1U && shot.player_result.fired && shot.hit_npc &&
                  world.npcs()[0].health.hitpoints == 100.0F &&
                  world.npcs()[1].health.hitpoints < 100.0F && shot.player_shot &&
                  std::fabs(shot.player_shot->end.y) < 1e-4F,
            "the target indicator agrees with the real shot without steering its direction");
        Check(!world.SelectTargetLock(session, {-1, 0, 0}),
            "turning away clears a live guard outside the shot direction");
    }
    {
        TacticalMissionWorld world;
        world.AddPatrolNpc({20, 0, z}, {20, 0, z});
        const auto initial = world.SelectTargetLock(session, {1, 0, 0});
        Check(initial && *initial == 0U, "a nearby centered guard is acquired");
        const auto before = world.CaptureCheckpoint(session);
        const auto invalid = std::numeric_limits<float>::quiet_NaN();
        Check(!world.SelectTargetLock(session, {}) &&
                  !world.SelectTargetLock(session, {invalid, 0, 0}) &&
                  !world.SelectTargetLock(session, {1, 0, 0}, std::nullopt, Float3IR{invalid, 0, 0}),
            "invalid aim and camera positions do not produce target indicators");
        auto short_range = session;
        short_range.loadout.items[0].spec.effective_range = 10.0F;
        Check(!world.SelectTargetLock(short_range, {1, 0, 0}),
            "the weapon must reach the guard's hit region");
        Check(!world.SelectTargetLock(session, {1, 0, 0}, Float3IR{20, 10, 4}) &&
                  world.SelectTargetLock(session, {1, 0, 0}, Float3IR{-1, 10, 4}) == initial &&
                  world.CaptureCheckpoint(session) == before,
            "sight convergence matches shot direction and does not mutate the mission");
        auto distant = session;
        distant.character.position.x = -30.0F;
        Check(!world.SelectTargetLock(distant, {1, 0, 0}),
            "a live guard beyond forty-five units loses target lock");
        Check(world.ApplyRemoteNpcDamage(0U, 100.0F, true) &&
                  !world.SelectTargetLock(session, {1, 0, 0}),
            "neutralized guards no longer receive target lock");
    }
    {
        TacticalMissionWorld world;
        world.AddPatrolNpc({30, 0, 41.6F}, {30, 0, 41.6F});
        Check(!world.SelectTargetLock(session, {0.6F, 0, 0.8F}),
            "target-lock range includes elevation rather than planar distance alone");
    }
    {
        TacticalMissionWorld world;
        world.AddPatrolNpc({12, 2, z}, {12, 2, z});
        world.AddPatrolNpc({24, 0, z}, {24, 0, z});
        const auto selected = world.SelectTargetLock(session, {1, 0, 0});
        Check(selected && *selected == 0U,
            "target lock reflects the first guard hittable by existing shot tolerance");
    }
    {
        TacticalMissionWorld world;
        world.AddPatrolNpc({12, 8, z}, {12, 8, z});
        Check(!world.SelectTargetLock(session, {1, 0, 0}),
            "an unobstructed side guard outside actual shot tolerance receives no lock");
    }
    {
        TacticalMissionWorld world;
        world.AddPatrolNpc({0, 20, z}, {0, 20, z});
        Check(!world.SelectTargetLock(session, {1, 0, 0}),
            "a guard ninety degrees beside the player is outside target lock");
    }
}

void TestMountedSightConvergence()
{
    using namespace omega::app;
    using omega::asset::Float3IR;
    using omega::asset::SpatialMeshIR;
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.02F; };
    const auto wall = [](TacticalMissionWorld& world, float x) {
        SpatialMeshIR mesh{};
        mesh.vertices = {{x, -20, -20}, {x, 20, -20}, {x, 20, 20}, {x, -20, 20}};
        mesh.triangles.push_back({{0, 1, 2}});
        mesh.triangles.push_back({{0, 2, 3}});
        world.BuildCollisionFromSpatialMeshes(std::span<const SpatialMeshIR>(&mesh, 1));
    };
    const auto fire = [](TacticalMissionWorld& world, Float3IR point, bool crouch = false,
                          MissionSightMode mode = MissionSightMode::Manual) {
        TacticalGameplaySession session;
        session.Initialize({0, 0, kMissionPlayerColliderRadius});
        TacticalStepInput input{.fire_pressed = true, .step_ms = 16U};
        input.crouch_held = crouch;
        return world.StepWorld(session, input, {1, 0, 0}, false, point, mode);
    };
    for (bool crouch : {false, true})
    {
        TacticalMissionWorld world;
        wall(world, 4.0F);
        const auto shot = fire(world, {4, -1.15F, 4.3F}, crouch);
        Check(shot.player_shot && near(shot.player_shot->end.x, 4.0F) &&
                  near(shot.player_shot->end.y, -1.15F) && near(shot.player_shot->end.z, 4.3F),
            "standing and crouching aim converge on the same visible wall point");
    }
    {
        TacticalMissionWorld world;
        wall(world, 2.0F);
        world.AddPatrolNpc({20, 4, 2}, {20, 4, 2});
        const auto shot = fire(world, {20, 4, 4});
        Check(shot.player_shot && near(shot.player_shot->end.x, 2.0F) &&
                  near(shot.player_shot->end.y, 0.4F) && !shot.hit_npc &&
                  near(world.npcs()[0].health.hitpoints, 100.0F),
            "a point visible to the camera cannot bypass the player's nearer cover");
    }
    {
        TacticalMissionWorld world;
        world.AddPatrolNpc({20, 8, 2}, {20, 8, 2});
        const auto shot = fire(world, {20, 8, 4});
        Check(shot.hit_npc && shot.player_shot && shot.player_shot->end.x < 20.0F &&
                  world.npcs()[0].health.hitpoints < 100.0F,
            "the converged player ray still resolves the first NPC in front of the sight point");
    }
    for (const auto mode : {MissionSightMode::Manual, MissionSightMode::TargetLock})
    {
        for (const float x : {3.0F, 9.0F, 11.0F})
        {
            TacticalMissionWorld world;
            wall(world, 4.0F);
            world.AddPatrolNpc({x, 0, 2.4F}, {x, 0, 2.4F});
            const auto shot = fire(world, {x, 0, 4}, false, mode);
            const bool visible = x < 4.0F;
            const float contact = mode == MissionSightMode::Manual ?
                x - kMissionPlayerColliderRadius : x;
            Check(shot.hit_npc == visible && shot.player_shot &&
                      near(shot.player_shot->end.x, visible ? contact : 4.0F) &&
                      (world.npcs()[0].health.hitpoints < 100.0F) == visible,
                "a wall protects a torso behind it even when the hit sphere crosses the wall");
        }
    }
    for (const auto mode : {MissionSightMode::Manual, MissionSightMode::TargetLock})
    {
        TacticalMissionWorld world;
        wall(world, 4.0F);
        world.AddPatrolNpc({8, 0, 2.4F}, {8, 0, 2.4F});
        world.AddPatrolNpc({3, 0, 2.4F}, {3, 0, 2.4F});
        const auto shot = fire(world, {8, 0, 4}, false, mode);
        Check(shot.hit_npc && near(world.npcs()[0].health.hitpoints, 100.0F) &&
                  world.npcs()[1].health.hitpoints < 100.0F,
            "a hidden sphere protruding toward the muzzle cannot mask a visible guard");
    }
    // These unlocked shots supply the camera sight point directly. No
    // spread or lock-on can turn a lateral near miss into a centered hit.
    for (const float side : {-4.0F, 4.0F})
    {
        TacticalMissionWorld world;
        world.AddPatrolNpc({20, 0, 2.4F}, {20, 0, 2.4F});
        const auto shot = fire(world, {20, side, 4});
        Check(shot.player_result.fired && shot.player_shot && !shot.hit_npc &&
                  !shot.player_hit_enemy && near(world.npcs()[0].health.hitpoints, 100.0F),
            "unlocked aim four units beside a visible torso misses despite the old broad hit sphere");
    }
    {
        TacticalMissionWorld world;
        world.AddPatrolNpc({20, 0, 2.4F}, {20, 0, 2.4F});
        const auto shot = fire(world, {20, 1.5F, 4});
        Check(shot.player_result.fired && shot.player_shot && shot.hit_npc &&
                  shot.player_hit_enemy && world.npcs()[0].health.hitpoints < 100.0F,
            "unlocked aim within the physical torso radius still damages a visible guard");
    }
    {
        TacticalMissionWorld world;
        world.AddPatrolNpc({20, 0, 2.4F}, {20, 0, 2.4F});
        const auto shot = fire(world, {20, 0, 10});
        Check(shot.player_result.fired && shot.player_shot && !shot.hit_npc &&
                  !shot.player_hit_enemy && near(world.npcs()[0].health.hitpoints, 100.0F),
            "aiming well above a guard cannot hit the upper extent of an oversized sphere");
    }
    {
        TacticalMissionWorld world;
        // Slot zero is closer but four units to the side. Its old radius-six
        // sphere was selected ahead of the guard actually under the sight.
        world.AddPatrolNpc({12, 4, 2.4F}, {12, 4, 2.4F});
        world.AddPatrolNpc({20, 0, 2.4F}, {20, 0, 2.4F});
        const auto shot = fire(world, {20, 0, 4});
        Check(shot.player_result.fired && shot.player_shot && shot.hit_npc &&
                  shot.player_hit_enemy && near(world.npcs()[0].health.hitpoints, 100.0F) &&
                  world.npcs()[1].health.hitpoints < 100.0F,
            "a nearby side guard cannot absorb or hide a shot aimed at the visible centered guard");
    }
    // Steep vertical shots must reach the appropriate rounded end cap.
    for (const float z : {-8.0F, 14.0F})
    {
        TacticalMissionWorld world;
        world.AddPatrolNpc({0, 0, z}, {0, 0, z});
        TacticalGameplaySession vertical;
        vertical.Initialize({0, 0, kMissionPlayerColliderRadius});
        const float direction = z < 0 ? -1.0F : 1.0F;
        const auto shot = world.StepWorld(vertical, {.fire_pressed = true, .step_ms = 16U},
            {0, 0, direction}, false, Float3IR{0, 0, z});
        const float feet = z - kMissionPlayerColliderRadius;
        Check(shot.hit_npc && shot.player_shot &&
                  near(shot.player_shot->end.z, z < 0 ? feet + kMissionActorHeight : feet),
            "vertical aim reaches the first end cap without dividing by horizontal speed");
    }
    for (const auto point : {Float3IR{-1, 3, 4},
             Float3IR{0, 0, 4}, Float3IR{2, std::numeric_limits<float>::quiet_NaN(), 0}})
    {
        TacticalMissionWorld world;
        const auto shot = fire(world, point);
        Check(shot.player_shot && near(shot.player_shot->end.x, 25.4F) &&
                  near(shot.player_shot->end.y, 0) &&
                  near(shot.player_shot->end.z, shot.player_shot->start.z),
            "behind, coincident and invalid sight points preserve the input direction");
    }
}

void TestConfigureWeaponSpecsAndCadenceCooldown()
{
    using omega::gameplay::InventoryItemSpec;

    // Inactive uninitialized session rejects ConfigureWeaponSpecs fail-closed.
    TacticalGameplaySession inactive;
    const InventoryItemSpec valid_primary{
        .item_id = 999U,
        .slot = LoadoutSlot::Sidearm, // intentionally mismatched to verify slot preservation
        .magazine_capacity = 24U,
        .max_reserve_ammo = 150U,
        .max_uses = 0U,
        .base_damage = 30.0F,
        .fire_interval_seconds = 0.10F,
        .spread_radians = 0.04F,
        .effective_range = 220.0F,
    };
    const InventoryItemSpec valid_sidearm{
        .item_id = 888U,
        .slot = LoadoutSlot::Primary, // intentionally mismatched to verify slot preservation
        .magazine_capacity = 15U,
        .max_reserve_ammo = 40U,
        .max_uses = 0U,
        .base_damage = 18.0F,
        .fire_interval_seconds = 0.20F,
        .spread_radians = 0.02F,
        .effective_range = 95.0F,
    };
    Check(!inactive.ConfigureWeaponSpecs(valid_primary, valid_sidearm),
        "ConfigureWeaponSpecs fails closed on uninitialized session");

    TacticalGameplaySession session;
    session.Initialize();
    session.fire_cooldown_seconds = 0.5F;

    // Invalid curve fields fail closed without mutating loadout or fire_cooldown_seconds.
    InventoryItemSpec bad_primary = valid_primary;
    bad_primary.fire_interval_seconds = -0.2F;
    Check(!session.ConfigureWeaponSpecs(bad_primary, valid_sidearm) &&
              session.fire_cooldown_seconds == 0.5F,
        "ConfigureWeaponSpecs rejects negative fire_interval_seconds without mutating state");

    InventoryItemSpec bad_sidearm = valid_sidearm;
    bad_sidearm.effective_range = 0.0F;
    Check(!session.ConfigureWeaponSpecs(valid_primary, bad_sidearm) &&
              session.fire_cooldown_seconds == 0.5F,
        "ConfigureWeaponSpecs rejects zero effective_range without mutating state");

    InventoryItemSpec zero_mag = valid_primary;
    zero_mag.magazine_capacity = 0U;
    Check(!session.ConfigureWeaponSpecs(zero_mag, valid_sidearm),
        "ConfigureWeaponSpecs rejects zero-magazine weapon spec");

    // Valid ConfigureWeaponSpecs updates specs, keeps item_id/slot intact, clamps reserve, zeroes cooldown.
    Check(session.ConfigureWeaponSpecs(valid_primary, valid_sidearm) &&
              session.fire_cooldown_seconds == 0.0F && IsLoadoutValid(session.loadout),
        "ConfigureWeaponSpecs applies valid primary & sidearm curves and resets fire_cooldown_seconds");

    const auto eq_primary = GetEquippedItem(session.loadout, LoadoutSlot::Primary);
    const auto eq_sidearm = GetEquippedItem(session.loadout, LoadoutSlot::Sidearm);
    Check(eq_primary.has_value() && eq_primary->spec.item_id == kTacticalPrimaryItemId &&
              eq_primary->spec.slot == LoadoutSlot::Primary &&
              eq_primary->magazine_ammo == 24U && eq_primary->reserve_ammo == 96U &&
              std::fabs(eq_primary->spec.fire_interval_seconds - 0.10F) <= 1.0e-5F &&
              std::fabs(eq_primary->spec.effective_range - 220.0F) <= 1.0e-5F,
        "ConfigureWeaponSpecs preserves Primary item_id/slot and sets mag=24, reserve=min(150, 96)=96");
    Check(eq_sidearm.has_value() && eq_sidearm->spec.item_id == kTacticalSidearmItemId &&
              eq_sidearm->spec.slot == LoadoutSlot::Sidearm &&
              eq_sidearm->magazine_ammo == 15U && eq_sidearm->reserve_ammo == 40U &&
              std::fabs(eq_sidearm->spec.fire_interval_seconds - 0.20F) <= 1.0e-5F,
        "ConfigureWeaponSpecs preserves Sidearm item_id/slot and clamps reserve=min(40, 60)=40");

    // Cadence cooldown enforcement: first shot fires and arms 0.10s cooldown.
    const TacticalStepResult shot1 =
        session.Step(TacticalStepInput{.fire_pressed = true, .step_ms = 16U});
    Check(shot1.fired && session.shots_fired == 1U &&
              std::fabs(session.fire_cooldown_seconds - 0.10F) <= 1.0e-5F,
        "first shot fires immediately and arms 0.10s fire_cooldown_seconds");

    // Shots inside the 100ms cooldown window are blocked.
    const TacticalStepResult blocked1 =
        session.Step(TacticalStepInput{.fire_pressed = true, .step_ms = 30U});
    const TacticalStepResult blocked2 =
        session.Step(TacticalStepInput{.fire_pressed = true, .step_ms = 40U});
    Check(!blocked1.fired && !blocked1.dry_fire && !blocked2.fired && !blocked2.dry_fire &&
              session.shots_fired == 1U &&
              std::fabs(session.fire_cooldown_seconds - 0.03F) <= 1.0e-4F,
        "held trigger is blocked while fire_cooldown_seconds > 0 and decrements by dt");

    // Stepping another 35ms drains remaining 30ms cooldown to 0 and allows the second shot!
    const TacticalStepResult shot2 =
        session.Step(TacticalStepInput{.fire_pressed = true, .step_ms = 35U});
    Check(shot2.fired && session.shots_fired == 2U &&
              std::fabs(session.fire_cooldown_seconds - 0.10F) <= 1.0e-5F,
        "expiring fire_cooldown_seconds permits next cadence shot and re-arms cooldown");

    // Switching slots mid-cooldown resets fire_cooldown_seconds to 0.0 immediately!
    const TacticalStepResult switch_and_fire = session.Step(
        TacticalStepInput{.select_sidearm = true, .fire_pressed = true, .step_ms = 16U});
    Check(switch_and_fire.slot_changed && switch_and_fire.fired && session.shots_fired == 3U &&
              std::fabs(session.fire_cooldown_seconds - 0.20F) <= 1.0e-5F,
        "slot switch clears active primary cooldown and allows immediate sidearm shot");

    const TacticalStepResult switch_back =
        session.Step(TacticalStepInput{.select_primary = true, .step_ms = 16U});
    Check(switch_back.slot_changed && session.fire_cooldown_seconds == 0.0F,
        "slot switch without firing leaves fire_cooldown_seconds reset at 0.0");

    // Reloading mid-cooldown also resets fire_cooldown_seconds to 0.0.
    const TacticalStepResult shot3 =
        session.Step(TacticalStepInput{.fire_pressed = true, .step_ms = 16U});
    Check(shot3.fired && session.fire_cooldown_seconds > 0.0F, "arm cooldown before reload");
    const TacticalStepResult reload_reset =
        session.Step(TacticalStepInput{.reload_pressed = true, .step_ms = 16U});
    Check(reload_reset.reloaded && session.fire_cooldown_seconds == 0.0F,
        "reloading resets fire_cooldown_seconds to 0.0");
}

void TestPlayerLegLayer()
{
    using namespace omega::gameplay;
    using Role = omega::content::PlayerClipRole;
    using namespace omega::asset;
    SkeletonIR rig{};
    rig.joints.resize(21);
    constexpr std::array<std::uint32_t, 20> parents{
        0, 0, 0, 1, 2, 3, 4, 5, 5, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 18};
    for (std::size_t i = 0; i < parents.size(); ++i)
        rig.joints[i + 1].parent_index = parents[i];

    Check(HasPlayerHierarchy(rig), "mounted leg and rifle layers accept the player shoulder chains");
    rig.joints[13].parent_index = 9U;
    Check(!HasPlayerHierarchy(rig), "a shoulder attached to the neck cannot drive the rifle layer");
    rig.joints[13].parent_index = 8U;
    std::array<CookedAnimationClipIR, 5> clips{};
    for (std::size_t i = 0; i < clips.size(); ++i)
    {
        auto& clip = clips[i];
        clip.joint_count = 21;
        clip.duration_seconds = i == 1 ? 0.5F : 2.0F;
        for (std::uint32_t j = 0; j < 21; ++j)
        {
            if (i == 2 && std::find(kPlayerLegJoints.begin(), kPlayerLegJoints.end(), j) !=
                              kPlayerLegJoints.end())
                continue;
            const float end = (i == 1 || i == 4) && j == 4 ? 2.0F : 0.0F;
            clip.tracks.push_back(CookedAnimationTrackIR{
                .joint_index = j,
                .keyframes = {CookedAnimationKeyframeIR{},
                    CookedAnimationKeyframeIR{.time_seconds = clip.duration_seconds,
                        .translation = {end, 0, 0}}}});
        }
    }
    omega::content::PlayerClipSlots slots{};
    slots.indices[static_cast<std::size_t>(Role::Idle)] = 0U;
    slots.indices[static_cast<std::size_t>(Role::Move)] = 1U;
    slots.indices[static_cast<std::size_t>(Role::RifleAim)] = 2U;
    slots.indices[static_cast<std::size_t>(Role::Crouch)] = 3U;
    slots.indices[static_cast<std::size_t>(Role::CrouchMove)] = 4U;
    const auto sample = [](float x, float y) {
        return MeasurePlayerTravel(x, y, 0.1F, 0, 1, 40);
    };
    const auto direction = [&](float x, float y, bool crouch = false) {
        return StrideRole(sample(x, y), crouch, slots, 0);
    };
    Check(direction(0, 0.5F) == Role::Move && direction(0, -0.5F) == Role::Reverse &&
              direction(-0.5F, 0) == Role::Left && direction(0.5F, 0) == Role::Right &&
              direction(0, 2) == Role::Run && direction(0, -1, true) == Role::CrouchReverse &&
              direction(-1, 0, true) == Role::CrouchLeft && direction(1, 0, true) == Role::CrouchRight,
        "signed displacement chooses the matching upright or crouched direction");
    Check(sample(0, 0).speed == 0 && sample(0, 0.005F).speed == 0 &&
              sample(50, 50).speed == 0 && sample(NAN, 0).speed == 0 &&
              StrideRole(MeasurePlayerTravel(0, 1, 0.1F, 1, 0, 40), false, slots, 0) == Role::Left,
        "blocked motion, jitter and teleports are rejected and direction uses player axes");
    slots.indices[static_cast<std::size_t>(Role::Left)] = 4U;
    Check(StrideRole(sample(-0.5F, 0.5F), false, slots, 4) == Role::Left &&
              direction(-0.5F, 0.5F) == Role::Move,
        "diagonal travel retains the prior axis within the hysteresis band");
    {
        ActorPoseBlendState action{}, lower{};
        StepActorPoseBlend(action, 2U, 0.1F);
        const auto walk = [&](float x, float y) {
            const auto travel = sample(x, y);
            return StepPlayerLegPose(lower, action, clips, slots,
                travel.speed > 0.0F, false, 0.1F, travel);
        };
        Check(walk(0, 0.32F) && walk(0, 0.32F) && lower.active_clip_index == 1U,
            "aim starts with a forward leg cycle");
        const float phase = lower.active_time_seconds / clips[1].duration_seconds;
        Check(walk(-0.32F, 0) && lower.active_clip_index == 4U &&
                  std::fabs(lower.active_time_seconds / clips[4].duration_seconds -
                            (phase + 0.1F)) < 0.001F,
            "a lateral donor of a different length advances from the same normalized phase");
        std::array<Matrix4x4IR, 21> lateral_pose{};
        lateral_pose.fill(kIdentityMatrix4x4IR);
        ApplyPlayerLegPose(rig, clips, lower, lateral_pose);
        Check(lateral_pose[4].row_major[3] > 0 && lateral_pose[20] == kIdentityMatrix4x4IR &&
                  action.active_clip_index == 2U && walk(0, 0) && lower.active_clip_index == 0U,
            "lateral motion retains aimed wrists and blocked movement returns legs to idle");
        Check(walk(0.32F, 0) && lower.active_clip_index == 1U,
            "missing right stride falls back to the base walking cycle");
    }
    slots.indices[static_cast<std::size_t>(Role::Left)].reset();
    const auto clock_at = [&](float speed) {
        ActorPoseBlendState action{}, lower{};
        StepActorPoseBlend(action, 2, 0.1F);
        for (int n = 0; n < 2; ++n)
            (void)StepPlayerLegPose(lower, action, clips, slots, true, false, 0.1F, {speed, 0, speed});
        return lower.active_time_seconds;
    };
    Check(clock_at(1) < clock_at(4) && clock_at(15) == clock_at(40),
        "stride playback tracks speed with a bounded maximum");
    const ActorClipQuery low{.moving = true, .crouching = true};
    Check(SelectPlayerClipIndex(clips, slots, low) == 4U &&
              SelectPlayerClipIndex(clips, slots, {.crouching = true}) == 3U,
        "moving crouch and stationary crouch have independent clips");
    ActorPoseBlendState upper{}, legs{};
    const auto step = [&](std::size_t index, bool move, bool crouch, float dt) {
        StepActorPoseBlend(upper, index, dt);
        return StepPlayerLegPose(legs, upper, clips, slots, move, crouch, dt);
    };
    Check(!step(1, true, false, 0.0F) && step(2, true, false, 0.25F) &&
              legs.active_clip_index == 1 && legs.active_time_seconds == 0.25F,
        "aim does not restart a walking phase");
    std::array<Matrix4x4IR, 21> pose{};
    pose.fill(kIdentityMatrix4x4IR);
    pose[0].row_major[3] = 40.0F;
    pose[20].row_major[11] = 3.0F;
    const auto reference = pose;
    ApplyPlayerLegPose(rig, clips, legs, pose);
    Check(std::fabs(pose[4].row_major[3] - 1.0F) < 0.001F &&
              pose[0] == reference[0] && pose[20] == reference[20],
        "stride samples the half-second clip without replacing the action root or wrist");
    Check(step(2, true, true, 0.25F) && legs.active_clip_index == 4U,
        "crouching while aimed changes the lower layer");
    ApplyPlayerLegPose(rig, clips, legs, pose);
    Check(std::fabs(pose[4].row_major[3] - 0.25F) < 0.001F,
        "crouch walk uses its own two-second period");
    Check(step(4, true, true, 0.05F) && upper.active_time_seconds == legs.active_time_seconds,
        "release reuses the ongoing crouch stride during the upper crossfade");
    pose = reference;
    rig.joints[7].parent_index = 0;
    ApplyPlayerLegPose(rig, clips, legs, pose);
    Check(pose == reference, "an unrelated hierarchy bypasses leg composition");
    rig.joints[7].parent_index = 4;
    rig.joints[2].parent_index = 1;
    ApplyPlayerLegPose(rig, clips, legs, pose);
    Check(pose == reference, "a spine inheriting from a hip bypasses the layer");
    rig.joints[2].parent_index = 0;
    slots.indices[static_cast<std::size_t>(Role::CrouchMove)].reset();
    Check(step(2, false, true, 0.2F) && legs.active_clip_index == 3U &&
              step(2, true, true, 0.2F) && legs.active_clip_index == 3U &&
              !legs.has_previous, "partial aimed crouch retains its legs without a moving donor");
    Check(SelectPlayerClipIndex(clips, slots, low) == 3U,
        "missing crouch walk retains the original crouch");
    clips[0].clip_name = "backward_jog";
    clips[1].clip_name = "crouch_walk";
    clips[2].clip_name = "walk_sparse";
    Check(!SelectNpcAimStride(clips),
        "a positional fallback, wrong stance or partial skeleton cannot drive moving aim");
    clips[4].clip_name = "WALK_CASUAL";
    Check(SelectNpcAimStride(clips) == 4U,
        "a complete upright walk after a sparse clip drives the guard's legs");
    clips[4].tracks.back().joint_index = 3;
    Check(!SelectNpcAimStride(clips), "duplicate tracks cannot replace a missing joint");
    clips[2].tracks.back().joint_index = 7;
    Check(!HasPlayerTracks(clips[2], false),
        "unrelated thirteen-track clips cannot override legs");
}

void TestMatchedPlayerStrafes()
{
    using namespace omega::gameplay;
    using namespace omega::asset;
    using Role = omega::content::PlayerClipRole;
    SkeletonIR rig{};
    rig.joints.resize(21);
    constexpr std::array<std::uint32_t, 20> parents{
        0, 0, 0, 1, 2, 3, 4, 5, 5, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 18};
    for (std::size_t i = 0; i < parents.size(); ++i)
        rig.joints[i + 1].parent_index = parents[i];
    std::array<CookedAnimationClipIR, 9> clips{};
    for (std::size_t i = 0; i < clips.size(); ++i)
    {
        auto& clip = clips[i];
        clip.joint_count = 21;
        clip.duration_seconds = i == 6 ? 0.5F : 2.0F;
        for (std::uint32_t j = 0; j < 21; ++j)
        {
            const bool leg = std::find(kPlayerLegJoints.begin(), kPlayerLegJoints.end(), j) !=
                kPlayerLegJoints.end();
            if (i == 2 && leg)
                continue;
            CookedAnimationKeyframeIR key{};
            if (leg)
                key.translation = {static_cast<float>(j), 0, -0.1F * static_cast<float>(j)};
            if (j == 6)
                key.rotation_xyzw = {0, 0, 0.6F, 0.8F};
            clip.tracks.push_back({.joint_index = j, .keyframes = {key}});
        }
    }
    omega::content::PlayerClipSlots slots{};
    for (const auto& [role, index] : std::array<std::pair<Role, std::size_t>, 9>{{
             {Role::Idle, 0}, {Role::Move, 1}, {Role::RifleAim, 2}, {Role::Crouch, 3},
             {Role::CrouchMove, 4}, {Role::Left, 5}, {Role::Right, 6},
             {Role::CrouchLeft, 7}, {Role::CrouchRight, 8}}})
        slots.indices[static_cast<std::size_t>(role)] = index;
    slots.stride_begin = 5;
    ActorPoseBlendState upper{}, lower{};
    StepActorPoseBlend(upper, 2, 0);
    const auto step = [&](float right, bool crouch = false, float dt = 0.04F) {
        return StepPlayerLegPose(lower, upper, clips, slots, right != 0, crouch, dt,
            {0, right, std::fabs(right)});
    };
    Check(step(-6) && lower.active_clip_index == 5 && !lower.active_mirrored,
        "walking left selects the walking donor without reflection");
    static_cast<void>(step(-6));
    const float old_phase = lower.active_time_seconds / clips[5].duration_seconds;
    Check(step(6) && lower.active_clip_index == 5 && lower.active_mirrored &&
              lower.has_previous && lower.previous_clip_index == 5 && !lower.previous_mirrored &&
              std::fabs(lower.active_time_seconds / clips[5].duration_seconds -
                  (old_phase + 0.04F * 6.0F / 3.2F)) < 0.001F,
        "changing walking direction blends reflected endpoints of the same donor and preserves phase");
    static_cast<void>(step(6));
    Check(lower.active_mirrored && lower.has_previous && !lower.previous_mirrored,
        "holding the direction advances the existing reflection blend");
    static_cast<void>(step(6, false, 0.3F));
    Check(!lower.has_previous && lower.active_mirrored,
        "the reflection blend completes while the direction remains held");
    Check(step(10) && lower.active_clip_index == 6 && !lower.active_mirrored &&
              lower.previous_mirrored,
        "running right changes to the original fast donor");
    Check(step(8) && lower.active_clip_index == 6 && step(-8) &&
              lower.active_clip_index == 6 && lower.active_mirrored && !lower.previous_mirrored,
        "the running band retains its donor at eight and reflects it when direction changes");
    Check(step(-7.9F) && lower.active_clip_index == 5 && !lower.active_mirrored,
        "dropping below the running band restores the walking donor");
    Check(step(6, true) && lower.active_clip_index == 8 && !lower.active_mirrored,
        "crouched right motion retains its independent authored donor");
    Check(step(0) && lower.active_clip_index == 0 && !lower.active_mirrored,
        "stopping clears the active reflection and returns to idle");

    const auto isolated = [&](float right) {
        ActorPoseBlendState action{}, legs{};
        StepActorPoseBlend(action, 2, 0);
        static_cast<void>(StepPlayerLegPose(legs, action, clips, slots, true, false, 0,
            {0, right, std::fabs(right)}));
        return legs;
    };
    slots.indices[static_cast<std::size_t>(Role::Left)].reset();
    auto fallback = isolated(6);
    Check(fallback.active_clip_index == 6 && !fallback.active_mirrored,
        "missing walking counterpart retains the available right donor");
    slots.indices[static_cast<std::size_t>(Role::Left)] = 5;
    slots.indices[static_cast<std::size_t>(Role::Right)].reset();
    fallback = isolated(-15);
    Check(fallback.active_clip_index == 5 && !fallback.active_mirrored,
        "missing running counterpart retains the available left donor");
    slots.indices[static_cast<std::size_t>(Role::Right)] = 6;
    const auto track = clips[5].tracks.back();
    clips[5].tracks.pop_back();
    fallback = isolated(6);
    Check(fallback.active_clip_index == 6 && !fallback.active_mirrored,
        "malformed walking counterpart cannot replace a valid right donor");
    clips[5].tracks.push_back(track);

    // The two legs have deliberately distinct local X translations. The
    // mirrored left knee must sample the original right knee and reflect X.
    ActorPoseBlendState sampled{};
    StepActorPoseBlend(sampled, 5, 0);
    sampled.active_mirrored = true;
    std::array<Matrix4x4IR, 21> pose{};
    pose.fill(kIdentityMatrix4x4IR);
    pose[20].row_major[3] = 70;
    const auto base = pose;
    ApplyPlayerLegPose(rig, clips, sampled, pose);
    Check(std::fabs(pose[4].row_major[3] + 6) < 0.001F &&
              std::fabs(pose[6].row_major[3] + 4) < 0.001F &&
              std::fabs(pose[4].row_major[1] - 0.96F) < 0.001F &&
              std::fabs(pose[4].row_major[4] + 0.96F) < 0.001F,
        "reflection swaps knee tracks and reflects translations and quaternion rotations");
    for (const auto j : {0U, 2U, 5U, 8U, 9U, 10U, 13U, 14U, 15U, 17U, 18U, 19U, 20U})
        Check(pose[j] == base[j], "a reflected leg pose preserves every upper transform");
    // A missing translation belongs to the source limb, whose bind
    // offset can differ from the destination on an asymmetric skeleton.
    rig.joints[4].local_bind_transform.row_major[3] = -1.5F;
    rig.joints[6].local_bind_transform.row_major[3] = 2.5F;
    auto& knee = clips[5].tracks[6].keyframes.front().translation;
    const auto authored = knee;
    knee = {};
    pose = base;
    ApplyPlayerLegPose(rig, clips, sampled, pose);
    Check(std::fabs(pose[4].row_major[3] + 2.5F) < 0.001F,
        "a reflected missing key translation uses the opposite knee bind offset");
    knee = authored;
    sampled.previous_clip_index = 5;
    sampled.previous_mirrored = false;
    sampled.has_previous = true;
    sampled.blend_duration_seconds = 0.2F;
    sampled.blend_elapsed_seconds = 0.1F;
    pose = base;
    ApplyPlayerLegPose(rig, clips, sampled, pose);
    Check(std::fabs(pose[4].row_major[3] + 1) < 0.001F &&
              std::fabs(pose[6].row_major[3] - 1) < 0.001F && pose[20] == base[20],
        "the same clip blends each reflected endpoint before leg composition");
    rig.joints[13].parent_index = 9;
    pose = base;
    ApplyPlayerLegPose(rig, clips, sampled, pose);
    Check(pose == base, "reflection rejects a different skeleton hierarchy");
}

void TestMountedPlayerClips()
{
    using omega::content::PlayerClipRole;
    using omega::gameplay::ActorClipQuery;
    using omega::gameplay::ActorWeaponStance;
    std::array<omega::asset::CookedAnimationClipIR, 8> clips{};
    clips[0].clip_name = "stand_rifle_combat";
    clips[1].clip_name = "idle";
    clips[7].clip_name = "rifle_reload";
    omega::content::PlayerClipSlots slots{};
    for (std::size_t i = 0; i < clips.size(); ++i)
        slots.indices[i] = (i + 1U) % clips.size();
    const auto selects = [&](ActorClipQuery query, PlayerClipRole expected) {
        return omega::gameplay::SelectPlayerClipIndex(clips, slots, query) == slots.Find(expected);
    };
    Check(selects({.weapon_stance = ActorWeaponStance::Rifle}, PlayerClipRole::Idle) &&
              selects({.moving = true}, PlayerClipRole::Move) &&
              selects({.crouching = true}, PlayerClipRole::Crouch) &&
              selects({.aiming_or_firing = true, .weapon_stance = ActorWeaponStance::Rifle},
                  PlayerClipRole::RifleAim) &&
              selects({.aiming_or_firing = true, .weapon_stance = ActorWeaponStance::Sidearm},
                  PlayerClipRole::SidearmAim) &&
              selects({.crouching = true, .aiming_or_firing = true}, PlayerClipRole::CrouchAim) &&
              selects({.aiming_or_firing = true, .reloading = true}, PlayerClipRole::Reload) &&
              selects({.reloading = true, .downed = true}, PlayerClipRole::Downed),
        "mounted actions use validated indices and return to idle when aim releases");
    clips[2].clip_name = "walk_aim_rifle";
    clips[3].clip_name = "crouch_aim_pistol";
    clips[4].clip_name = "stand_pistol_reload";
    clips[5].clip_name = "crouch_reload_rifle";
    clips[6].clip_name = "crouch_rifle_held_at_shoulder";
    slots.indices[static_cast<std::size_t>(PlayerClipRole::CrouchAim)] = 6U;
    const auto choose = [&](ActorClipQuery query) {
        return omega::gameplay::SelectPlayerClipIndex(clips, slots, query);
    };
    Check(choose({.moving = true, .aiming_or_firing = true,
                     .weapon_stance = ActorWeaponStance::Rifle}) == 2U &&
              choose({.crouching = true, .aiming_or_firing = true,
                         .weapon_stance = ActorWeaponStance::Sidearm}) == 3U &&
              choose({.crouching = true, .aiming_or_firing = true,
                         .weapon_stance = ActorWeaponStance::Rifle}) == 6U &&
              choose({.reloading = true, .weapon_stance = ActorWeaponStance::Sidearm}) == 4U &&
              choose({.crouching = true, .reloading = true,
                         .weapon_stance = ActorWeaponStance::Rifle}) == 5U,
        "combined movement, weapon and crouch matches override reserved standing actions");
    slots.indices[0] = clips.size();
    Check(omega::gameplay::SelectPlayerClipIndex(clips, slots, {}) ==
              omega::gameplay::SelectActorClipIndex(clips, {}) &&
              omega::gameplay::SelectPlayerClipIndex({}, slots, {}) == 0U,
        "missing or invalid player roles retain the generic selector fallback");
}

void TestActorPoseClipSelectionAndCrossfadeBlend()
{
    using omega::asset::CookedAnimationClipIR;
    using omega::asset::CookedAnimationKeyframeIR;
    using omega::asset::CookedAnimationTrackIR;
    using omega::asset::JointIR;
    using omega::asset::Matrix4x4IR;
    using omega::asset::SkeletonIR;
    using omega::gameplay::ActorClipQuery;
    using omega::gameplay::ActorPoseBlendState;
    using omega::gameplay::ActorWeaponStance;
    using omega::gameplay::ComputeActorBlendAlpha;
    using omega::gameplay::EvaluateBlendedLocalMatrices;
    using omega::gameplay::ReloadAnimDurationForStance;
    using omega::gameplay::SelectActorClipIndex;
    using omega::gameplay::SelectNpcHeldWeaponSlotIndex;
    using omega::gameplay::SlerpQuaternionXyzw;
    using omega::gameplay::StepActorPoseBlend;
    using omega::gameplay::WeaponStanceFromArchetypeId;

    Check(WeaponStanceFromArchetypeId(1U) == ActorWeaponStance::Rifle &&
              WeaponStanceFromArchetypeId(2U) == ActorWeaponStance::Rifle &&
              WeaponStanceFromArchetypeId(3U) == ActorWeaponStance::Rifle &&
              WeaponStanceFromArchetypeId(4U) == ActorWeaponStance::Sidearm &&
              WeaponStanceFromArchetypeId(5U) == ActorWeaponStance::Gadget &&
              WeaponStanceFromArchetypeId(0U) == ActorWeaponStance::Unarmed,
        "WeaponStanceFromArchetypeId maps WeaponMeshArchetype codes cleanly");

    SkeletonIR skel{};
    skel.joints.push_back(JointIR{.name = "root"});
    skel.joints.push_back(JointIR{.name = "spine", .parent_index = 0U});
    skel.joints[1U].local_bind_transform.row_major[11U] = 1.2F;

    auto make_clip = [](const char* name, const float root_x, const float spine_rot_z) {
        CookedAnimationClipIR clip{};
        clip.clip_name = name;
        clip.duration_seconds = 1.0F;
        clip.looping = true;
        clip.joint_count = 2U;
        const float half = spine_rot_z * 0.5F;
        clip.tracks.push_back(CookedAnimationTrackIR{
            .joint_index = 0U,
            .keyframes = {CookedAnimationKeyframeIR{
                .time_seconds = 0.0F,
                .translation = {root_x, 0.0F, 0.0F},
            }},
        });
        clip.tracks.push_back(CookedAnimationTrackIR{
            .joint_index = 1U,
            .keyframes = {CookedAnimationKeyframeIR{
                .time_seconds = 0.0F,
                .rotation_xyzw = {0.0F, 0.0F, std::sin(half), std::cos(half)},
            }},
        });
        return clip;
    };

    const std::array<CookedAnimationClipIR, 7U> clips{{
        make_clip("stand_idle", 0.0F, 0.0F),
        make_clip("walk_rifle", 0.5F, 0.2F),
        make_clip("crouch_idle", 0.0F, 0.4F),
        make_clip("aim_rifle", 0.0F, 0.6F),
        make_clip("aim_pistol", 0.0F, 1.0F),
        make_clip("reload_pistol", 0.0F, 1.2F),
        make_clip("death_fall", 0.0F, 1.57F),
    }};

    Check(SelectActorClipIndex(clips, ActorClipQuery{}) == 0U &&
              SelectActorClipIndex(clips, ActorClipQuery{.moving = true, .weapon_stance = ActorWeaponStance::Rifle}) == 1U &&
              SelectActorClipIndex(clips, ActorClipQuery{.crouching = true}) == 2U &&
              SelectActorClipIndex(clips, ActorClipQuery{.aiming_or_firing = true, .weapon_stance = ActorWeaponStance::Rifle}) == 3U &&
              SelectActorClipIndex(clips, ActorClipQuery{.aiming_or_firing = true, .weapon_stance = ActorWeaponStance::Sidearm}) == 4U &&
              SelectActorClipIndex(clips, ActorClipQuery{.reloading = true, .weapon_stance = ActorWeaponStance::Sidearm}) == 5U &&
              SelectActorClipIndex(clips, ActorClipQuery{.aiming_or_firing = true, .downed = true}) == 6U,
        "SelectActorClipIndex picks stance-matched idle/move/crouch/aim/reload/downed clips");

    const std::array<CookedAnimationClipIR, 3U> standing{{
        make_clip("stand_idle", 0.0F, 0.0F),
        make_clip("rifle_held_at_shoulder_combat", 0.0F, 0.1F),
        make_clip("stand_pistol_firing", 0.0F, 0.2F),
    }};
    Check(SelectActorClipIndex(standing, {.aiming_or_firing = true,
              .weapon_stance = ActorWeaponStance::Sidearm}) == 2U &&
              SelectActorClipIndex(standing, {.aiming_or_firing = true,
                  .weapon_stance = ActorWeaponStance::Rifle}) == 1U,
        "a firing label identifies a sidearm action even beside a rifle combat clip");

    // Shortest-path slerp across antipodal quaternions stays unit-length without flipping.
    const std::array<float, 4U> q_pos{0.0F, 0.0F, 0.0F, 1.0F};
    const std::array<float, 4U> q_neg{0.0F, 0.0F, 0.0F, -1.0F};
    const auto q_mid = SlerpQuaternionXyzw(q_pos, q_neg, 0.5F);
    const float q_len = std::sqrt(
        q_mid[0U] * q_mid[0U] + q_mid[1U] * q_mid[1U] +
        q_mid[2U] * q_mid[2U] + q_mid[3U] * q_mid[3U]);
    Check(std::fabs(q_len - 1.0F) <= 1.0e-5F && std::fabs(std::fabs(q_mid[3U]) - 1.0F) <= 1.0e-5F,
        "SlerpQuaternionXyzw handles antipodal quaternions via shortest path");

    ActorPoseBlendState blend{};
    StepActorPoseBlend(blend, 0U, 0.016F, 0.14F);
    Check(blend.initialized && !blend.has_previous && ComputeActorBlendAlpha(blend) == 1.0F,
        "first StepActorPoseBlend snaps cleanly to initial clip");

    StepActorPoseBlend(blend, 1U, 0.07F, 0.14F);
    const float mid_alpha = ComputeActorBlendAlpha(blend);
    Check(blend.has_previous && blend.previous_clip_index == 0U &&
              blend.active_clip_index == 1U &&
              std::fabs(mid_alpha - 0.5F) <= 1.0e-4F,
        "clip transition blends smoothly at half duration (alpha ~ 0.5)");

    std::array<Matrix4x4IR, 2U> local_mats{};
    EvaluateBlendedLocalMatrices(
        skel, &clips[0U], 0.0F, &clips[1U], 0.0F, mid_alpha, local_mats);
    Check(std::fabs(local_mats[0U].row_major[3U] - 0.25F) <= 1.0e-4F &&
              std::fabs(local_mats[1U].row_major[11U] - 1.2F) <= 1.0e-4F,
        "EvaluateBlendedLocalMatrices crossfades root translation and preserves child bind offset");

    StepActorPoseBlend(blend, 1U, 0.10F, 0.14F);
    Check(!blend.has_previous && ComputeActorBlendAlpha(blend) == 1.0F,
        "pose blend settles cleanly once blend_duration_seconds elapses");

    Check(std::fabs(ReloadAnimDurationForStance(ActorWeaponStance::Sidearm) - 1.05F) <= 1.0e-5F &&
              std::fabs(ReloadAnimDurationForStance(ActorWeaponStance::Rifle) - 1.45F) <= 1.0e-5F &&
              std::fabs(ReloadAnimDurationForStance(ActorWeaponStance::Gadget) - 0.95F) <= 1.0e-5F &&
              std::fabs(ReloadAnimDurationForStance(ActorWeaponStance::Unarmed) - 1.20F) <= 1.0e-5F,
        "ReloadAnimDurationForStance returns expected stance durations");

    Check(SelectNpcHeldWeaponSlotIndex(3U, 0U, false) == 0U &&
              SelectNpcHeldWeaponSlotIndex(3U, 0U, true) == 0U &&
              SelectNpcHeldWeaponSlotIndex(3U, 1U, false) == 0U &&
              SelectNpcHeldWeaponSlotIndex(3U, 1U, true) == 0U &&
              SelectNpcHeldWeaponSlotIndex(0U, 3U, false) == 0U &&
              SelectNpcHeldWeaponSlotIndex(0U, 3U, true) == 1U &&
              SelectNpcHeldWeaponSlotIndex(3U, 3U, false) == 1U &&
              SelectNpcHeldWeaponSlotIndex(7U, 3U, false) == 1U &&
              SelectNpcHeldWeaponSlotIndex(4U, 3U, false) == 0U,
        "SelectNpcHeldWeaponSlotIndex selects Sidearm for close-cover/scout roles when available");
}

void TestGunRecoilKickAudioCooldownAndDebriefPartition()
{
    using omega::gameplay::ApplyRecoilKick;
    using omega::gameplay::CombatAudioCooldownGate;
    using omega::gameplay::CombatAudioCueKind;
    using omega::gameplay::DebriefObjectivePartition;
    using omega::gameplay::DebriefTab;
    using omega::gameplay::InventoryItemSpec;
    using omega::gameplay::IsItemSpecValid;
    using omega::gameplay::kMaxRecoilKickRadians;
    using omega::gameplay::PartitionObjectiveTracker;
    using omega::gameplay::RecoilKickParams;
    using omega::gameplay::RecoilKickState;
    using omega::gameplay::SelectCombatAudioSlot;
    using omega::gameplay::StepDebriefTab;
    using omega::gameplay::StepRecoilRecovery;
    using omega::gameplay::ToggleDebriefTab;

    InventoryItemSpec valid_recoil{
        .item_id = 301U,
        .slot = LoadoutSlot::Primary,
        .magazine_capacity = 30U,
        .max_reserve_ammo = 120U,
        .base_damage = 22.0F,
        .recoil_kick_radians = 0.04F,
    };
    InventoryItemSpec neg_recoil = valid_recoil;
    neg_recoil.recoil_kick_radians = -0.01F;
    InventoryItemSpec over_recoil = valid_recoil;
    over_recoil.recoil_kick_radians = kMaxRecoilKickRadians + 0.1F;
    InventoryItemSpec nan_recoil = valid_recoil;
    nan_recoil.recoil_kick_radians = std::numeric_limits<float>::quiet_NaN();
    Check(IsItemSpecValid(valid_recoil) && !IsItemSpecValid(neg_recoil) &&
              !IsItemSpecValid(over_recoil) && !IsItemSpecValid(nan_recoil),
        "IsItemSpecValid validates recoil_kick_radians bounds and rejects negative/NaN");

    TacticalGameplaySession session;
    session.Initialize();
    Check(session.ConfigureWeaponSpecs(valid_recoil,
              InventoryItemSpec{
                  .item_id = kTacticalSidearmItemId,
                  .slot = LoadoutSlot::Sidearm,
                  .magazine_capacity = 12U,
                  .max_reserve_ammo = 48U,
                  .base_damage = 16.0F,
                  .recoil_kick_radians = 0.025F,
              }) &&
              std::fabs(session.ActiveWeaponRecoilKickRadians() - 0.04F) <= 1.0e-5F,
        "ActiveWeaponRecoilKickRadians returns configured primary recoil");

    const RecoilKickParams kick_params{.max_pitch_radians = 0.10F, .recovery_rate_per_second = 8.0F};
    const RecoilKickState stand_kick = ApplyRecoilKick(RecoilKickState{}, 0.04F, 1U, false, kick_params);
    const RecoilKickState crouch_kick = ApplyRecoilKick(RecoilKickState{}, 0.04F, 1U, true, kick_params);
    Check(stand_kick.pitch_radians == 0.04F && crouch_kick.pitch_radians < stand_kick.pitch_radians &&
              std::fabs(crouch_kick.pitch_radians - 0.04F * 0.65F) <= 1.0e-5F,
        "ApplyRecoilKick scales recoil when crouched/in cover");

    const RecoilKickState clamped_kick = ApplyRecoilKick(
        RecoilKickState{.pitch_radians = 0.09F, .yaw_jitter_radians = 0.0F},
        0.04F, 2U, false, kick_params);
    const RecoilKickState recovered = StepRecoilRecovery(clamped_kick, 0.25F, kick_params);
    Check(clamped_kick.pitch_radians == 0.10F &&
              recovered.pitch_radians < clamped_kick.pitch_radians &&
              recovered.pitch_radians > 0.0F,
        "ApplyRecoilKick clamps at max_pitch_radians and StepRecoilRecovery decays smoothly");

    // Combat audio cue cooldown & fallback slot selection.
    CombatAudioCooldownGate audio_gate{};
    Check(audio_gate.TryTrigger(CombatAudioCueKind::Fire) &&
              !audio_gate.TryTrigger(CombatAudioCueKind::Fire) &&
              audio_gate.TryTrigger(CombatAudioCueKind::Hit),
        "CombatAudioCooldownGate blocks same-frame Fire spam while allowing Hit");
    audio_gate.Step(0.05F);
    Check(audio_gate.TryTrigger(CombatAudioCueKind::Fire),
        "CombatAudioCooldownGate clears Fire cooldown after elapsed step");

    const std::array<bool, 7U> slots_with_fallback{true, false, false, false, false, false, true};
    const auto crouch_slot = SelectCombatAudioSlot(CombatAudioCueKind::Crouch, slots_with_fallback);
    const auto missing_alert = SelectCombatAudioSlot(CombatAudioCueKind::Alert, slots_with_fallback);
    Check(crouch_slot.has_value() && *crouch_slot == 6U && !missing_alert.has_value(),
        "SelectCombatAudioSlot picks fallback slot when available and nullopt otherwise");

    // Wave 51: Throw & Detonate slot selection and independent cooldown gates.
    {
        using omega::gameplay::DefaultCombatAudioCueCooldownSeconds;
        using omega::gameplay::GetCombatAudioSlotSpec;

        const auto throw_spec = GetCombatAudioSlotSpec(CombatAudioCueKind::Throw);
        const auto detonate_spec = GetCombatAudioSlotSpec(CombatAudioCueKind::Detonate);
        Check(throw_spec.primary_slot == 5U && throw_spec.fallback_slot == 6U &&
                  std::fabs(throw_spec.default_gain - 0.65F) <= 1.0e-5F &&
                  std::fabs(DefaultCombatAudioCueCooldownSeconds(CombatAudioCueKind::Throw) -
                            0.180F) <= 1.0e-5F &&
                  detonate_spec.primary_slot == 0U && detonate_spec.fallback_slot == 1U &&
                  std::fabs(detonate_spec.default_gain - 0.90F) <= 1.0e-5F &&
                  std::fabs(DefaultCombatAudioCueCooldownSeconds(CombatAudioCueKind::Detonate) -
                            0.120F) <= 1.0e-5F,
            "Throw and Detonate cue specs and default cooldowns match contract");

        const std::array<bool, 7U> primary_slots{true, false, false, false, false, true, false};
        const std::array<bool, 7U> fallback_slots{false, true, false, false, false, false, true};
        const std::array<bool, 7U> empty_slots{};
        const auto throw_p = SelectCombatAudioSlot(CombatAudioCueKind::Throw, primary_slots);
        const auto throw_f = SelectCombatAudioSlot(CombatAudioCueKind::Throw, fallback_slots);
        const auto det_p = SelectCombatAudioSlot(CombatAudioCueKind::Detonate, primary_slots);
        const auto det_f = SelectCombatAudioSlot(CombatAudioCueKind::Detonate, fallback_slots);
        Check(throw_p.has_value() && *throw_p == 5U &&
                  throw_f.has_value() && *throw_f == 6U &&
                  !SelectCombatAudioSlot(CombatAudioCueKind::Throw, empty_slots).has_value() &&
                  det_p.has_value() && *det_p == 0U &&
                  det_f.has_value() && *det_f == 1U &&
                  !SelectCombatAudioSlot(CombatAudioCueKind::Detonate, empty_slots).has_value(),
            "SelectCombatAudioSlot resolves Throw and Detonate primary/fallback slots cleanly");

        CombatAudioCooldownGate td_gate{};
        Check(td_gate.TryTrigger(CombatAudioCueKind::Throw) &&
                  !td_gate.TryTrigger(CombatAudioCueKind::Throw) &&
                  td_gate.TryTrigger(CombatAudioCueKind::Detonate) &&
                  !td_gate.TryTrigger(CombatAudioCueKind::Detonate),
            "Throw and Detonate maintain independent cooldown gates");
        td_gate.Step(0.130F);
        Check(td_gate.TryTrigger(CombatAudioCueKind::Detonate) &&
                  !td_gate.TryTrigger(CombatAudioCueKind::Throw),
            "Detonate (0.120s) recovers before Throw (0.180s)");
        td_gate.Step(0.060F);
        Check(td_gate.TryTrigger(CombatAudioCueKind::Throw),
            "Throw recovers once full 0.180s cooldown elapses");
    }

    // Track C Debrief tab toggle & objective partition (zero checkpoint mutation).
    Check(ToggleDebriefTab(DebriefTab::Completed) == DebriefTab::Failed &&
              ToggleDebriefTab(DebriefTab::Failed) == DebriefTab::Completed &&
              StepDebriefTab(DebriefTab::Completed, 1) == DebriefTab::Failed &&
              StepDebriefTab(DebriefTab::Failed, -1) == DebriefTab::Completed,
        "DebriefTab toggle and Left/Right stepping transition cleanly");

    TacticalMissionWorld world;
    world.ConfigureDefaultMissionGraph({10.0F, 0.0F, 0.0F}, {50.0F, 0.0F, 0.0F});
    const auto snap_before = world.CaptureCheckpoint(session);
    const DebriefObjectivePartition part0 = world.BuildDebriefObjectivePartition();
    const auto snap_after = world.CaptureCheckpoint(session);
    Check(snap_before == snap_after && part0.required_total_count == 3U &&
              part0.completed_count == 0U && part0.failed_or_pending_count == 3U &&
              part0.pending_count == 3U && part0.failed_count == 0U &&
              part0.VisibleIdsForTab(DebriefTab::Completed).empty() &&
              part0.VisibleIdsForTab(DebriefTab::Failed).size() == 3U,
        "BuildDebriefObjectivePartition partitions pending/completed without mutating checkpoint");

    // ObjectiveTracker partition separates Complete, Failed, and Pending.
    const std::array<omega::gameplay::ObjectiveDef, 3U> defs{{
        {.id = 1U, .kind = omega::gameplay::ObjectiveKind::Primary},
        {.id = 2U, .kind = omega::gameplay::ObjectiveKind::Primary},
        {.id = 3U, .kind = omega::gameplay::ObjectiveKind::Optional},
    }};
    const omega::gameplay::MissionData mdata{.label = "debrief_test", .objectives = defs};
    omega::gameplay::ObjectiveState ostate = omega::gameplay::InitialObjectiveState(mdata);
    ostate.status[0U] = omega::gameplay::ObjectiveStatus::Complete;
    ostate.status[1U] = omega::gameplay::ObjectiveStatus::Failed;
    ostate.status[2U] = omega::gameplay::ObjectiveStatus::Complete;
    const DebriefObjectivePartition tracked = PartitionObjectiveTracker(mdata, ostate);
    Check(tracked.completed_count == 2U && tracked.failed_or_pending_count == 1U &&
              tracked.failed_count == 1U && tracked.pending_count == 0U &&
              tracked.required_completed_count == 1U && tracked.required_total_count == 2U &&
              tracked.bonus_completed_count == 1U && tracked.bonus_total_count == 1U &&
              tracked.VisibleIdsForTab(DebriefTab::Completed).size() == 2U &&
              tracked.VisibleIdsForTab(DebriefTab::Failed).size() == 1U &&
              tracked.VisibleIdsForTab(DebriefTab::Failed)[0U] == 2U,
        "PartitionObjectiveTracker accurately splits Complete vs Failed primary/bonus objectives");
}

void TestSpatialAudioMixAndEmitterSelection()
{
    using omega::gameplay::ComputeSpatialAudioMix;
    using omega::gameplay::kDefaultSpatialMinAttenuation;
    using omega::gameplay::kDefaultSpatialOcclusionGainScale;
    using omega::gameplay::SelectSpatialEmitterClipIndex;
    using omega::gameplay::SpatialAudioMixParams;

    // 1. Distance rolloff + min attenuation clamp + out-of-range inaudibility.
    const std::array<float, 3U> origin{0.0F, 0.0F, 0.0F};
    const std::array<float, 2U> fwd_north{0.0F, 1.0F};
    const SpatialAudioMixParams center_mix =
        ComputeSpatialAudioMix(origin, fwd_north, {0.0F, 0.0F, 0.0F}, 28.0F, false, 0.50F);
    const SpatialAudioMixParams mid_mix =
        ComputeSpatialAudioMix(origin, fwd_north, {0.0F, 14.0F, 0.0F}, 28.0F, false, 0.50F);
    const SpatialAudioMixParams edge_mix =
        ComputeSpatialAudioMix(origin, fwd_north, {0.0F, 28.0F, 0.0F}, 28.0F, false, 0.50F);
    const SpatialAudioMixParams far_mix =
        ComputeSpatialAudioMix(origin, fwd_north, {0.0F, 28.5F, 0.0F}, 28.0F, false, 0.50F);
    Check(center_mix.audible && std::fabs(center_mix.gain - 0.50F) <= 1.0e-5F &&
              center_mix.pan == 0.0F &&
              mid_mix.audible && std::fabs(mid_mix.gain - 0.25F) <= 1.0e-5F &&
              edge_mix.audible &&
              std::fabs(edge_mix.gain - 0.50F * kDefaultSpatialMinAttenuation) <= 1.0e-5F &&
              !far_mix.audible && far_mix.gain == 0.0F,
        "ComputeSpatialAudioMix computes distance rolloff, min attenuation, and out-of-range cutoff");

    // 2. Occlusion 0.38F scaling.
    const SpatialAudioMixParams occ_mix =
        ComputeSpatialAudioMix(origin, fwd_north, {0.0F, 14.0F, 0.0F}, 28.0F, true, 0.50F);
    Check(occ_mix.audible &&
              std::fabs(occ_mix.gain - (mid_mix.gain * kDefaultSpatialOcclusionGainScale)) <= 1.0e-5F,
        "ComputeSpatialAudioMix scales occluded emitter gain by 0.38F");

    // 3. Stereo pan polarity (+X -> +1, -X -> -1, ahead/vertical -> 0, rotated +X facing with -Y -> +1).
    const SpatialAudioMixParams pan_right =
        ComputeSpatialAudioMix(origin, fwd_north, {10.0F, 0.0F, 0.0F}, 28.0F, false);
    const SpatialAudioMixParams pan_left =
        ComputeSpatialAudioMix(origin, fwd_north, {-10.0F, 0.0F, 0.0F}, 28.0F, false);
    const SpatialAudioMixParams pan_ahead =
        ComputeSpatialAudioMix(origin, fwd_north, {0.0F, 10.0F, 0.0F}, 28.0F, false);
    const SpatialAudioMixParams pan_above =
        ComputeSpatialAudioMix(origin, fwd_north, {0.0F, 0.0F, 10.0F}, 28.0F, false);
    const SpatialAudioMixParams pan_rot =
        ComputeSpatialAudioMix(origin, {1.0F, 0.0F}, {0.0F, -10.0F, 0.0F}, 28.0F, false);
    Check(pan_right.audible && std::fabs(pan_right.pan - 1.0F) <= 1.0e-5F &&
              pan_left.audible && std::fabs(pan_left.pan - (-1.0F)) <= 1.0e-5F &&
              pan_ahead.audible && std::fabs(pan_ahead.pan) <= 1.0e-5F &&
              pan_above.audible && std::fabs(pan_above.pan) <= 1.0e-5F &&
              pan_rot.audible && std::fabs(pan_rot.pan - 1.0F) <= 1.0e-5F,
        "ComputeSpatialAudioMix produces exact Z-up stereo pan polarity");

    // 4. NaN / Inf / zero-radius / non-positive base_gain fail closed; invalid forward falls back to +Y.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    Check(!ComputeSpatialAudioMix({nan, 0.0F, 0.0F}, fwd_north, origin, 28.0F, false).audible &&
              !ComputeSpatialAudioMix(origin, fwd_north, {0.0F, inf, 0.0F}, 28.0F, false).audible &&
              !ComputeSpatialAudioMix(origin, fwd_north, origin, 0.0F, false).audible &&
              !ComputeSpatialAudioMix(origin, fwd_north, origin, -5.0F, false).audible &&
              !ComputeSpatialAudioMix(origin, fwd_north, origin, 28.0F, false, 0.0F).audible,
        "ComputeSpatialAudioMix fails closed on NaN, Inf, and non-positive radius/gain");
    const SpatialAudioMixParams fallback_fwd =
        ComputeSpatialAudioMix(origin, {nan, 0.0F}, {10.0F, 0.0F, 0.0F}, 28.0F, false);
    Check(fallback_fwd.audible && std::fabs(fallback_fwd.pan - 1.0F) <= 1.0e-5F,
        "ComputeSpatialAudioMix falls back to +Y forward on non-finite listener_forward_xy");

    // 5. SelectSpatialEmitterClipIndex stability, ASCII case-insensitivity, fallbacks, pool_size == 0.
    Check(SelectSpatialEmitterClipIndex("alarm_klaxon", 7U, 3U, 0U) == 0U &&
              SelectSpatialEmitterClipIndex("Alarm_Klaxon", 7U, 0U, 8U) ==
                  SelectSpatialEmitterClipIndex("ALARM_KLAXON", 7U, 5U, 8U) &&
              SelectSpatialEmitterClipIndex("", 13U, 2U, 8U) == (13U % 8U) &&
              SelectSpatialEmitterClipIndex("", 0U, 11U, 8U) == (11U % 8U),
        "SelectSpatialEmitterClipIndex is deterministic, case-insensitive, and bounds-safe");
}

void TestPauseDossierTabSteppingAndLabels()
{
    using omega::gameplay::kPauseDossierTabCount;
    using omega::gameplay::PauseDossierTab;
    using omega::gameplay::PauseDossierTabLabel;
    using omega::gameplay::StepPauseDossierTab;

    Check(kPauseDossierTabCount == 4U &&
              PauseDossierTabLabel(PauseDossierTab::Objectives) == "OBJECTIVES" &&
              PauseDossierTabLabel(PauseDossierTab::Briefing) == "BRIEFING" &&
              PauseDossierTabLabel(PauseDossierTab::Loadout) == "LOADOUT" &&
              PauseDossierTabLabel(PauseDossierTab::Agency) == "AGENCY" &&
              PauseDossierTabLabel(static_cast<PauseDossierTab>(99U)) == "OBJECTIVES",
        "PauseDossierTabLabel returns canonical labels and clamps invalid enum");

    // Forward/backward wrap, multi-step (+5, -5, 0), INT_MIN safety, and invalid clamp.
    Check(StepPauseDossierTab(PauseDossierTab::Objectives, 0) == PauseDossierTab::Objectives &&
              StepPauseDossierTab(PauseDossierTab::Objectives, 1) == PauseDossierTab::Briefing &&
              StepPauseDossierTab(PauseDossierTab::Agency, 1) == PauseDossierTab::Objectives &&
              StepPauseDossierTab(PauseDossierTab::Objectives, -1) == PauseDossierTab::Agency &&
              StepPauseDossierTab(PauseDossierTab::Briefing, -1) == PauseDossierTab::Objectives &&
              StepPauseDossierTab(PauseDossierTab::Objectives, 5) == PauseDossierTab::Briefing &&
              StepPauseDossierTab(PauseDossierTab::Objectives, -5) == PauseDossierTab::Agency &&
              StepPauseDossierTab(PauseDossierTab::Loadout, std::numeric_limits<int>::min()) ==
                  PauseDossierTab::Loadout &&
              StepPauseDossierTab(static_cast<PauseDossierTab>(77U), 0) ==
                  PauseDossierTab::Objectives &&
              StepPauseDossierTab(static_cast<PauseDossierTab>(77U), 1) ==
                  PauseDossierTab::Briefing,
        "StepPauseDossierTab wraps forward/backward, handles INT_MIN, and clamps invalid values");
}

void TestCommandCenterSubViewTabSteppingAndLabels()
{
    using omega::gameplay::CommandCenterSubViewTab;
    using omega::gameplay::CommandCenterSubViewTabLabel;
    using omega::gameplay::kCommandCenterSubViewTabCount;
    using omega::gameplay::StepCommandCenterSubViewTab;

    static_assert(kCommandCenterSubViewTabCount == 4U);
    static_assert(CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Hub) == "HUB");
    static_assert(CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Briefing) == "BRIEFING");
    static_assert(CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Medals) == "MEDALS");
    static_assert(CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Dossier) == "DOSSIER");
    static_assert(
        StepCommandCenterSubViewTab(CommandCenterSubViewTab::Dossier, 1) ==
        CommandCenterSubViewTab::Hub);
    static_assert(
        StepCommandCenterSubViewTab(CommandCenterSubViewTab::Hub, -1) ==
        CommandCenterSubViewTab::Dossier);

    Check(kCommandCenterSubViewTabCount == 4U &&
              CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Hub) == "HUB" &&
              CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Briefing) == "BRIEFING" &&
              CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Medals) == "MEDALS" &&
              CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Dossier) == "DOSSIER" &&
              CommandCenterSubViewTabLabel(static_cast<CommandCenterSubViewTab>(4U)) == "HUB" &&
              CommandCenterSubViewTabLabel(static_cast<CommandCenterSubViewTab>(255U)) == "HUB",
        "CommandCenterSubViewTabLabel returns canonical labels and clamps out-of-range enum values");

    Check(StepCommandCenterSubViewTab(CommandCenterSubViewTab::Hub, 0) ==
                  CommandCenterSubViewTab::Hub &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Briefing, 0) ==
                  CommandCenterSubViewTab::Briefing &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Medals, 0) ==
                  CommandCenterSubViewTab::Medals &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Dossier, 0) ==
                  CommandCenterSubViewTab::Dossier &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Hub, 1) ==
                  CommandCenterSubViewTab::Briefing &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Briefing, 1) ==
                  CommandCenterSubViewTab::Medals &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Medals, 1) ==
                  CommandCenterSubViewTab::Dossier &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Dossier, 1) ==
                  CommandCenterSubViewTab::Hub &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Hub, -1) ==
                  CommandCenterSubViewTab::Dossier &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Dossier, -1) ==
                  CommandCenterSubViewTab::Medals &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Medals, -1) ==
                  CommandCenterSubViewTab::Briefing &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Briefing, -1) ==
                  CommandCenterSubViewTab::Hub,
        "StepCommandCenterSubViewTab cycles forward and backward with wrap-around across all 4 tabs");

    const int int_min = std::numeric_limits<int>::min();
    const int int_max = std::numeric_limits<int>::max(); // 2147483647 % 4 == 3
    Check(StepCommandCenterSubViewTab(CommandCenterSubViewTab::Hub, 5) ==
                  CommandCenterSubViewTab::Briefing &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Hub, -5) ==
                  CommandCenterSubViewTab::Dossier &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Briefing, 7) ==
                  CommandCenterSubViewTab::Hub &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Briefing, -7) ==
                  CommandCenterSubViewTab::Medals &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Hub, int_max) ==
                  CommandCenterSubViewTab::Dossier &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Hub, int_min) ==
                  CommandCenterSubViewTab::Hub &&
              StepCommandCenterSubViewTab(CommandCenterSubViewTab::Medals, int_min) ==
                  CommandCenterSubViewTab::Medals &&
              StepCommandCenterSubViewTab(static_cast<CommandCenterSubViewTab>(4U), 0) ==
                  CommandCenterSubViewTab::Hub &&
              StepCommandCenterSubViewTab(static_cast<CommandCenterSubViewTab>(99U), 1) ==
                  CommandCenterSubViewTab::Briefing &&
              StepCommandCenterSubViewTab(static_cast<CommandCenterSubViewTab>(99U), -1) ==
                  CommandCenterSubViewTab::Dossier,
        "StepCommandCenterSubViewTab handles multi-step wrap, INT_MIN/INT_MAX, and out-of-range enum clamp");
}

void TestNpcVisualReloadCyclePerArchetypeAndFailSafes()
{
    using omega::gameplay::AdvanceNpcVisualReloadCycle;
    using omega::gameplay::kMaxNpcVisualReloadSeconds;
    using omega::gameplay::kMinNpcVisualReloadSeconds;
    using omega::gameplay::NpcReloadCycleSpec;
    using omega::gameplay::NpcReloadCycleSpecForArchetype;
    using omega::gameplay::NpcVisualReloadState;

    // Compile-time constexpr verification.
    constexpr NpcReloadCycleSpec kCarbineSpec = NpcReloadCycleSpecForArchetype(1U);
    static_assert(kCarbineSpec.burst_shots_before_reload == 5U);
    constexpr bool kGadgetTriggersOnFirstShot = []() constexpr {
        NpcVisualReloadState st{};
        return AdvanceNpcVisualReloadCycle(st, true, 0.016F, 5U) &&
               st.reload_transitions == 1U && st.shots_since_reload == 0U;
    }();
    static_assert(kGadgetTriggersOnFirstShot);

    // 1. Verify all 6 WeaponMeshArchetype IDs (0..5) have distinct realistic specs,
    // and out-of-range IDs clamp cleanly to Unknown (0).
    const std::array<NpcReloadCycleSpec, 6U> specs{{
        NpcReloadCycleSpecForArchetype(0U), // Unknown:  3 shots, 1.20s
        NpcReloadCycleSpecForArchetype(1U), // Carbine:  5 shots, 1.45s
        NpcReloadCycleSpecForArchetype(2U), // Smg:      6 shots, 1.25s
        NpcReloadCycleSpecForArchetype(3U), // Marksman: 2 shots, 1.75s
        NpcReloadCycleSpecForArchetype(4U), // Sidearm:  4 shots, 1.05s
        NpcReloadCycleSpecForArchetype(5U), // Gadget:   1 shot,  0.95s
    }};
    Check(specs[0U].burst_shots_before_reload == 3U &&
              std::fabs(specs[0U].default_reload_seconds - 1.20F) <= 1.0e-5F &&
              specs[1U].burst_shots_before_reload == 5U &&
              std::fabs(specs[1U].default_reload_seconds - 1.45F) <= 1.0e-5F &&
              specs[2U].burst_shots_before_reload == 6U &&
              std::fabs(specs[2U].default_reload_seconds - 1.25F) <= 1.0e-5F &&
              specs[3U].burst_shots_before_reload == 2U &&
              std::fabs(specs[3U].default_reload_seconds - 1.75F) <= 1.0e-5F &&
              specs[4U].burst_shots_before_reload == 4U &&
              std::fabs(specs[4U].default_reload_seconds - 1.05F) <= 1.0e-5F &&
              specs[5U].burst_shots_before_reload == 1U &&
              std::fabs(specs[5U].default_reload_seconds - 0.95F) <= 1.0e-5F &&
              NpcReloadCycleSpecForArchetype(99U) == specs[0U],
        "NpcReloadCycleSpecForArchetype maps every WeaponMeshArchetype to distinct burst and reload specs");

    bool all_distinct = true;
    for (std::size_t i = 0U; i < specs.size(); ++i)
    {
        for (std::size_t j = i + 1U; j < specs.size(); ++j)
        {
            if (specs[i].burst_shots_before_reload == specs[j].burst_shots_before_reload ||
                std::fabs(specs[i].default_reload_seconds - specs[j].default_reload_seconds) <=
                    1.0e-4F)
            {
                all_distinct = false;
            }
        }
    }
    Check(all_distinct, "every WeaponMeshArchetype (0..5) has distinct burst count and reload duration");

    // 2. Full rising-edge burst -> reload -> mid-reload hold -> expiry -> second cycle
    // across every archetype (0..5).
    bool archetype_cycles_ok = true;
    for (std::uint8_t arch = 0U; arch <= 5U; ++arch)
    {
        const NpcReloadCycleSpec spec = NpcReloadCycleSpecForArchetype(arch);
        NpcVisualReloadState st{};

        for (std::uint32_t cycle = 1U; cycle <= 2U; ++cycle)
        {
            for (std::uint32_t shot = 1U; shot < spec.burst_shots_before_reload; ++shot)
            {
                const bool rel_edge = AdvanceNpcVisualReloadCycle(st, true, 0.016F, arch);
                // Held `firing_this_step == true` on consecutive ticks must NOT count extra shots.
                const bool rel_held = AdvanceNpcVisualReloadCycle(st, true, 0.016F, arch);
                const bool rel_low = AdvanceNpcVisualReloadCycle(st, false, 0.016F, arch);
                if (rel_edge || rel_held || rel_low || st.shots_since_reload != shot ||
                    st.reload_remaining_seconds != 0.0F || st.reload_transitions != (cycle - 1U))
                {
                    archetype_cycles_ok = false;
                }
            }

            // Final shot of burst triggers transition into reload pose.
            const bool entered_reload = AdvanceNpcVisualReloadCycle(st, true, 0.016F, arch);
            if (!entered_reload || st.shots_since_reload != 0U ||
                std::fabs(st.reload_remaining_seconds - spec.default_reload_seconds) > 1.0e-5F ||
                st.reload_transitions != cycle)
            {
                archetype_cycles_ok = false;
            }

            // Mid-reload: stays reloading, decrements timer, and ignores stray firing pulses.
            const float half_dur = spec.default_reload_seconds * 0.5F;
            const bool mid_low = AdvanceNpcVisualReloadCycle(st, false, half_dur * 0.5F, arch);
            const bool mid_pulse = AdvanceNpcVisualReloadCycle(st, true, half_dur * 0.5F, arch);
            const bool mid_drop = AdvanceNpcVisualReloadCycle(st, false, 0.0F, arch);
            if (!mid_low || !mid_pulse || !mid_drop || st.shots_since_reload != 0U ||
                st.reload_transitions != cycle ||
                std::fabs(st.reload_remaining_seconds - half_dur) > 1.0e-4F)
            {
                archetype_cycles_ok = false;
            }

            // Cooldown expiry returns cleanly to ready state.
            const bool expired =
                AdvanceNpcVisualReloadCycle(st, false, half_dur + 0.01F, arch);
            if (expired || st.reload_remaining_seconds != 0.0F || st.shots_since_reload != 0U ||
                st.was_firing || st.reload_transitions != cycle)
            {
                archetype_cycles_ok = false;
            }
        }
    }
    Check(archetype_cycles_ok,
        "AdvanceNpcVisualReloadCycle counts rising-edge bursts, holds reload pose, expires to ready, and counts transitions for all archetypes");

    // 3. .GUN reload_duration_seconds override + bounds clamping + invalid override fallback.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    {
        NpcVisualReloadState gun_st{};
        const bool rel_gun = AdvanceNpcVisualReloadCycle(gun_st, true, 0.016F, 5U, 1.85F);
        Check(rel_gun && std::fabs(gun_st.reload_remaining_seconds - 1.85F) <= 1.0e-5F &&
                  gun_st.reload_transitions == 1U,
            "AdvanceNpcVisualReloadCycle applies positive finite .GUN reload_duration_seconds override");

        NpcVisualReloadState min_clamp_st{};
        const bool rel_min = AdvanceNpcVisualReloadCycle(min_clamp_st, true, 0.016F, 5U, 0.01F);
        NpcVisualReloadState max_clamp_st{};
        const bool rel_max = AdvanceNpcVisualReloadCycle(max_clamp_st, true, 0.016F, 5U, 99.0F);
        Check(rel_min &&
                  std::fabs(min_clamp_st.reload_remaining_seconds - kMinNpcVisualReloadSeconds) <=
                      1.0e-5F &&
                  rel_max &&
                  std::fabs(max_clamp_st.reload_remaining_seconds - kMaxNpcVisualReloadSeconds) <=
                      1.0e-5F,
            "AdvanceNpcVisualReloadCycle clamps extreme positive .GUN overrides to safe visual bounds");

        const float gadget_default = NpcReloadCycleSpecForArchetype(5U).default_reload_seconds;
        const std::array<float, 5U> bad_overrides{0.0F, -1.25F, nan, inf, -inf};
        bool bad_overrides_fallback = true;
        for (const float bad_override : bad_overrides)
        {
            NpcVisualReloadState bad_st{};
            const bool rel = AdvanceNpcVisualReloadCycle(bad_st, true, 0.016F, 5U, bad_override);
            if (!rel || std::fabs(bad_st.reload_remaining_seconds - gadget_default) > 1.0e-5F)
                bad_overrides_fallback = false;
        }
        Check(bad_overrides_fallback,
            "AdvanceNpcVisualReloadCycle falls back to archetype default on zero/negative/NaN/Inf .GUN override");
    }

    // 4. Negative / NaN / +/-Inf dt_seconds and corrupted state fail-safes + Reset().
    {
        NpcVisualReloadState dt_st{};
        const bool started = AdvanceNpcVisualReloadCycle(dt_st, true, 0.016F, 5U, 1.10F);
        Check(started && std::fabs(dt_st.reload_remaining_seconds - 1.10F) <= 1.0e-5F,
            "arm reload state for dt fail-safe checks");
        const std::array<float, 4U> bad_dts{-0.50F, nan, inf, -inf};
        for (const float bad_dt : bad_dts)
        {
            const bool still_reloading =
                AdvanceNpcVisualReloadCycle(dt_st, false, bad_dt, 5U, 1.10F);
            Check(still_reloading && std::isfinite(dt_st.reload_remaining_seconds) &&
                      std::fabs(dt_st.reload_remaining_seconds - 1.10F) <= 1.0e-5F,
                "negative/NaN/Inf dt_seconds never corrupts or increases reload_remaining_seconds");
        }

        NpcVisualReloadState corrupt_st{.shots_since_reload = 2U, .reload_remaining_seconds = nan};
        Check(!AdvanceNpcVisualReloadCycle(corrupt_st, false, 0.016F, 4U) &&
                  corrupt_st.reload_remaining_seconds == 0.0F,
            "non-finite reload_remaining_seconds sanitizes cleanly to 0.0F");

        corrupt_st.Reset();
        Check(corrupt_st == NpcVisualReloadState{},
            "NpcVisualReloadState::Reset restores clean default state");
    }

    // 5. Pure visual state: zero mutation of TacticalMissionWorld / TacticalWorldSnapshot.
    {
        TacticalGameplaySession session;
        session.Initialize();
        TacticalMissionWorld world;
        world.ConfigureDefaultMissionGraph({10.0F, 0.0F, 0.0F}, {50.0F, 0.0F, 0.0F});
        const auto snap_before = world.CaptureCheckpoint(session);
        NpcVisualReloadState visual_reload{};
        static_cast<void>(AdvanceNpcVisualReloadCycle(visual_reload, true, 0.016F, 5U, 1.25F));
        const auto snap_after = world.CaptureCheckpoint(session);
        Check(snap_before == snap_after && visual_reload.reload_transitions == 1U,
            "NpcVisualReloadState operates purely outside TacticalWorldSnapshot");
    }
}

void TestThrowableBounceCuePredicateAndGain()
{
    using omega::gameplay::CommandCenterSubViewTab;
    using omega::gameplay::CommandCenterSubViewTabLabel;
    using omega::gameplay::kCommandCenterSubViewTabCount;
    using omega::gameplay::kThrowableBounceAudioGain;
    using omega::gameplay::ShouldEmitThrowableBounceCue;

    static_assert(!ShouldEmitThrowableBounceCue(0U, 0U));
    static_assert(!ShouldEmitThrowableBounceCue(0U, 1U));
    static_assert(ShouldEmitThrowableBounceCue(1U, 0U));
    static_assert(!ShouldEmitThrowableBounceCue(1U, 1U));
    static_assert(ShouldEmitThrowableBounceCue(4U, 0U));
    static_assert(!ShouldEmitThrowableBounceCue(4U, 2U));

    constexpr std::uint32_t kMaxU32 = std::numeric_limits<std::uint32_t>::max();
    Check(std::fabs(kThrowableBounceAudioGain - 0.32F) <= 1.0e-6F &&
              !ShouldEmitThrowableBounceCue(0U, 0U) &&
              !ShouldEmitThrowableBounceCue(0U, 1U) &&
              !ShouldEmitThrowableBounceCue(0U, kMaxU32) &&
              ShouldEmitThrowableBounceCue(1U, 0U) &&
              ShouldEmitThrowableBounceCue(3U, 0U) &&
              ShouldEmitThrowableBounceCue(kMaxU32, 0U) &&
              !ShouldEmitThrowableBounceCue(1U, 1U) &&
              !ShouldEmitThrowableBounceCue(3U, 2U) &&
              !ShouldEmitThrowableBounceCue(kMaxU32, kMaxU32),
        "ShouldEmitThrowableBounceCue covers all 4 bounce/detonation zero/nonzero combinations and boundaries");

    Check(kCommandCenterSubViewTabCount == 4U &&
              CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Hub) == "HUB" &&
              CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Briefing) == "BRIEFING" &&
              CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Medals) == "MEDALS" &&
              CommandCenterSubViewTabLabel(CommandCenterSubViewTab::Dossier) == "DOSSIER",
        "CommandCenterSubViewTab 4-tab contract stays intact alongside Wave 57 bounce cue helpers");
}

void TestLoadoutPreviewSlotSteppingAndLabels()
{
    using omega::gameplay::kLoadoutPreviewSlotCount;
    using omega::gameplay::LoadoutPreviewSlotLabel;
    using omega::gameplay::StepLoadoutPreviewSlot;

    static_assert(kLoadoutPreviewSlotCount == 3U);
    static_assert(LoadoutPreviewSlotLabel(0U) == "PRIMARY");
    static_assert(LoadoutPreviewSlotLabel(1U) == "SIDEARM");
    static_assert(LoadoutPreviewSlotLabel(2U) == "GADGET");
    static_assert(LoadoutPreviewSlotLabel(3U) == "PRIMARY");
    static_assert(StepLoadoutPreviewSlot(2U, 1) == 0U);
    static_assert(StepLoadoutPreviewSlot(0U, -1) == 2U);

    Check(kLoadoutPreviewSlotCount == 3U &&
              LoadoutPreviewSlotLabel(0U) == "PRIMARY" &&
              LoadoutPreviewSlotLabel(1U) == "SIDEARM" &&
              LoadoutPreviewSlotLabel(2U) == "GADGET" &&
              LoadoutPreviewSlotLabel(3U) == "PRIMARY" &&
              LoadoutPreviewSlotLabel(255U) == "PRIMARY",
        "LoadoutPreviewSlotLabel returns PRIMARY/SIDEARM/GADGET and clamps out-of-range slots to PRIMARY");

    // Forward/backward wrap across 0..2, zero delta, and multi-step wrap (+3, +4, -3, -4, +7, -7).
    Check(StepLoadoutPreviewSlot(0U, 0) == 0U &&
              StepLoadoutPreviewSlot(1U, 0) == 1U &&
              StepLoadoutPreviewSlot(2U, 0) == 2U &&
              StepLoadoutPreviewSlot(0U, 1) == 1U &&
              StepLoadoutPreviewSlot(1U, 1) == 2U &&
              StepLoadoutPreviewSlot(2U, 1) == 0U &&
              StepLoadoutPreviewSlot(0U, -1) == 2U &&
              StepLoadoutPreviewSlot(2U, -1) == 1U &&
              StepLoadoutPreviewSlot(1U, -1) == 0U &&
              StepLoadoutPreviewSlot(1U, 3) == 1U &&
              StepLoadoutPreviewSlot(1U, -3) == 1U &&
              StepLoadoutPreviewSlot(0U, 4) == 1U &&
              StepLoadoutPreviewSlot(0U, -4) == 2U &&
              StepLoadoutPreviewSlot(2U, 7) == 0U &&
              StepLoadoutPreviewSlot(2U, -7) == 1U,
        "StepLoadoutPreviewSlot wraps cleanly forward and backward across slots 0..2");

    // INT_MIN (-2147483648 == -715827883 * 3 + 1) and INT_MAX (2147483647 == 715827882 * 3 + 1),
    // plus out-of-range current_slot clamping (3U, 99U, 255U -> base 0U).
    const int int_min = std::numeric_limits<int>::min();
    const int int_max = std::numeric_limits<int>::max();
    static_assert(std::numeric_limits<int>::digits == 31);
    Check(StepLoadoutPreviewSlot(0U, int_max) == 1U &&
              StepLoadoutPreviewSlot(1U, int_max) == 2U &&
              StepLoadoutPreviewSlot(2U, int_max) == 0U &&
              StepLoadoutPreviewSlot(0U, int_min) == 1U &&
              StepLoadoutPreviewSlot(1U, int_min) == 2U &&
              StepLoadoutPreviewSlot(2U, int_min) == 0U &&
              StepLoadoutPreviewSlot(3U, 0) == 0U &&
              StepLoadoutPreviewSlot(99U, 1) == 1U &&
              StepLoadoutPreviewSlot(255U, -1) == 2U,
        "StepLoadoutPreviewSlot handles INT_MIN, INT_MAX, and out-of-range current_slot clamping");
}

void TestWave59PoseSelectionOverheadPanAndGunTelemetryHelpers()
{
    using omega::asset::CookedAnimationClipIR;
    using omega::gameplay::ActorClipQuery;
    using omega::gameplay::ActorWeaponStance;
    using omega::gameplay::ComputeGunSpreadDegrees;
    using omega::gameplay::ComputeSpatialAudioMix;
    using omega::gameplay::FormatGunBarrelLengthLabel;
    using omega::gameplay::kGunCompactBarrelMaxRangeMeters;
    using omega::gameplay::kGunMatchLongBarrelMinRangeMeters;
    using omega::gameplay::kMaxGunSpreadDegrees;
    using omega::gameplay::kMinPositiveGunSpreadDegrees;
    using omega::gameplay::SelectActorClipIndex;
    using omega::gameplay::SpatialAudioMixParams;

    auto make_named_clip = [](const char* name) {
        CookedAnimationClipIR clip{};
        clip.clip_name = name;
        clip.duration_seconds = 1.0F;
        clip.looping = true;
        return clip;
    };

    // 1. SelectActorClipIndex: crouched vs standing reload + moving-aim preference.
    {
        const std::array<CookedAnimationClipIR, 5U> crouch_first{{
            make_named_clip("stand_idle"),
            make_named_clip("crouch_reload"),
            make_named_clip("reload"),
            make_named_clip("aim"),
            make_named_clip("run_aim"),
        }};
        Check(SelectActorClipIndex(
                  crouch_first, ActorClipQuery{.crouching = true, .reloading = true}) == 1U &&
                  SelectActorClipIndex(
                      crouch_first, ActorClipQuery{.crouching = false, .reloading = true}) == 2U &&
                  SelectActorClipIndex(
                      crouch_first,
                      ActorClipQuery{.moving = true, .crouching = false, .aiming_or_firing = true}) ==
                      4U &&
                  SelectActorClipIndex(
                      crouch_first,
                      ActorClipQuery{.moving = false, .crouching = false, .aiming_or_firing = true}) ==
                      3U,
            "SelectActorClipIndex distinguishes crouched vs standing reload and prefers run_aim when moving");

        const std::array<CookedAnimationClipIR, 6U> reload_first{{
            make_named_clip("stand_idle"),
            make_named_clip("reload"),
            make_named_clip("crouch_reload"),
            make_named_clip("aim"),
            make_named_clip("walk_aim"),
            make_named_clip("crouch_walk_aim"),
        }};
        Check(SelectActorClipIndex(
                  reload_first, ActorClipQuery{.crouching = true, .reloading = true}) == 2U &&
                  SelectActorClipIndex(
                      reload_first, ActorClipQuery{.crouching = false, .reloading = true}) == 1U &&
                  SelectActorClipIndex(
                      reload_first,
                      ActorClipQuery{.moving = true, .crouching = false, .aiming_or_firing = true}) ==
                      4U &&
                  SelectActorClipIndex(
                      reload_first,
                      ActorClipQuery{.moving = true, .crouching = true, .aiming_or_firing = true}) ==
                      5U,
            "SelectActorClipIndex selects crouch_reload over reload and walk_aim over stationary aim");

        // Fallbacks: standing reload falls back to generic reload when only crouch_reload exists;
        // moving-aim falls back to stance-matched stationary aim and preserves upright gating.
        const std::array<CookedAnimationClipIR, 2U> crouch_reload_only{{
            make_named_clip("stand_idle"),
            make_named_clip("crouch_reload"),
        }};
        const std::array<CookedAnimationClipIR, 3U> stationary_aim_only{{
            make_named_clip("stand_idle"),
            make_named_clip("aim_rifle"),
            make_named_clip("aim_pistol"),
        }};
        const std::array<CookedAnimationClipIR, 3U> crouched_move_aim_only{{
            make_named_clip("stand_idle"),
            make_named_clip("crouch_run_aim"),
            make_named_clip("aim"),
        }};
        Check(SelectActorClipIndex(
                  crouch_reload_only, ActorClipQuery{.crouching = false, .reloading = true}) ==
                      1U &&
                  SelectActorClipIndex(
                      stationary_aim_only,
                      ActorClipQuery{
                          .moving = true,
                          .crouching = false,
                          .aiming_or_firing = true,
                          .weapon_stance = ActorWeaponStance::Sidearm}) == 2U &&
                  SelectActorClipIndex(
                      crouched_move_aim_only,
                      ActorClipQuery{.moving = true, .crouching = false, .aiming_or_firing = true}) ==
                      2U,
            "SelectActorClipIndex preserves reload fallback, stance fallback, and standing upright gating");
    }

    // 2. ComputeSpatialAudioMix: smooth overhead pan attenuation + bit-exact dz == 0.0F pan.
    {
        const std::array<float, 3U> origin{0.0F, 0.0F, 0.0F};
        const std::array<float, 2U> fwd_north{0.0F, 1.0F};
        const SpatialAudioMixParams overhead_right =
            ComputeSpatialAudioMix(origin, fwd_north, {0.25F, 0.0F, 8.0F}, 28.0F, false);
        const SpatialAudioMixParams overhead_left =
            ComputeSpatialAudioMix(origin, fwd_north, {-0.25F, 0.0F, 8.0F}, 28.0F, false);
        const SpatialAudioMixParams overhead_below =
            ComputeSpatialAudioMix(origin, fwd_north, {0.25F, 0.0F, -8.0F}, 28.0F, false);
        Check(overhead_right.audible && overhead_right.pan > 0.0F &&
                  std::fabs(overhead_right.pan) < 0.15F &&
                  overhead_left.audible && overhead_left.pan < 0.0F &&
                  std::fabs(overhead_left.pan) < 0.15F &&
                  std::fabs(overhead_right.pan + overhead_left.pan) <= 1.0e-6F &&
                  overhead_below.audible &&
                  std::fabs(overhead_below.pan - overhead_right.pan) <= 1.0e-6F,
            "ComputeSpatialAudioMix smoothly attenuates overhead emitter pan (horiz=0.25, dz=8 -> |pan|<0.15)");

        const SpatialAudioMixParams flat_diag =
            ComputeSpatialAudioMix(origin, fwd_north, {3.0F, 4.0F, 0.0F}, 28.0F, false);
        const float expected_flat_diag_pan = 3.0F / std::hypot(3.0F, 4.0F);
        const SpatialAudioMixParams flat_right =
            ComputeSpatialAudioMix(origin, fwd_north, {10.0F, 0.0F, 0.0F}, 28.0F, false);
        const SpatialAudioMixParams flat_left =
            ComputeSpatialAudioMix(origin, fwd_north, {-10.0F, 0.0F, 0.0F}, 28.0F, false);
        const SpatialAudioMixParams flat_ahead =
            ComputeSpatialAudioMix(origin, fwd_north, {0.0F, 10.0F, 0.0F}, 28.0F, false);
        Check(flat_diag.audible && flat_diag.pan == expected_flat_diag_pan &&
                  flat_right.audible && flat_right.pan == 1.0F &&
                  flat_left.audible && flat_left.pan == -1.0F &&
                  flat_ahead.audible && flat_ahead.pan == 0.0F,
            "ComputeSpatialAudioMix stays bit-exact when dz == 0.0F");
    }

    // 3. FormatGunBarrelLengthLabel & ComputeGunSpreadDegrees edge cases and thresholds.
    {
        static_assert(FormatGunBarrelLengthLabel(0.0F) == "TACTICAL");
        static_assert(FormatGunBarrelLengthLabel(-25.0F) == "TACTICAL");
        static_assert(FormatGunBarrelLengthLabel(230.0F) == "COMPACT");
        static_assert(FormatGunBarrelLengthLabel(240.0F) == "COMPACT");
        static_assert(FormatGunBarrelLengthLabel(kGunCompactBarrelMaxRangeMeters - 0.1F) ==
                      "COMPACT");
        static_assert(FormatGunBarrelLengthLabel(kGunCompactBarrelMaxRangeMeters) == "TACTICAL");
        static_assert(FormatGunBarrelLengthLabel(360.0F) == "TACTICAL");
        static_assert(FormatGunBarrelLengthLabel(400.0F) == "TACTICAL");
        static_assert(FormatGunBarrelLengthLabel(kGunMatchLongBarrelMinRangeMeters - 0.1F) ==
                      "TACTICAL");
        static_assert(FormatGunBarrelLengthLabel(kGunMatchLongBarrelMinRangeMeters) ==
                      "MATCH LONG");
        static_assert(FormatGunBarrelLengthLabel(480.0F) == "MATCH LONG");

        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        const float flt_max = std::numeric_limits<float>::max();

        Check(FormatGunBarrelLengthLabel(0.0F) == "TACTICAL" &&
                  FormatGunBarrelLengthLabel(-1.0F) == "TACTICAL" &&
                  FormatGunBarrelLengthLabel(nan) == "TACTICAL" &&
                  FormatGunBarrelLengthLabel(inf) == "TACTICAL" &&
                  FormatGunBarrelLengthLabel(-inf) == "TACTICAL" &&
                  FormatGunBarrelLengthLabel(230.0F) == "COMPACT" &&
                  FormatGunBarrelLengthLabel(259.9F) == "COMPACT" &&
                  FormatGunBarrelLengthLabel(260.0F) == "TACTICAL" &&
                  FormatGunBarrelLengthLabel(360.0F) == "TACTICAL" &&
                  FormatGunBarrelLengthLabel(419.9F) == "TACTICAL" &&
                  FormatGunBarrelLengthLabel(420.0F) == "MATCH LONG" &&
                  FormatGunBarrelLengthLabel(480.0F) == "MATCH LONG",
            "FormatGunBarrelLengthLabel classifies range thresholds and fails safe on zero/negative/NaN/Inf");

        const float marksman_deg = ComputeGunSpreadDegrees(0.005F);
        const float carbine_deg = ComputeGunSpreadDegrees(0.016F);
        const float smg_deg = ComputeGunSpreadDegrees(0.026F);
        Check(ComputeGunSpreadDegrees(0.0F) == 0.0F &&
                  ComputeGunSpreadDegrees(-0.05F) == 0.0F &&
                  ComputeGunSpreadDegrees(nan) == 0.0F &&
                  ComputeGunSpreadDegrees(inf) == 0.0F &&
                  ComputeGunSpreadDegrees(-inf) == 0.0F &&
                  ComputeGunSpreadDegrees(1.0e-6F) == kMinPositiveGunSpreadDegrees &&
                  std::fabs(marksman_deg - 0.286479F) <= 1.0e-3F &&
                  std::fabs(carbine_deg - 0.916732F) <= 1.0e-3F &&
                  std::fabs(smg_deg - 1.489690F) <= 1.0e-3F &&
                  ComputeGunSpreadDegrees(2.0F) == kMaxGunSpreadDegrees &&
                  ComputeGunSpreadDegrees(flt_max) == kMaxGunSpreadDegrees,
            "ComputeGunSpreadDegrees converts radians to clamped degrees and fails safe on zero/negative/NaN/Inf");
    }
}

void TestWave63WeaponSwitchFootstepCadenceAndRecoilRecoveryHelpers()
{
    using omega::gameplay::CombatAudioCooldownGate;
    using omega::gameplay::CombatAudioCueKind;
    using omega::gameplay::CombatAudioSlotSpec;
    using omega::gameplay::ComputeFootstepCadence;
    using omega::gameplay::ComputeRecoilRecoveryRate;
    using omega::gameplay::DefaultCombatAudioCueCooldownSeconds;
    using omega::gameplay::FootstepCadenceSpec;
    using omega::gameplay::GetCombatAudioSlotSpec;
    using omega::gameplay::kCombatAudioClipSlotCount;
    using omega::gameplay::kCombatAudioCueCount;
    using omega::gameplay::RecoilKickParams;
    using omega::gameplay::RecoilKickState;
    using omega::gameplay::SelectCombatAudioSlot;
    using omega::gameplay::StepRecoilRecovery;

    // 1. CombatAudioCueKind::WeaponSwitch spec, slot fallback, and independent cooldown gate.
    static_assert(static_cast<std::uint8_t>(CombatAudioCueKind::WeaponSwitch) == 11U);
    static_assert(static_cast<std::uint8_t>(CombatAudioCueKind::Jump) == 12U);
    static_assert(static_cast<std::uint8_t>(CombatAudioCueKind::Land) == 13U);
    static_assert(kCombatAudioCueCount == 14U);
    constexpr CombatAudioSlotSpec ws_spec = GetCombatAudioSlotSpec(CombatAudioCueKind::WeaponSwitch);
    static_assert(ws_spec.primary_slot == 6U && ws_spec.fallback_slot == 3U &&
                  ws_spec.default_gain == 0.42F);
    static_assert(DefaultCombatAudioCueCooldownSeconds(CombatAudioCueKind::WeaponSwitch) == 0.10F);

    const std::array<bool, kCombatAudioClipSlotCount> primary_avail{
        false, false, false, true, false, false, true};
    const std::array<bool, kCombatAudioClipSlotCount> fallback_only{
        false, false, false, true, false, false, false};
    const std::array<bool, kCombatAudioClipSlotCount> none_avail{
        true, true, true, false, true, true, false};
    const auto ws_primary = SelectCombatAudioSlot(CombatAudioCueKind::WeaponSwitch, primary_avail);
    const auto ws_fallback = SelectCombatAudioSlot(CombatAudioCueKind::WeaponSwitch, fallback_only);
    const auto ws_missing = SelectCombatAudioSlot(CombatAudioCueKind::WeaponSwitch, none_avail);
    Check(ws_primary.has_value() && *ws_primary == 6U &&
              ws_fallback.has_value() && *ws_fallback == 3U &&
              !ws_missing.has_value(),
        "SelectCombatAudioSlot resolves WeaponSwitch primary slot 6, fallback slot 3, or nullopt");

    CombatAudioCooldownGate gate{};
    Check(gate.TryTrigger(CombatAudioCueKind::WeaponSwitch) &&
              !gate.TryTrigger(CombatAudioCueKind::WeaponSwitch) &&
              gate.TryTrigger(CombatAudioCueKind::UiSwitch),
        "WeaponSwitch cooldown gates rapid repeat switches independently from UiSwitch");
    gate.Step(0.05F);
    Check(!gate.TryTrigger(CombatAudioCueKind::WeaponSwitch),
        "WeaponSwitch remains gated midway through 0.10s cooldown");
    gate.Step(0.06F);
    Check(gate.TryTrigger(CombatAudioCueKind::WeaponSwitch),
        "WeaponSwitch re-arms after 0.10s cooldown elapses");

    // 2. FootstepCadenceSpec defaults and ComputeFootstepCadence for walk/sprint/crouch/both.
    constexpr FootstepCadenceSpec default_cadence{};
    constexpr FootstepCadenceSpec walk_cadence = ComputeFootstepCadence(false, false);
    constexpr FootstepCadenceSpec sprint_cadence = ComputeFootstepCadence(true, false);
    constexpr FootstepCadenceSpec crouch_cadence = ComputeFootstepCadence(false, true);
    constexpr FootstepCadenceSpec both_cadence = ComputeFootstepCadence(true, true);
    static_assert(walk_cadence == default_cadence);
    static_assert(walk_cadence ==
                  FootstepCadenceSpec{.cooldown_seconds = 0.36F, .stride_distance = 4.0F, .gain = 0.28F});
    static_assert(sprint_cadence ==
                  FootstepCadenceSpec{.cooldown_seconds = 0.25F, .stride_distance = 3.2F, .gain = 0.40F});
    static_assert(crouch_cadence ==
                  FootstepCadenceSpec{.cooldown_seconds = 0.50F, .stride_distance = 5.0F, .gain = 0.18F});
    static_assert(both_cadence == crouch_cadence);

    Check(sprint_cadence.cooldown_seconds < walk_cadence.cooldown_seconds &&
              walk_cadence.cooldown_seconds < crouch_cadence.cooldown_seconds &&
              sprint_cadence.stride_distance < walk_cadence.stride_distance &&
              walk_cadence.stride_distance < crouch_cadence.stride_distance &&
              crouch_cadence.gain < walk_cadence.gain &&
              walk_cadence.gain < sprint_cadence.gain &&
              both_cadence == crouch_cadence,
        "ComputeFootstepCadence orders sprint/walk/crouch cadence, stride, and gain with crouch precedence");

    CombatAudioCooldownGate step_gate{};
    Check(step_gate.TryTrigger(CombatAudioCueKind::Footstep, crouch_cadence.cooldown_seconds),
        "Footstep gate arms crouch cadence override");
    step_gate.Step(0.40F);
    Check(!step_gate.TryTrigger(CombatAudioCueKind::Footstep, crouch_cadence.cooldown_seconds),
        "Crouch footstep cadence remains gated at 0.40s (< 0.50s)");
    step_gate.Step(0.11F);
    Check(step_gate.TryTrigger(CombatAudioCueKind::Footstep, sprint_cadence.cooldown_seconds),
        "Crouch footstep cadence clears past 0.50s and accepts sprint override");

    // 3. ComputeRecoilRecoveryRate for all 4 stance/aim combinations and StepRecoilRecovery effect.
    static_assert(ComputeRecoilRecoveryRate(false, false) == 10.0F);
    static_assert(ComputeRecoilRecoveryRate(false, true) == 11.5F);
    static_assert(ComputeRecoilRecoveryRate(true, false) == 12.5F);
    static_assert(ComputeRecoilRecoveryRate(true, true) == 14.0F);

    const float stand_hip = ComputeRecoilRecoveryRate(false, false);
    const float stand_aim = ComputeRecoilRecoveryRate(false, true);
    const float crouch_hip = ComputeRecoilRecoveryRate(true, false);
    const float crouch_aim = ComputeRecoilRecoveryRate(true, true);
    Check(stand_hip == 10.0F && stand_aim == 11.5F &&
              crouch_hip == 12.5F && crouch_aim == 14.0F,
        "ComputeRecoilRecoveryRate computes exact additive crouch (+2.5) and aim (+1.5) recovery bonuses");

    const RecoilKickState kicked{.pitch_radians = 0.08F, .yaw_jitter_radians = 0.01F};
    const RecoilKickState stand_recovered = StepRecoilRecovery(
        kicked, 0.10F, RecoilKickParams{.recovery_rate_per_second = stand_hip});
    const RecoilKickState crouch_aim_recovered = StepRecoilRecovery(
        kicked, 0.10F, RecoilKickParams{.recovery_rate_per_second = crouch_aim});
    Check(crouch_aim_recovered.pitch_radians < stand_recovered.pitch_radians &&
              crouch_aim_recovered.pitch_radians > 0.0F,
        "Higher ComputeRecoilRecoveryRate decays recoil pitch faster in StepRecoilRecovery");
}

void TestWave64JumpLandCuesAndLandingGain()
{
    using omega::gameplay::CombatAudioCooldownGate;
    using omega::gameplay::CombatAudioCueKind;
    using omega::gameplay::CombatAudioSlotSpec;
    using omega::gameplay::ComputeLandingAudioGain;
    using omega::gameplay::DefaultCombatAudioCueCooldownSeconds;
    using omega::gameplay::GetCombatAudioSlotSpec;
    using omega::gameplay::kCombatAudioClipSlotCount;
    using omega::gameplay::SelectCombatAudioSlot;

    constexpr CombatAudioSlotSpec jump_spec = GetCombatAudioSlotSpec(CombatAudioCueKind::Jump);
    constexpr CombatAudioSlotSpec land_spec = GetCombatAudioSlotSpec(CombatAudioCueKind::Land);
    static_assert(jump_spec.primary_slot == 5U && jump_spec.fallback_slot == 6U &&
                  jump_spec.default_gain == 0.26F);
    static_assert(land_spec.primary_slot == 5U && land_spec.fallback_slot == 6U &&
                  land_spec.default_gain == 0.36F);
    static_assert(DefaultCombatAudioCueCooldownSeconds(CombatAudioCueKind::Jump) == 0.180F);
    static_assert(DefaultCombatAudioCueCooldownSeconds(CombatAudioCueKind::Land) == 0.160F);

    const std::array<bool, kCombatAudioClipSlotCount> primary_avail{
        false, false, false, false, false, true, true};
    const std::array<bool, kCombatAudioClipSlotCount> fallback_only{
        false, false, false, false, false, false, true};
    const std::array<bool, kCombatAudioClipSlotCount> none_avail{
        true, true, true, true, true, false, false};
    const auto jump_p = SelectCombatAudioSlot(CombatAudioCueKind::Jump, primary_avail);
    const auto jump_f = SelectCombatAudioSlot(CombatAudioCueKind::Jump, fallback_only);
    const auto land_p = SelectCombatAudioSlot(CombatAudioCueKind::Land, primary_avail);
    const auto land_f = SelectCombatAudioSlot(CombatAudioCueKind::Land, fallback_only);
    const auto land_n = SelectCombatAudioSlot(CombatAudioCueKind::Land, none_avail);
    Check(jump_p.has_value() && *jump_p == 5U && jump_f.has_value() && *jump_f == 6U &&
              land_p.has_value() && *land_p == 5U && land_f.has_value() && *land_f == 6U &&
              !land_n.has_value(),
        "SelectCombatAudioSlot resolves Jump/Land primary slot 5, fallback slot 6, or nullopt");

    CombatAudioCooldownGate gate{};
    Check(gate.TryTrigger(CombatAudioCueKind::Jump) &&
              !gate.TryTrigger(CombatAudioCueKind::Jump) &&
              gate.TryTrigger(CombatAudioCueKind::Land) &&
              !gate.TryTrigger(CombatAudioCueKind::Land),
        "Jump and Land cooldown gates operate independently");
    gate.Step(0.165F);
    Check(!gate.TryTrigger(CombatAudioCueKind::Jump) &&
              gate.TryTrigger(CombatAudioCueKind::Land),
        "Land cooldown (0.160s) clears before Jump cooldown (0.180s)");
    gate.Step(0.020F);
    Check(gate.TryTrigger(CombatAudioCueKind::Jump),
        "Jump cooldown clears after 0.180s total elapsed");

    static_assert(ComputeLandingAudioGain(-5.0F) == 0.22F);
    static_assert(ComputeLandingAudioGain(0.0F) == 0.22F);
    static_assert(ComputeLandingAudioGain(2.0F) == 0.22F);
    static_assert(ComputeLandingAudioGain(12.0F) == 0.60F);
    static_assert(ComputeLandingAudioGain(25.0F) == 0.60F);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float mid = ComputeLandingAudioGain(7.0F);
    Check(ComputeLandingAudioGain(nan) == 0.36F &&
              ComputeLandingAudioGain(inf) == 0.36F &&
              ComputeLandingAudioGain(-inf) == 0.36F &&
              std::fabs(mid - 0.41F) <= 1.0e-5F &&
              ComputeLandingAudioGain(2.0F) == 0.22F &&
              ComputeLandingAudioGain(12.0F) == 0.60F,
        "ComputeLandingAudioGain scales linearly across [2..12], clamps [0.22..0.60], and fails safe on non-finite");
}
} // namespace

int main()
{
    TestMountedRadarNearestSelection();
    TestInitializeAndInactiveGuard();
    TestWeaponSwitchingFireDryFireAndReload();
    TestGadgetConsumptionHealingAndDeathGuard();
    TestLocomotionStancesAndElapsedSaturation();
    TestRecordMissionCompletionPersistence();
    TestFlatSessionClearsRetainedVerticalSpeed();
    TestUncoveredNpcSpacingSupportAndReplay();
    TestUncoveredChasingNpcClosesToEffectiveFireRange();
    TestSessionUnderNpcReturnFireGadgetRecoveryAndTelemetryAccessors();
    TestMountedPlayerShotSegments();
    TestMountedTargetLockSelection();
    TestMountedSightConvergence();
    TestConfigureWeaponSpecsAndCadenceCooldown();
    TestPlayerLegLayer();
    TestMatchedPlayerStrafes();
    TestMountedPlayerClips();
    TestActorPoseClipSelectionAndCrossfadeBlend();
    TestGunRecoilKickAudioCooldownAndDebriefPartition();
    TestSpatialAudioMixAndEmitterSelection();
    TestPauseDossierTabSteppingAndLabels();
    TestCommandCenterSubViewTabSteppingAndLabels();
    TestNpcVisualReloadCyclePerArchetypeAndFailSafes();
    TestThrowableBounceCuePredicateAndGain();
    TestLoadoutPreviewSlotSteppingAndLabels();
    TestWave59PoseSelectionOverheadPanAndGunTelemetryHelpers();
    TestWave63WeaponSwitchFootstepCadenceAndRecoilRecoveryHelpers();
    TestWave64JumpLandCuesAndLandingGain();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " tactical gameplay session test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_tactical_gameplay_session_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
