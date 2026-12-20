// Opt-in private-data aggregate golden checkpoint replay verification across every retail level's
// mounted .COL SpatialBvh and .POP game objects (PLR:, NPC:, NOD:, INV:, WPN:, INL:). Skips
// (exit 77) unless OPENOMEGA_PRIVATE_RETAIL_DATA names an ISO image or extracted disc folder.
// Reads only; never writes disc data.
//
// Privacy: prints ONE aggregate SUMMARY line. Zero level codes, paths, object names, hashes,
// offsets, or payload bytes are ever printed; any nonzero non-level aggregate below the 32-item
// cohort floor is printed as "suppressed".

#include "tactical_mission_world.h"

#include "omega/content/game_data_service.h"
#include "omega/frontend_presentation/retail_front_end_frame.h"
#include "omega/retail/pop_game_objects_decoder.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace
{
using namespace omega;

constexpr std::uint64_t kCohortFloor = 32U;

[[nodiscard]] std::optional<std::filesystem::path> PrivateRetailDataPath()
{
#if defined(_WIN32)
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const wchar_t* const value = _wgetenv(L"OPENOMEGA_PRIVATE_RETAIL_DATA");
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    if (value == nullptr || value[0] == L'\0')
        return std::nullopt;
    return std::filesystem::path(value);
#else
    const char* const value = std::getenv("OPENOMEGA_PRIVATE_RETAIL_DATA");
    if (value == nullptr || value[0] == '\0')
        return std::nullopt;
    return std::filesystem::path(value);
#endif
}

[[nodiscard]] std::string Shown(const std::uint64_t value)
{
    if (value > 0U && value < kCohortFloor)
        return "suppressed";
    return std::to_string(value);
}

struct Fnv64 final
{
    std::uint64_t state = 14695981039346656037ULL;

    void MixBytes(const void* data, const std::size_t size) noexcept
    {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0U; i < size; ++i)
        {
            state ^= static_cast<std::uint64_t>(bytes[i]);
            state *= 1099511628211ULL;
        }
    }

    template <typename T>
    void MixValue(const T& value) noexcept
    {
        MixBytes(&value, sizeof(T));
    }

    void MixFloat(const float value) noexcept
    {
        const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
        MixValue(bits);
    }

    void MixFloat3(const asset::Float3IR& v) noexcept
    {
        MixFloat(v.x);
        MixFloat(v.y);
        MixFloat(v.z);
    }
};

[[nodiscard]] std::uint64_t HashReplayOutcome(
    const app::TacticalWorldSnapshot& snap,
    const std::vector<app::TacticalWorldStepResult>& results) noexcept
{
    Fnv64 h{};
    h.MixFloat3(snap.character.position);
    h.MixFloat3(snap.character.velocity);
    h.MixValue(snap.character.grounded);
    h.MixFloat(snap.health.hitpoints);
    h.MixValue(snap.health.alive);
    h.MixValue(snap.loadout.count);
    h.MixValue(snap.loadout.active_slot);
    for (std::uint8_t i = 0U; i < snap.loadout.count && i < gameplay::kMaxInventoryItems; ++i)
    {
        h.MixValue(snap.loadout.items[i].spec.item_id);
        h.MixValue(snap.loadout.items[i].magazine_ammo);
        h.MixValue(snap.loadout.items[i].reserve_ammo);
        h.MixValue(snap.loadout.items[i].uses_remaining);
    }
    h.MixValue(snap.shots_fired);
    h.MixValue(snap.reloads);
    h.MixValue(snap.items_used);
    h.MixValue(snap.mission_elapsed_ms);
    h.MixValue(snap.mission_completed);
    h.MixValue(snap.in_cover);
    h.MixValue(snap.active_checkpoint_mask);
    h.MixValue(snap.player_armor);
    h.MixFloat(snap.danger_level);
    h.MixFloat(snap.fire_cooldown_seconds);
    h.MixValue(snap.shots_hit);
    h.MixValue(snap.npcs_neutralized);
    h.MixFloat(snap.total_damage_taken);
    h.MixValue(snap.mission_checkpoint.active_mask);
    h.MixValue(snap.mission_checkpoint.completed_mask);
    h.MixValue(snap.mission_checkpoint.checkpoint_mask);
    h.MixValue(snap.mission_checkpoint.outcome);
    h.MixValue(snap.npcs.size());
    for (const app::MissionNpcEntry& npc : snap.npcs)
    {
        h.MixValue(npc.id);
        h.MixFloat3(npc.character.position);
        h.MixFloat3(npc.character.velocity);
        h.MixValue(npc.ai.state);
        h.MixFloat(npc.ai.timer);
        h.MixFloat(npc.health.hitpoints);
        h.MixValue(npc.defeated);
        h.MixValue(npc.was_alerted);
        h.MixValue(npc.cover_box_index);
        h.MixValue(npc.in_cover);
        h.MixValue(npc.peeking_from_cover);
        h.MixFloat(npc.cover_cycle_seconds);
        h.MixValue(npc.burst_shots_remaining);
    }
    h.MixValue(snap.triggers.size());
    for (const app::MissionTriggerEntry& trig : snap.triggers)
    {
        h.MixValue(trig.objective_id);
        h.MixValue(trig.triggered);
    }
    h.MixValue(snap.pickups.size());
    for (const app::MissionPickupState& pickup : snap.pickups)
    {
        h.MixValue(pickup.id);
        h.MixValue(pickup.collected);
    }
    h.MixValue(results.size());
    for (const app::TacticalWorldStepResult& r : results)
    {
        h.MixValue(r.player_result.fired);
        h.MixValue(r.player_result.reloaded);
        h.MixValue(r.hit_npc);
        h.MixValue(r.defeated_npc);
        h.MixValue(r.npc_alerted);
        h.MixValue(r.cover_snapped);
        h.MixValue(r.pickup_collected);
        h.MixValue(r.objective_advanced);
        h.MixValue(r.mission_just_completed);
        h.MixValue(r.active_checkpoint_mask);
    }
    return h.state;
}
} // namespace

