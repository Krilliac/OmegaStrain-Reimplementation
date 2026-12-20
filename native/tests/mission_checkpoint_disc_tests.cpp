// Opt-in private-data aggregate golden checkpoint replay verification across every retail level's
// mounted .COL SpatialBvh and .POP game objects (PLR:, NPC:, NOD:, INV:, WPN:, INL:). Skips
// (exit 77) unless OPENOMEGA_PRIVATE_RETAIL_DATA names an ISO image or extracted disc folder.
// Reads only; never writes disc data.
//
// Privacy: prints ONE aggregate SUMMARY line. Zero level codes, paths, object names, hashes,
// offsets, or payload bytes are ever printed; any nonzero non-level aggregate below the 32-item
// cohort floor is printed as "suppressed".

#include "tactical_mission_world.h"

#include "omega/asset/interchange_exporters.h"
#include "omega/content/game_data_service.h"
#include "omega/frontend_presentation/retail_front_end_frame.h"
#include "omega/profiles/campaign_progress.h"
#include "omega/retail/pop_game_objects_decoder.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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

[[nodiscard]] std::optional<std::filesystem::path> DiscUiDumpDirPath()
{
#if defined(_WIN32)
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const wchar_t* const value = _wgetenv(L"OPENOMEGA_DISC_UI_DUMP_DIR");
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    if (value == nullptr || value[0] == L'\0')
        return std::nullopt;
    return std::filesystem::path(value);
#else
    const char* const value = std::getenv("OPENOMEGA_DISC_UI_DUMP_DIR");
    if (value == nullptr || value[0] == '\0')
        return std::nullopt;
    return std::filesystem::path(value);
#endif
}

[[nodiscard]] bool DumpDiscUiFrame2xPng(
    const std::filesystem::path& dump_dir,
    const std::string_view file_name,
    const frontend::presentation::OwnedRgba8Frame& frame)
{
    if (frame.width == 0U || frame.height == 0U ||
        frame.pixels.size() !=
            static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 4U)
    {
        return false;
    }
    const std::uint32_t out_w = frame.width * 2U;
    const std::uint32_t out_h = frame.height * 2U;
    std::vector<std::uint8_t> upscaled(
        static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h) * 4U, 0U);
    for (std::uint32_t y = 0U; y < frame.height; ++y)
    {
        for (std::uint32_t x = 0U; x < frame.width; ++x)
        {
            const std::size_t src =
                (static_cast<std::size_t>(y) * frame.width + x) * 4U;
            const std::array<std::uint8_t, 4U> px{
                frame.pixels[src + 0U], frame.pixels[src + 1U],
                frame.pixels[src + 2U], frame.pixels[src + 3U]};
            for (std::uint32_t dy = 0U; dy < 2U; ++dy)
            {
                const std::size_t row =
                    static_cast<std::size_t>(y * 2U + dy) * out_w;
                for (std::uint32_t dx = 0U; dx < 2U; ++dx)
                {
                    const std::size_t dst = (row + (x * 2U + dx)) * 4U;
                    upscaled[dst + 0U] = px[0U];
                    upscaled[dst + 1U] = px[1U];
                    upscaled[dst + 2U] = px[2U];
                    upscaled[dst + 3U] = px[3U];
                }
            }
        }
    }
    const auto png = asset::ExportRgba8ToPng(
        out_w, out_h, std::span<const std::uint8_t>{upscaled});
    if (!png.has_value())
        return false;
    std::ofstream out(
        dump_dir / std::filesystem::path(file_name), std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(reinterpret_cast<const char*>(png->data()),
        static_cast<std::streamsize>(png->size()));
    return out.good();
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
    const std::optional<std::filesystem::path> dump_dir = DiscUiDumpDirPath();
    std::uint32_t dumped_pngs = 0U;
    if (dump_dir.has_value())
    {
        std::error_code dir_ec;
        std::filesystem::create_directories(*dump_dir, dir_ec);
    }
    std::uint32_t ui_screens_ok = 0U;
    const auto cmd = service->LoadRetailUiScreen(content::RetailUiScreenKey::CommandCenter);
    if (cmd.has_value())
    {
        if (const auto frame = frontend::presentation::ComposeRetailCommandCenterFrame(*cmd);
            frame && frame->width == 640U && frame->height == 448U)
        {
            ++ui_screens_ok;
        }
        if (dump_dir.has_value())
        {
            const frontend::presentation::RetailCommandCenterFrameParams qa_cc{
                .level_code = "SECTOR 01",
                .agent_callsign = "OPERATIVE",
                .rank_label = "R8",
                .primary_title = "OPERATION ALPHA",
                .secondary_title = "SECTOR 01  (18/18 CLEARED)",
                .animation_tick = 0U,
                .adapt_ps2_text_for_pc = true,
                .selected_mission_index = 0U,
                .mission_count = 18U,
                .campaign_stats_line = "CAMPAIGN: 18/18 CLEARED | SCORE 36000",
                .agency_rank_label = "R8 DIRECTOR",
                .completed_mission_mask = 0x3FFFFU,
                .agency_medals_line =
                    "MEDALS: 6/6  [FIRST DEPLOY | FIELD VET | SENIOR OP | CAMPAIGN | SHARPSHOOTER | GHOST]",
            };
            if (const auto qa_frame =
                    frontend::presentation::ComposeRetailCommandCenterFrame(*cmd, qa_cc);
                qa_frame && DumpDiscUiFrame2xPng(*dump_dir, "cmdcentr_hub_1280x896.png", *qa_frame))
            {
                ++dumped_pngs;
            }
        }
    }
    const auto base = service->LoadRetailUiScreen(content::RetailUiScreenKey::InGameBaseShell);
    const auto pause = service->LoadRetailUiScreen(content::RetailUiScreenKey::InGamePauseMenu);
    const auto sum = service->LoadRetailUiScreen(content::RetailUiScreenKey::MissionSummary);
    if (base && pause && sum)
    {
        ++ui_screens_ok; // InGameBaseShell
        if (const auto f_pause = frontend::presentation::ComposeRetailInGamePauseFrame(*pause, *base);
            f_pause && f_pause->width == 640U && f_pause->height == 448U)
        {
            ++ui_screens_ok;
            if (dump_dir.has_value() &&
                DumpDiscUiFrame2xPng(*dump_dir, "pause_main_1280x896.png", *f_pause))
            {
                ++dumped_pngs;
            }
        }
        if (const auto f_sum = frontend::presentation::ComposeRetailMissionSummaryFrame(*sum, *base);
            f_sum && f_sum->width == 640U && f_sum->height == 448U)
        {
            ++ui_screens_ok;
        }
        if (dump_dir.has_value())
        {
            constexpr std::array<std::string_view, 3U> kSumLines{{
                "PRIMARY OBJECTIVES COMPLETE",
                "BONUS OBJECTIVES COMPLETE",
                "ACCURACY: 92%   DAMAGE TAKEN: 0",
            }};
            const frontend::presentation::RetailMissionSummaryFrameParams qa_sum{
                .show_failed_tab = false,
                .heading_override = "MISSION COMPLETE",
                .summary_lines = kSumLines,
                .completed_value = "4 / 4",
                .time_value = "03:12",
                .par_value = "05:00",
                .continue_prompt = "ENTER: CONTINUE   TAB: FAILED TAB",
                .adapt_ps2_text_for_pc = true,
                .agency_rank_label = "AGENT IV DIRECTOR",
                .campaign_progress_line = "CAMPAIGN: 18/18 CLEARED | SCORE 36000",
                .agency_medals_line =
                    "MEDALS: 6/6  [FIRST DEPLOY | FIELD VET | SENIOR OP | CAMPAIGN | SHARPSHOOTER | GHOST]",
            };
            if (const auto qa_sum_frame =
                    frontend::presentation::ComposeRetailMissionSummaryFrame(*sum, *base, qa_sum);
                qa_sum_frame &&
                DumpDiscUiFrame2xPng(*dump_dir, "summary_debrief_1280x896.png", *qa_sum_frame))
            {
                ++dumped_pngs;
            }
        }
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
            if (dump_dir.has_value())
            {
                auto dump_sub = [&](const std::string_view fname,
                                    const content::FrontEndScreenBundle* const shell,
                                    const std::string_view heading,
                                    const std::string_view subheading,
                                    const std::span<const std::string_view> lines,
                                    const std::string_view footer) {
                    if (const auto qa = frontend::presentation::ComposeRetailSubViewFrame(
                            *bundle, shell,
                            {.heading = heading,
                             .subheading = subheading,
                             .body_lines = lines,
                             .footer_prompt = footer,
                             .adapt_ps2_text_for_pc = true,
                             .suppress_static_gui_text = true});
                        qa && DumpDiscUiFrame2xPng(*dump_dir, fname, *qa))
                    {
                        ++dumped_pngs;
                    }
                };
                switch (sub_key)
                {
                case content::RetailUiScreenKey::OptionsMenu:
                {
                    constexpr std::array<std::string_view, 2U> lines{{
                        "PC KEYBINDINGS & AUDIO SETTINGS",
                        "SUPPRESS_STATIC_GUI_TEXT = TRUE",
                    }};
                    dump_sub("modal_gameopt_1280x896.png", nullptr,
                        "OPTIONS", "GAMEOPT BACKDROP", lines, "ESC: BACK");
                    break;
                }
                case content::RetailUiScreenKey::OptionsAdvanced:
                {
                    constexpr std::array<std::string_view, 2U> lines{{
                        "GRAPHICS & ACCESSIBILITY SETTINGS",
                        "SUPPRESS_STATIC_GUI_TEXT = TRUE",
                    }};
                    dump_sub("modal_gameopt2_1280x896.png", nullptr,
                        "ADVANCED OPTIONS", "GAMEOPT2 BACKDROP", lines, "ESC: BACK");
                    break;
                }
                case content::RetailUiScreenKey::AgentMenu:
                {
                    constexpr std::array<std::string_view, 2U> lines{{
                        "OPERATIVE LOADOUT & UNIFORM VARIANT",
                        "SUPPRESS_STATIC_GUI_TEXT = TRUE",
                    }};
                    dump_sub("modal_agentopn_1280x896.png", nullptr,
                        "AGENT OPTIONS", "AGENTOPN BACKDROP", lines, "ESC: BACK");
                    break;
                }
                case content::RetailUiScreenKey::ShellModal:
                {
                    constexpr std::array<std::string_view, 2U> lines{{
                        "SAVE SLOTS & PROFILE MANAGEMENT",
                        "SUPPRESS_STATIC_GUI_TEXT = TRUE",
                    }};
                    dump_sub("modal_shell_1280x896.png", nullptr,
                        "SAVE SLOTS", "SHELL BACKDROP", lines, "ESC: BACK");
                    break;
                }
                case content::RetailUiScreenKey::MpJoinLobby:
                {
                    constexpr std::array<std::string_view, 2U> lines{{
                        "LAN CO-OP LOBBY & SESSION DISCOVERY",
                        "SUPPRESS_STATIC_GUI_TEXT = TRUE",
                    }};
                    dump_sub("modal_joinmis_1280x896.png", nullptr,
                        "CO-OP LOBBY", "JOINMIS BACKDROP", lines, "ESC: BACK");
                    break;
                }
                case content::RetailUiScreenKey::Briefing:
                {
                    constexpr std::array<std::string_view, 3U> lines{{
                        "SECTOR 1 / 18: SECTOR 01 [READY]",
                        "CAMPAIGN ZONES CLEARED: 18 / 18",
                        "MEDALS EARNED: 6 / 6",
                    }};
                    dump_sub("pause_briefing_1280x896.png", base_ptr,
                        "BRIEFING", "MISSION BRIEFING", lines, "[ / ] TAB   ESC: RESUME");
                    dump_sub("cmdcentr_briefing_1280x896.png", base_ptr,
                        "MISSION BRIEFING", "SECTOR 01", lines,
                        "TAB: HUB [BRIEFING] MEDALS DOSSIER (A/D)");
                    break;
                }
                case content::RetailUiScreenKey::EquipSetup:
                {
                    constexpr std::array<std::string_view, 3U> lines{{
                        "SLOT: PRIMARY   CLASS: CARBINE [.GUN]",
                        "MAGAZINE: 30 / 120   RELOAD: 1.45S",
                        "GADGET: TACTICAL THROWABLE",
                    }};
                    dump_sub("pause_eqsetup_1280x896.png", base_ptr,
                        "LOADOUT", "EQUIPMENT SETUP", lines,
                        "[ / ] TAB  R: MODIFY  ESC: RESUME");
                    break;
                }
                case content::RetailUiScreenKey::EquipModify:
                {
                    constexpr std::array<std::string_view, 5U> lines{{
                        "SLOT: PRIMARY   CLASS: CARBINE [.GUN]",
                        "MAG: 30 / 120   RPM: 600",
                        "RELOAD: 1.45S   RANGE: 55M   DMG: 24",
                        "BARREL: TACTICAL   SPREAD: 1.10 DEG",
                        "CURVE SOURCE: RETAIL .GUN TABLE",
                    }};
                    dump_sub("pause_eqmodify_1280x896.png", base_ptr,
                        "LOADOUT MODIFY", "WEAPON TUNING", lines,
                        "[ / ] TAB  R: SETUP  ESC: RESUME");
                    break;
                }
                case content::RetailUiScreenKey::Stats:
                {
                    constexpr std::array<std::string_view, 3U> lines{{
                        "RANK: R8 DIRECTOR",
                        "CAMPAIGN: 18/18 CLEARED | SCORE 36000",
                        "SQUAD LINK: SOLO   PEERS: 0",
                    }};
                    dump_sub("pause_stats_1280x896.png", base_ptr,
                        "AGENCY", "CAREER STATS", lines, "[ / ] TAB   ESC: RESUME");
                    break;
                }
                case content::RetailUiScreenKey::Medals:
                {
                    constexpr std::array<std::string_view, 9U> lines{{
                        "RANK TIER: R8 DIRECTOR",
                        "CAMPAIGN: 18/18 CLEARED | SCORE 36000",
                        "MEDALS EARNED: 6 / 6",
                        "  * FIRST DEPLOYMENT",
                        "  * FIELD VETERAN",
                        "  * SENIOR OPERATIVE",
                        "  * CAMPAIGN CLEAR",
                        "  * SHARPSHOOTER",
                        "  * GHOST PROTOCOL",
                    }};
                    dump_sub("pause_medals_1280x896.png", base_ptr,
                        "MEDALS", "AGENCY COMMENDATIONS", lines, "[ / ] TAB   ESC: RESUME");
                    dump_sub("cmdcentr_medals_1280x896.png", base_ptr,
                        "AGENCY MEDALS", "R8 - DIRECTOR", lines,
                        "VIEW: HUB BRIEF [MEDALS] DOSS  R:RANKS");
                    break;
                }
                case content::RetailUiScreenKey::Dossiers:
                {
                    constexpr std::array<std::string_view, 4U> lines{{
                        "CALLSIGN: OPERATIVE",
                        "AGENCY RANK: R8 DIRECTOR",
                        "UNIFORM VARIANT: BODY 1/4   HEAD 1/4",
                        "MEDALS EARNED: 6 / 6",
                    }};
                    dump_sub("cmdcentr_dossiers_1280x896.png", base_ptr,
                        "OPERATIVE DOSSIER", "AGENT: OPERATIVE", lines,
                        "TAB: HUB BRIEFING MEDALS [DOSSIER] (A/D)");
                    break;
                }
                case content::RetailUiScreenKey::Ranks:
                {
                    std::array<std::string, profiles::kAgencyRankTierCount> rank_rows_owned{};
                    std::array<std::string_view, profiles::kAgencyRankTierCount> rank_rows_views{};
                    for (std::uint32_t tier = 1U; tier <= profiles::kAgencyRankTierCount; ++tier)
                    {
                        rank_rows_owned[tier - 1U] =
                            profiles::FormatAgencyRankLadderRow(tier, 8U, 18U);
                        rank_rows_views[tier - 1U] = rank_rows_owned[tier - 1U];
                    }
                    dump_sub("cmdcentr_ranks_1280x896.png", base_ptr,
                        "AGENCY RANK LADDER", "R8 - DIRECTOR", rank_rows_views,
                        "VIEW: HUB BRIEF [RANKS] DOSS  R:MEDALS");
                    break;
                }
                default:
                    break;
                }
            }
        }
    }
    std::cout << "  disc_ui_screens=" << ui_screens_ok << "/17\n";
    if (dump_dir.has_value())
        std::cout << "  disc_ui_png_dumps=" << dumped_pngs << "\n";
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