int main()
{
    const auto root = PrivateRetailDataPath();
    if (!root)
    {
        std::cout << "SKIP mission_checkpoint_disc_tests: OPENOMEGA_PRIVATE_RETAIL_DATA is unset\n";
        return 77;
    }

    auto service = content::GameDataService::Open({.root = *root});
    if (!service)
    {
        std::cout << "ERROR open failed: " << content::GameDataErrorCodeName(service.error().code)
                  << "\n";
        return 1;
    }

    const auto levels = service->ListAvailableLevels();
    if (!levels || levels->empty())
    {
        std::cout << "ERROR no levels enumerated\n";
        return 1;
    }

    std::uint64_t levels_checked = 0U;
    std::uint64_t total_collision_tris = 0U;
    std::uint64_t total_pop_npcs = 0U;
    std::uint64_t total_pop_pickups = 0U;
    std::uint64_t total_nav_linked_npcs = 0U;
    std::uint64_t replay_matches = 0U;
    std::uint64_t mismatches = 0U;
    std::uint64_t errors = 0U;

    for (const content::AvailableLevelInfo& info : *levels)
    {
        ++levels_checked;
        const auto manifest = service->LoadLevelManifest(info.level_code);
        if (!manifest)
        {
            ++errors;
            continue;
        }
        const auto spatial = service->LoadLevelSpatial(*manifest);
        const auto pop = service->LoadLevelGameObjects(info.level_code);
        if (!spatial || !pop)
        {
            ++errors;
            continue;
        }

        auto world = std::make_unique<app::TacticalMissionWorld>();
        app::TacticalGameplaySession session{};
        world->InitializeFromPop(*pop, spatial->terrain_cells, asset::Float3IR{}, session);

        total_collision_tris += world->collision_triangle_count();
        total_pop_npcs += world->npcs().size();
        total_pop_pickups += world->pickup_count();
        total_nav_linked_npcs += world->nav_linked_npc_count();

        // Warm-up 10 frames before capturing golden checkpoint.
        for (int i = 0; i < 10; ++i)
        {
            static_cast<void>(world->StepWorld(
                session,
                app::TacticalStepInput{.move_forward = 0.75F, .step_ms = 32U},
                {0.0F, 1.0F, 0.0F},
                false));
        }

        const app::TacticalWorldSnapshot checkpoint = world->CaptureCheckpoint(session);

        auto run_20_frames = [&](std::vector<app::TacticalWorldStepResult>& out)
            -> app::TacticalWorldSnapshot
        {
            out.clear();
            out.reserve(20U);
            for (int i = 0; i < 20; ++i)
            {
                const app::TacticalStepInput in{
                    .select_sidearm = (i == 8),
                    .fire_pressed = (i % 4 == 1),
                    .reload_pressed = (i == 14),
                    .move_forward = (i < 12) ? 1.0F : -0.5F,
                    .move_right = (i % 2 == 0) ? 0.5F : -0.25F,
                    .sprint_held = (i < 6),
                    .crouch_held = (i >= 15),
                    .step_ms = 32U,
                };
                out.push_back(world->StepWorld(session, in, {0.0F, 1.0F, 0.0F}, i == 5));
            }
            return world->CaptureCheckpoint(session);
        };

        std::vector<app::TacticalWorldStepResult> run_a_results;
        const app::TacticalWorldSnapshot run_a_snap = run_20_frames(run_a_results);
        const std::uint64_t hash_a = HashReplayOutcome(run_a_snap, run_a_results);

        // Diverge with extra movement + firing.
        for (int i = 0; i < 12; ++i)
        {
            static_cast<void>(world->StepWorld(
                session,
                app::TacticalStepInput{
                    .fire_pressed = true,
                    .move_forward = -1.0F,
                    .move_right = 1.0F,
                    .step_ms = 50U,
                },
                {1.0F, 0.0F, 0.0F},
                false));
        }

        if (!world->RestoreCheckpoint(session, checkpoint))
        {
            ++errors;
            continue;
        }
        if (!(world->CaptureCheckpoint(session) == checkpoint))
        {
            ++mismatches;
            continue;
        }

        std::vector<app::TacticalWorldStepResult> run_b_results;
        const app::TacticalWorldSnapshot run_b_snap = run_20_frames(run_b_results);
        const std::uint64_t hash_b = HashReplayOutcome(run_b_snap, run_b_results);

        if (hash_a == hash_b && run_a_snap == run_b_snap && run_a_results == run_b_results)
            ++replay_matches;
        else
            ++mismatches;
    }

    std::cout << "SUMMARY mission_checkpoint_disc_tests: levels=" << levels_checked
              << " collision_tris=" << Shown(total_collision_tris)
              << " pop_npcs=" << Shown(total_pop_npcs)
              << " pop_pickups=" << Shown(total_pop_pickups)
              << " nav_linked_npcs=" << Shown(total_nav_linked_npcs)
              << " replay_matches=" << replay_matches
              << " mismatches=" << mismatches
              << " errors=" << errors << "\n";

    // Verify genuine disc vanilla UI screens & arcade HUD load and compose cleanly on mounted data.
    std::uint32_t ui_screens_ok = 0U;
    if (const auto cmd = service->LoadRetailUiScreen(content::RetailUiScreenKey::CommandCenter);
        cmd.has_value())
    {
        if (const auto frame = frontend::presentation::ComposeRetailCommandCenterFrame(*cmd);
            frame && frame->width == 640U && frame->height == 448U)
            ++ui_screens_ok;
    }
    const auto base = service->LoadRetailUiScreen(content::RetailUiScreenKey::InGameBaseShell);
    const auto pause = service->LoadRetailUiScreen(content::RetailUiScreenKey::InGamePauseMenu);
    const auto sum = service->LoadRetailUiScreen(content::RetailUiScreenKey::MissionSummary);
    if (base && pause && sum)
    {
        ++ui_screens_ok; // InGameBaseShell
        if (const auto f_pause = frontend::presentation::ComposeRetailInGamePauseFrame(*pause, *base);
            f_pause && f_pause->width == 640U && f_pause->height == 448U)
            ++ui_screens_ok;
        if (const auto f_sum = frontend::presentation::ComposeRetailMissionSummaryFrame(*sum, *base);
            f_sum && f_sum->width == 640U && f_sum->height == 448U)
            ++ui_screens_ok;
    }
    if (const auto hud = service->LoadRetailArcadeHudBundle(); hud.has_value())
    {
        const auto* fnt = pause ? pause->ResolveFont("") : nullptr;
        const auto* atlas = (pause && fnt != nullptr) ? pause->ResolveFontAtlas(*fnt) : nullptr;
        if (const auto f_hud = frontend::presentation::ComposeRetailArcadeHudFrame(
                *hud, {.ammo_in_mag = 12U, .ammo_reserve = 120U, .hud_font = fnt, .hud_font_atlas = atlas});
            f_hud && f_hud->width == 640U && f_hud->height == 448U)
            ++ui_screens_ok;
    }
    const content::FrontEndScreenBundle* base_ptr = base ? &*base : nullptr;
    for (const content::RetailUiScreenKey sub_key : {
             content::RetailUiScreenKey::OptionsMenu,
             content::RetailUiScreenKey::AgentMenu,
             content::RetailUiScreenKey::ShellModal,
             content::RetailUiScreenKey::MpJoinLobby,
             content::RetailUiScreenKey::Briefing,
             content::RetailUiScreenKey::Dossiers,
             content::RetailUiScreenKey::EquipSetup,
             content::RetailUiScreenKey::EquipModify,
             content::RetailUiScreenKey::OptionsAdvanced,
             content::RetailUiScreenKey::Medals,
             content::RetailUiScreenKey::Ranks,
             content::RetailUiScreenKey::Stats,
         })
    {
        if (const auto bundle = service->LoadRetailUiScreen(sub_key); bundle.has_value())
        {
            if (const auto frame = frontend::presentation::ComposeRetailSubViewFrame(
                    *bundle, base_ptr,
                    {.heading = "VERIFY",
                     .adapt_ps2_text_for_pc = true,
                     .suppress_static_gui_text = true});
                frame && frame->width == 640U && frame->height == 448U)
            {
                ++ui_screens_ok;
            }
        }
    }
    std::cout << "  disc_ui_screens=" << ui_screens_ok << "/17\n";
    if (ui_screens_ok != 17U)
    {
        std::cout << "ERROR retail UI disc composition failed\n";
        return 1;
    }

    if (levels_checked == 0U || total_collision_tris == 0U || total_pop_npcs == 0U ||
        replay_matches != levels_checked)
    {
        std::cout << "ERROR non-vacuity or replay match count check failed\n";
        return 1;
    }
    return (mismatches == 0U && errors == 0U) ? 0 : 1;
}
