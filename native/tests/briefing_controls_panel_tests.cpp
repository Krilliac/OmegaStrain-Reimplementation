#include "briefing_controls_panel.h"
#include "pc_controls_view.h"
#include "level_browser_view.h"

#include <algorithm>

#include "omega/persistence/save_database.h"
#include "omega/profiles/campaign_progress.h"
#include "omega/profiles/character_catalog.h"
#include "omega/profiles/profile_catalog.h"
#include "omega/runtime/input_bindings.h"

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
#include <vector>

namespace
{
using omega::app::ApplyMountedBriefingMetadata;
using omega::app::BriefingRoomSession;
using omega::app::BriefingSceneEntry;
using omega::app::BriefingSceneErrorCode;
using omega::app::BriefingSceneErrorCodeName;
using omega::app::BuildMountedLevelBriefingScenes;
using omega::app::DefaultProjectBriefingScenes;
using omega::app::FormatBindingDisplayToken;
using omega::app::FormatConflictMessage;
using omega::app::InteractiveControlsEditor;
using omega::app::kMaxBriefingDisplayLabelBytes;
using omega::app::kMaxBriefingMetadataLineBytes;
using omega::app::kMaxBriefingScenes;
using omega::app::kMaxBriefingTextBytes;
using omega::app::MountedBriefingMetadataPatch;
using omega::persistence::SaveDatabase;
using omega::persistence::SaveDatabaseConfig;
using omega::profiles::CampaignProgress;
using omega::profiles::CampaignProgressErrorCode;
using omega::profiles::CampaignProgressState;
using omega::profiles::CampaignProgressStore;
using omega::profiles::CharacterCatalog;
using omega::profiles::CharacterId;
using omega::profiles::CharacterMetadata;
using omega::profiles::FormatCampaignBriefLine;
using omega::profiles::kCampaignProgressMaxMissions;
using omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
using omega::profiles::MissionProgressRecord;
using omega::profiles::MissionProgressStatus;
using omega::profiles::ProfileCatalog;
using omega::profiles::ProfileId;
using omega::profiles::ProfileMetadata;
using omega::runtime::BindingSlot;
using omega::runtime::DefaultInputBindingProfile;
using omega::runtime::DetectConflicts;
using omega::runtime::InputBindingErrorCode;
using omega::runtime::InputBindingProfile;
using omega::runtime::kLogicalInputActionCount;
using omega::runtime::LogicalInputAction;
using omega::runtime::NeutralControlBinding;
using omega::runtime::NeutralControlDevice;
using omega::runtime::NeutralGamepadButton;
using omega::runtime::NeutralKeyCode;
using omega::runtime::NeutralMouseButton;
using omega::runtime::RebindAction;
using omega::runtime::RebindConflictPolicy;
using omega::runtime::ValidateInputBindingProfile;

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
        const std::uint64_t seq = counter.fetch_add(1U, std::memory_order_relaxed);
        path = std::filesystem::temp_directory_path() /
               ("openomega-" + std::string(tag) + "-" + std::to_string(ticks) + "-" +
                std::to_string(seq));
        std::error_code ec;
        std::filesystem::create_directories(path, ec);
    }

    ~TempDir()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }

    TempDir(const TempDir &) = delete;
    TempDir &operator=(const TempDir &) = delete;
};

SaveDatabaseConfig MakeDbConfig(const std::filesystem::path &dir)
{
    SaveDatabaseConfig config;
    config.directory = dir;
    config.limits.max_key_bytes = kCampaignProgressRecommendedMaxKeyBytes;
    return config;
}

ProfileId TestProfileId()
{
    return ProfileId::FromBytes({0x21U, 0x22U, 0x23U, 0x24U, 0x25U, 0x26U, 0x27U, 0x28U, 0x29U,
                                 0x2aU, 0x2bU, 0x2cU, 0x2dU, 0x2eU, 0x2fU, 0x30U});
}

CharacterId TestCharacterId()
{
    return CharacterId::FromBytes({0xb1U, 0xb2U, 0xb3U, 0xb4U, 0xb5U, 0xb6U, 0xb7U, 0xb8U, 0xb9U,
                                   0xbaU, 0xbbU, 0xbcU, 0xbdU, 0xbeU, 0xbfU, 0xc0U});
}

void SeedProfileAndCharacter(SaveDatabase &db, const ProfileId profile_id,
                             const CharacterId character_id)
{
    ProfileCatalog profiles(db);
    const auto p = profiles.Create(
        profile_id, ProfileMetadata{
                        .display_name = "BriefingTestProfile",
                        .created_unix_milliseconds = 1'000U,
                        .modified_unix_milliseconds = 1'000U,
                    });
    Check(p.has_value(), "seed parent profile for briefing tests");

    CharacterCatalog characters(db);
    const auto c = characters.Create(
        profile_id, character_id,
        CharacterMetadata{
            .display_name = "BriefingTestAgent",
            .created_unix_milliseconds = 2'000U,
            .modified_unix_milliseconds = 2'000U,
        });
    Check(c.has_value(), "seed parent character for briefing tests");
}

void TestBriefingRoomDefaultsGatingAndNavigation()
{
    const std::vector<BriefingSceneEntry> defaults = DefaultProjectBriefingScenes();
    Check(defaults.size() == 3U && defaults[0].mission_slot == 0U &&
              defaults[0].scene_id == "training_courtyard" && defaults[0].prereq_count == 0U &&
              defaults[1].mission_slot == 1U && defaults[1].scene_id == "dockyard_infiltration" &&
              defaults[1].prereq_count == 1U && defaults[1].prereq_slots[0] == 0U &&
              defaults[2].mission_slot == 2U && defaults[2].scene_id == "research_facility" &&
              defaults[2].prereq_count == 1U && defaults[2].prereq_slots[0] == 1U,
          "DefaultProjectBriefingScenes returns the 3 clean-room SDK-6 project scenes");

    BriefingRoomSession session;
    Check(session.scenes() == defaults && session.selected_index() == 0U &&
              session.selected_scene() != nullptr &&
              session.selected_scene()->scene_id == "training_courtyard",
          "fresh BriefingRoomSession starts on scene 0 of the default project roster");
    Check(session.brief_line() == FormatCampaignBriefLine(CampaignProgressState{}) &&
              session.summary().total_missions_recorded == 0U &&
              session.summary().completed_missions == 0U,
          "fresh BriefingRoomSession initializes summary and brief_line consistently");

    // Prerequisite gating on empty progress: slot 0 unlocked, slots 1 & 2 locked.
    Check(session.IsSceneUnlocked(0U) && !session.IsSceneUnlocked(1U) &&
              !session.IsSceneUnlocked(2U) && !session.IsSceneUnlocked(3U),
          "empty progress unlocks slot 0 and keeps slots 1, 2, and out-of-range locked");
    Check(session.CanDeploySelectedScene(), "slot 0 is immediately deployable on fresh state");
    const std::string hud_slot0 = session.FormatSelectedSceneHudLine();
    Check(hud_slot0.find("TRAINING COURTYARD") != std::string::npos &&
              hud_slot0.find("READY") != std::string::npos,
          "slot 0 HUD line reports scene label and READY badge");

    // Navigation bounds clamping.
    session.SelectPreviousScene();
    Check(session.selected_index() == 0U, "SelectPreviousScene clamps at index 0");
    session.SelectNextScene();
    Check(session.selected_index() == 1U && !session.CanDeploySelectedScene(),
          "SelectNextScene advances to locked dockyard_infiltration");
    const std::string hud_slot1_locked = session.FormatSelectedSceneHudLine();
    Check(hud_slot1_locked.find("DOCKYARD INFILTRATION") != std::string::npos &&
              hud_slot1_locked.find("LOCKED") != std::string::npos,
          "locked slot 1 HUD line reports scene label and LOCKED badge");
    session.SelectNextScene();
    Check(session.selected_index() == 2U && !session.CanDeploySelectedScene(),
          "SelectNextScene advances to locked research_facility");
    session.SelectNextScene();
    Check(session.selected_index() == 2U, "SelectNextScene clamps at final scene index");
    Check(!session.SelectScene(99U) && session.selected_index() == 2U,
          "SelectScene rejects out-of-range index without changing selection");
    session.SelectPreviousScene();
    session.SelectPreviousScene();
    Check(session.selected_index() == 0U, "SelectPreviousScene steps back cleanly to index 0");

    // Unlocked (not Completed) slot 0 does NOT unlock slot 1.
    CampaignProgressState unlocked_only{
        .missions = {MissionProgressRecord{
            .mission_slot = 0U,
            .status = MissionProgressStatus::Unlocked,
            .best_score = 0U,
            .best_time_milliseconds = 0U,
            .checkpoint_mask = 0x1U,
        }},
        .updated_unix_milliseconds = 3'000U,
    };
    session.UpdateCampaignProgress(unlocked_only);
    Check(session.IsSceneUnlocked(0U) && !session.IsSceneUnlocked(1U) &&
              !session.IsSceneUnlocked(2U),
          "Unlocked-only slot 0 does not unlock slot 1");

    // Completed slot 0 unlocks slot 1 while keeping slot 2 locked.
    CampaignProgressState after_slot0{
        .missions = {MissionProgressRecord{
            .mission_slot = 0U,
            .status = MissionProgressStatus::Completed,
            .best_score = 4'200U,
            .best_time_milliseconds = 95'000U,
            .checkpoint_mask = 0b0111U,
        }},
        .updated_unix_milliseconds = 4'000U,
    };
    session.UpdateCampaignProgress(after_slot0);
    Check(session.IsSceneUnlocked(0U) && session.IsSceneUnlocked(1U) &&
              !session.IsSceneUnlocked(2U) && session.summary().completed_missions == 1U &&
              session.summary().total_objectives_completed == 3U &&
              session.summary().total_best_score == 4'200U &&
              session.brief_line() == FormatCampaignBriefLine(after_slot0),
          "completing slot 0 unlocks slot 1 and refreshes summary + brief_line");
    Check(session.SelectScene(1U) && session.CanDeploySelectedScene(),
          "selected slot 1 becomes deployable after slot 0 completion");

    // Completing slot 1 unlocks slot 2.
    CampaignProgressState after_slot1 = after_slot0;
    after_slot1.missions.push_back(MissionProgressRecord{
        .mission_slot = 1U,
        .status = MissionProgressStatus::Completed,
        .best_score = 5'800U,
        .best_time_milliseconds = 82'000U,
        .checkpoint_mask = 0b1111U,
    });
    after_slot1.updated_unix_milliseconds = 5'000U;
    session.UpdateCampaignProgress(after_slot1);
    Check(session.IsSceneUnlocked(2U) && session.SelectScene(2U) &&
              session.CanDeploySelectedScene() && session.summary().completed_missions == 2U &&
              session.summary().total_best_score == 10'000U,
          "completing slot 1 unlocks slot 2 and enables deployment");
}

void TestBriefingRoomRefreshFromStore()
{
    TempDir dir("briefing-room-store");
    auto opened = SaveDatabase::Open(MakeDbConfig(dir.path));
    Check(opened.has_value(), "open temp SaveDatabase for BriefingRoomSession");
    if (!opened)
        return;

    SaveDatabase &db = *opened;
    CampaignProgressStore store(db);
    const ProfileId profile_id = TestProfileId();
    const CharacterId character_id = TestCharacterId();

    BriefingRoomSession session;
    // Seed non-empty in-memory progress to verify failed RefreshFromStore preserves state.
    CampaignProgressState sentinel{
        .missions = {MissionProgressRecord{
            .mission_slot = 0U,
            .status = MissionProgressStatus::Completed,
            .best_score = 1'111U,
            .best_time_milliseconds = 10'000U,
            .checkpoint_mask = 0x1U,
        }},
        .updated_unix_milliseconds = 1'000U,
    };
    session.UpdateCampaignProgress(sentinel);

    // Missing parent profile/character returns typed NotFound and preserves existing state.
    const auto missing = session.RefreshFromStore(store, profile_id, character_id);
    Check(!missing && missing.error().code == CampaignProgressErrorCode::NotFound &&
              session.summary().total_best_score == 1'111U,
          "RefreshFromStore returns NotFound for missing parent without clobbering state");

    // Seed parent profile + character with no progress record yet -> empty CampaignProgressState.
    SeedProfileAndCharacter(db, profile_id, character_id);
    const auto empty_refresh = session.RefreshFromStore(store, profile_id, character_id);
    Check(empty_refresh.has_value() && session.summary().total_missions_recorded == 0U &&
              session.summary().completed_missions == 0U && session.IsSceneUnlocked(0U) &&
              !session.IsSceneUnlocked(1U),
          "RefreshFromStore with absent snapshot resets to empty CampaignProgressState");

    // Persist slot 0 completion and refresh -> slot 1 unlocks and summary updates.
    CampaignProgress persisted{
        .missions = {MissionProgressRecord{
            .mission_slot = 0U,
            .status = MissionProgressStatus::Completed,
            .best_score = 6'500U,
            .best_time_milliseconds = 64'000U,
            .checkpoint_mask = 0x0fU,
        }},
        .updated_unix_milliseconds = 6'000U,
    };
    const auto saved = store.Save(profile_id, character_id, persisted);
    Check(saved.has_value(), "save campaign progress into temp SaveDatabase");
    if (!saved)
        return;

    const auto loaded_refresh = session.RefreshFromStore(store, profile_id, character_id);
    Check(loaded_refresh.has_value() && session.summary().completed_missions == 1U &&
              session.summary().total_objectives_completed == 4U &&
              session.summary().total_best_score == 6'500U && session.IsSceneUnlocked(0U) &&
              session.IsSceneUnlocked(1U) && !session.IsSceneUnlocked(2U) &&
              session.brief_line() == FormatCampaignBriefLine(saved->progress),
          "RefreshFromStore loads persisted snapshot and updates summary + scene unlocks");
}

void TestBriefingRoomSetScenesValidation()
{
    BriefingRoomSession session;
    Check(session.SelectScene(1U), "select index 1 before testing SetScenes");
    const std::vector<BriefingSceneEntry> baseline = session.scenes();

    Check(BriefingSceneErrorCodeName(BriefingSceneErrorCode::UnsafePackagePath) ==
              "unsafe-package-path",
          "BriefingSceneErrorCodeName returns stable diagnostic tokens");

    // 1. Empty roster rejected.
    {
        const auto res = session.SetScenes({});
        Check(!res && res.error().code == BriefingSceneErrorCode::EmptyRoster,
              "SetScenes rejects empty roster");
    }

    // 2. Too many scenes (> kMaxBriefingScenes == 32U) rejected.
    Check(kMaxBriefingScenes == 32U,
          "kMaxBriefingScenes is 32U to support full mounted level rosters");
    {
        std::vector<BriefingSceneEntry> too_many;
        for (std::size_t i = 0U; i <= kMaxBriefingScenes; ++i)
        {
            too_many.push_back(BriefingSceneEntry{
                .mission_slot = static_cast<std::uint16_t>(i),
                .scene_id = "scene_" + std::to_string(i),
                .display_label = "SCENE " + std::to_string(i),
                .relative_package_path = "samples/sdk6/scene_" + std::to_string(i) + ".ooscene",
            });
        }
        const auto res = session.SetScenes(std::move(too_many));
        Check(!res && res.error().code == BriefingSceneErrorCode::TooManyScenes,
              "SetScenes rejects > kMaxBriefingScenes entries");
    }

    // 3. Out-of-bounds and duplicate mission slots rejected.
    {
        const auto oob = session.SetScenes({BriefingSceneEntry{
            .mission_slot = static_cast<std::uint16_t>(kCampaignProgressMaxMissions),
            .scene_id = "oob_scene",
            .display_label = "OOB SCENE",
            .relative_package_path = "samples/sdk6/oob.ooscene",
        }});
        Check(!oob && oob.error().code == BriefingSceneErrorCode::InvalidMissionSlot,
              "SetScenes rejects mission_slot >= 64");

        const auto dup = session.SetScenes({
            BriefingSceneEntry{
                .mission_slot = 4U,
                .scene_id = "scene_a",
                .display_label = "SCENE A",
                .relative_package_path = "samples/sdk6/a.ooscene",
            },
            BriefingSceneEntry{
                .mission_slot = 4U,
                .scene_id = "scene_b",
                .display_label = "SCENE B",
                .relative_package_path = "samples/sdk6/b.ooscene",
            },
        });
        Check(!dup && dup.error().code == BriefingSceneErrorCode::DuplicateMissionSlot,
              "SetScenes rejects duplicate mission_slot");
    }

    // 4. Unsafe paths (traversal, absolute, drive letters, UNC, reserved stems) rejected without echo.
    constexpr std::array<std::string_view, 11U> unsafe_paths{
        "",
        "../canary_escape.ooscene",
        "samples/../canary_escape.ooscene",
        "samples\\..\\canary_escape.ooscene",
        "/abs/canary_scene.ooscene",
        "C:\\abs\\canary_scene.ooscene",
        "D:/abs/canary_scene.ooscene",
        "D:canary_drive_rel.ooscene",
        "\\\\server\\share\\canary_scene.ooscene",
        "samples/./canary_dot.ooscene",
        "samples/CON.ooscene",
    };
    for (const std::string_view bad_path : unsafe_paths)
    {
        const auto res = session.SetScenes({BriefingSceneEntry{
            .mission_slot = 0U,
            .scene_id = "safe_id",
            .display_label = "SAFE LABEL",
            .relative_package_path = std::string(bad_path),
        }});
        Check(!res && res.error().code == BriefingSceneErrorCode::UnsafePackagePath &&
                  res.error().message.find("canary_") == std::string::npos,
              "SetScenes rejects unsafe package path without leaking raw path");
    }

    // 5. Invalid prerequisites (self-prereq, out-of-range, overflow count, duplicate) rejected.
    {
        const auto self_pre = session.SetScenes({BriefingSceneEntry{
            .mission_slot = 2U,
            .scene_id = "self_scene",
            .display_label = "SELF SCENE",
            .relative_package_path = "samples/sdk6/self.ooscene",
            .prereq_slots = {2U, 0U, 0U, 0U},
            .prereq_count = 1U,
        }});
        Check(!self_pre && self_pre.error().code == BriefingSceneErrorCode::InvalidPrerequisite,
              "SetScenes rejects self-referential prerequisite");

        const auto over_count = session.SetScenes({BriefingSceneEntry{
            .mission_slot = 2U,
            .scene_id = "over_pre",
            .display_label = "OVER PRE",
            .relative_package_path = "samples/sdk6/over.ooscene",
            .prereq_slots = {0U, 1U, 3U, 4U},
            .prereq_count = 5U,
        }});
        Check(!over_count && over_count.error().code == BriefingSceneErrorCode::InvalidPrerequisite,
              "SetScenes rejects prereq_count > 4");
    }

    // All rejected calls left prior roster & selection untouched.
    Check(session.scenes() == baseline && session.selected_index() == 1U,
          "failed SetScenes calls preserve prior roster and selected index");

    // 6. Valid custom roster succeeds and resets selected_index to 0.
    const auto valid = session.SetScenes({
        BriefingSceneEntry{
            .mission_slot = 10U,
            .scene_id = "custom_alpha",
            .display_label = "CUSTOM ALPHA",
            .relative_package_path = "samples/sdk6/custom_alpha.ooscene",
        },
        BriefingSceneEntry{
            .mission_slot = 11U,
            .scene_id = "custom_beta",
            .display_label = "CUSTOM BETA",
            .relative_package_path = "samples/sdk6/custom_beta.ooscene",
            .prereq_slots = {10U, 0U, 0U, 0U},
            .prereq_count = 1U,
        },
    });
    Check(valid.has_value() && session.scenes().size() == 2U && session.selected_index() == 0U &&
              session.IsSceneUnlocked(0U) && !session.IsSceneUnlocked(1U),
          "valid SetScenes replaces roster and resets selection to index 0");
}

void TestBuildMountedLevelBriefingScenes()
{
    // 1. Empty input produces an empty roster.
    {
        const std::vector<std::string> empty_codes;
        const std::vector<BriefingSceneEntry> empty_scenes =
            BuildMountedLevelBriefingScenes(empty_codes);
        Check(empty_scenes.empty(), "BuildMountedLevelBriefingScenes returns empty for empty span");
    }

    // 2. Synthetic 18-level roster (LVL01..LVL18): unlocked, contiguous slots, full navigation.
    {
        std::vector<std::string> codes;
        codes.reserve(18U);
        for (std::size_t i = 1U; i <= 18U; ++i)
        {
            const std::string suffix = (i < 10U ? "0" : "") + std::to_string(i);
            codes.push_back("LVL" + suffix);
        }

        const std::vector<BriefingSceneEntry> scenes = BuildMountedLevelBriefingScenes(codes);
        Check(scenes.size() == 18U, "18-level synthetic roster builds 18 briefing scene entries");

        bool metadata_ok = (scenes.size() == 18U);
        for (std::size_t i = 0U; i < scenes.size(); ++i)
        {
            const std::size_t num = i + 1U;
            const std::string suffix = (num < 10U ? "0" : "") + std::to_string(num);
            const std::string expected_id = "lvl" + suffix;
            const std::string expected_label = "LEVEL LVL" + suffix;
            const std::string expected_path = "level/lvl" + suffix + ".oocook";
            if (scenes[i].mission_slot != static_cast<std::uint16_t>(i) ||
                scenes[i].scene_id != expected_id || scenes[i].display_label != expected_label ||
                scenes[i].relative_package_path != expected_path || scenes[i].prereq_count != 0U)
            {
                metadata_ok = false;
                break;
            }
        }
        Check(metadata_ok,
              "18-level synthetic roster populates contiguous slots, labels, paths, and 0 prereqs");

        BriefingRoomSession session;
        const auto set_res = session.SetScenes(scenes);
        Check(set_res.has_value() && session.scenes().size() == 18U &&
                  session.selected_index() == 0U,
              "BriefingRoomSession::SetScenes accepts 18-level synthetic roster");

        bool forward_ok = true;
        for (std::size_t i = 0U; i < 18U; ++i)
        {
            const std::size_t num = i + 1U;
            const std::string suffix = (num < 10U ? "0" : "") + std::to_string(num);
            const std::string expected_hud =
                "SCENE " + std::to_string(num) + "/18 LEVEL LVL" + suffix + " - READY";
            if (session.selected_index() != i || !session.IsSceneUnlocked(i) ||
                !session.CanDeploySelectedScene() || session.selected_scene() == nullptr ||
                session.selected_scene()->scene_id != ("lvl" + suffix) ||
                session.FormatSelectedSceneHudLine() != expected_hud)
            {
                forward_ok = false;
                break;
            }
            if (i + 1U < 18U)
                session.SelectNextScene();
        }
        Check(forward_ok,
              "forward traversal across all 18 entries reports unlocked, deployable, and valid HUD");

        session.SelectNextScene();
        Check(session.selected_index() == 17U, "SelectNextScene clamps at final 18th scene");

        bool backward_ok = true;
        for (std::size_t step = 0U; step < 18U; ++step)
        {
            const std::size_t expected_idx = 17U - step;
            if (session.selected_index() != expected_idx || !session.CanDeploySelectedScene())
            {
                backward_ok = false;
                break;
            }
            if (expected_idx > 0U)
                session.SelectPreviousScene();
        }
        Check(backward_ok && session.selected_index() == 0U,
              "backward traversal across all 18 entries returns cleanly to index 0");

        session.SelectPreviousScene();
        Check(session.selected_index() == 0U, "SelectPreviousScene clamps at index 0 on 18-level roster");
        Check(!session.brief_line().empty() &&
                  session.brief_line() == FormatCampaignBriefLine(CampaignProgressState{}),
              "18-level roster preserves valid campaign summary brief line");
    }

    // 3. Filtering invalid codes, path traversal, Windows reserved names, overlong labels, and duplicates.
    {
        const std::vector<std::string> mixed_codes{
            "",
            "alpha_01",
            "ALPHA_01",
            "Alpha_01",
            "../evil",
            "sector/sub",
            "bad code",
            "bad.ext",
            "CON",
            "nul",
            "COM1",
            "lpt9",
            std::string(60U, 'x'),
            "Zone-B2",
        };
        const std::vector<BriefingSceneEntry> filtered =
            BuildMountedLevelBriefingScenes(mixed_codes);
        Check(filtered.size() == 2U && filtered[0].mission_slot == 0U &&
                  filtered[0].scene_id == "alpha_01" &&
                  filtered[0].display_label == "LEVEL ALPHA_01" &&
                  filtered[0].relative_package_path == "level/alpha_01.oocook" &&
                  filtered[0].prereq_count == 0U && filtered[1].mission_slot == 1U &&
                  filtered[1].scene_id == "zone-b2" &&
                  filtered[1].display_label == "LEVEL ZONE-B2" &&
                  filtered[1].relative_package_path == "level/zone-b2.oocook" &&
                  filtered[1].prereq_count == 0U,
              "BuildMountedLevelBriefingScenes skips invalid, reserved, overlong, and duplicate codes");

        BriefingRoomSession session;
        const auto res = session.SetScenes(filtered);
        Check(res.has_value() && session.scenes().size() == 2U,
              "filtered BuildMountedLevelBriefingScenes output always passes SetScenes");
    }

    // 4. Deterministic cap at kMaxBriefingScenes (32) when 40 valid codes are provided.
    {
        std::vector<std::string> forty_codes;
        forty_codes.reserve(40U);
        for (std::size_t i = 1U; i <= 40U; ++i)
        {
            const std::string suffix = (i < 10U ? "0" : "") + std::to_string(i);
            forty_codes.push_back("SECTOR_" + suffix);
        }

        std::vector<BriefingSceneEntry> capped = BuildMountedLevelBriefingScenes(forty_codes);
        Check(capped.size() == kMaxBriefingScenes && capped.size() == 32U &&
                  capped.front().mission_slot == 0U && capped.front().scene_id == "sector_01" &&
                  capped.back().mission_slot == 31U && capped.back().scene_id == "sector_32",
              "BuildMountedLevelBriefingScenes deterministically caps 40 valid codes at 32");

        BriefingRoomSession session;
        const auto accepted = session.SetScenes(capped);
        Check(accepted.has_value() && session.scenes().size() == 32U &&
                  session.SelectScene(31U) && session.CanDeploySelectedScene() &&
                  session.FormatSelectedSceneHudLine() == "SCENE 32/32 LEVEL SECTOR_32 - READY",
              "SetScenes accepts 32 capped entries and formats 32nd scene HUD cleanly");

        capped.push_back(BriefingSceneEntry{
            .mission_slot = 32U,
            .scene_id = "sector_33",
            .display_label = "LEVEL SECTOR_33",
            .relative_package_path = "level/sector_33.oocook",
            .prereq_slots = {},
            .prereq_count = 0U,
        });
        const auto rejected = session.SetScenes(std::move(capped));
        Check(!rejected && rejected.error().code == BriefingSceneErrorCode::TooManyScenes,
              "SetScenes still rejects 33 scenes with TooManyScenes");
    }
}

// Synthetic glyphs exercise the raster without loading fonts or mounted media.
struct BrowserGlyphTrace final
{
    std::array<char, 4096U> characters{};
    std::size_t count = 0U;

    std::array<std::uint8_t, 7U> operator()(const char ch) noexcept
    {
        if (count < characters.size())
            characters[count] = ch;
        ++count;
        return ch == ' ' ? std::array<std::uint8_t, 7U>{}
                         : std::array<std::uint8_t, 7U>{31U, 17U, 17U, 17U, 17U, 17U, 31U};
    }

    std::string_view text() const noexcept
    {
        return {characters.data(), std::min(count, characters.size())};
    }
};

constexpr std::size_t kBrowserBytes = 640U * 448U * 4U;

bool BrowserPixelIs(const std::vector<std::byte>& image, const std::size_t x,
    const std::size_t y, const std::array<std::uint8_t, 4U> color)
{
    const auto offset = (y * 640U + x) * 4U;
    for (std::size_t channel = 0U; channel < color.size(); ++channel)
        if (image[offset + channel] != static_cast<std::byte>(color[channel]))
            return false;
    return true;
}

std::vector<BriefingSceneEntry> BrowserScenes(const std::size_t count)
{
    std::vector<BriefingSceneEntry> scenes;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto number = std::to_string(i + 1U);
        scenes.push_back(BriefingSceneEntry{
            .mission_slot = static_cast<std::uint16_t>(i),
            .scene_id = "synthetic_" + number,
            .display_label = "SYNTHETIC SLOT " + number + " END",
            .relative_package_path = "level/synthetic_" + number + ".oocook",
        });
    }
    return scenes;
}

void TestLevelBrowserRasterBounds()
{
    BriefingRoomSession session;
    BrowserGlyphTrace trace;
    const auto glyph = [&trace](const char ch) noexcept { return trace(ch); };
    constexpr std::size_t guard = 16U;
    std::vector<std::byte> guarded(kBrowserBytes + guard * 2U, std::byte{0xA5U});
    auto frame = std::span<std::byte>{guarded}.subspan(guard, kBrowserBytes);
    omega::app::RasterizeLevelBrowser(frame, session, "", false, glyph);
    Check(std::all_of(guarded.begin(), guarded.begin() + guard,
              [](const auto b) { return b == std::byte{0xA5U}; }) &&
              std::all_of(guarded.end() - guard, guarded.end(),
              [](const auto b) { return b == std::byte{0xA5U}; }),
        "browser raster preserves guards before and after the supplied frame");
    bool opaque = true;
    for (std::size_t i = 3U; i < frame.size(); i += 4U)
        opaque = opaque && frame[i] == std::byte{255U};
    Check(opaque, "browser writes a complete opaque 640 by 448 frame");
    Check(trace.text().find("CURRENT / LOADEDNONE") != std::string_view::npos,
        "browser displays NONE when no active level is loaded");
    const auto baseline = guarded;
    omega::app::RasterizeLevelBrowser(frame, session, "", false, glyph);
    Check(guarded == baseline, "browser rendering is deterministic");
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(frame.first(kBrowserBytes - 1U), session,
        "changed", true, glyph);
    omega::app::RasterizeLevelBrowser(std::span<std::byte>{}, session, "", true, glyph);
    Check(guarded == baseline && trace.count == 0U,
        "browser leaves short and empty buffers untouched without invoking glyphs");
    const auto empty = session.SetScenes({});
    Check(!empty.has_value(), "browser session rejects empty roster replacement");
    omega::app::RasterizeLevelBrowser(frame, session, "", false, glyph);
    Check(guarded == baseline, "rejected empty roster preserves the rendered session");
}

void TestLevelBrowserRasterSlotsAndStates()
{
    BriefingRoomSession session;
    Check(session.SetScenes(BrowserScenes(18U)).has_value(),
        "browser accepts eighteen synthetic scenes");
    Check(session.SelectScene(17U), "browser selects eighteenth scene");
    BrowserGlyphTrace trace;
    const auto glyph = [&trace](const char ch) noexcept { return trace(ch); };
    std::vector<std::byte> image(kBrowserBytes);
    omega::app::RasterizeLevelBrowser(image, session, "SYNTHETIC_1", false, glyph);
    Check(trace.count < trace.characters.size() &&
              trace.text().find("PAGE 1 / 1") != std::string_view::npos,
        "eighteen-scene roster fits one page within bounded glyph work");
    for (std::size_t i = 0U; i < 18U; ++i)
    {
        const auto number = std::to_string(i + 1U);
        const auto ordinal = (i + 1U < 10U ? "0" : "") + number;
        Check(trace.text().find(ordinal + "SYNTHETIC SLOT " + number + " END") !=
                  std::string_view::npos,
            "browser renders each numbered synthetic roster entry");
        const auto x = 24U + (i / 9U) * 308U;
        const auto y = 164U + (i % 9U) * 23U;
        Check(BrowserPixelIs(image, x, y, i == 17U
                  ? std::array<std::uint8_t, 4U>{126U, 219U, 235U, 255U}
                  : std::array<std::uint8_t, 4U>{44U, 68U, 87U, 255U}),
            "all eighteen cards have borders and only selected card is bright");
    }
    Check(BrowserPixelIs(image, 30U, 168U, {151U, 224U, 176U, 255U}) &&
              !BrowserPixelIs(image, 338U, 352U, {151U, 224U, 176U, 255U}) &&
              trace.text().find("CURRENT") != std::string_view::npos &&
              trace.text().find("READY TO LOAD SELECTED LEVEL") != std::string_view::npos,
        "case-insensitive active marker remains separate from selected target");
    const auto active = image;
    omega::app::RasterizeLevelBrowser(image, session, "synthetic_10", false, glyph);
    Check(!BrowserPixelIs(image, 30U, 168U, {151U, 224U, 176U, 255U}) &&
              BrowserPixelIs(image, 338U, 168U, {151U, 224U, 176U, 255U}) && image != active &&
              session.selected_index() == 17U,
        "changing active level moves its marker without changing selection");

    BriefingRoomSession locked;
    Check(locked.SelectScene(1U), "select locked synthetic project scene");
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(image, locked, "training_courtyard", false, glyph);
    Check(trace.text().find("LOCKED") != std::string_view::npos &&
              trace.text().find("SELECTED LEVEL LOCKED") != std::string_view::npos &&
              BrowserPixelIs(image, 24U, 382U, {255U, 204U, 123U, 255U}),
        "locked selected level displays locked badges and amber status");
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(image, locked, "training_courtyard", true, glyph);
    Check(trace.text().find("LOAD FAILED / SELECT AND RETRY") != std::string_view::npos &&
              trace.text().find("SELECTED LEVEL LOCKED") == std::string_view::npos &&
              !locked.CanDeploySelectedScene(),
        "load failure status takes precedence while preserving locked gating");
}

void TestLevelBrowserRasterPagination()
{
    for (const auto count : {19U, 32U})
    {
        BriefingRoomSession session;
        Check(session.SetScenes(BrowserScenes(count)).has_value(),
            "browser installs synthetic paginated roster");
        BrowserGlyphTrace trace;
        const auto glyph = [&trace](const char ch) noexcept { return trace(ch); };
        std::vector<std::byte> image(kBrowserBytes);
        Check(session.SelectScene(17U), "select last entry of first browser page");
        omega::app::RasterizeLevelBrowser(image, session, "synthetic_1", false, glyph);
        Check(trace.text().find("PAGE 1 / 2") != std::string_view::npos &&
                  trace.text().find("18SYNTHETIC SLOT 18 END") != std::string_view::npos &&
                  trace.text().find("19SYNTHETIC SLOT 19 END") == std::string_view::npos,
            "entry eighteen stays on page one and entry nineteen is hidden");
        session.SelectNextScene();
        trace.count = 0U;
        omega::app::RasterizeLevelBrowser(image, session, "synthetic_19", false, glyph);
        Check(session.selected_index() == 18U &&
                  trace.text().find("PAGE 2 / 2") != std::string_view::npos &&
                  trace.text().find("18SYNTHETIC SLOT 18 END") == std::string_view::npos &&
                  BrowserPixelIs(image, 24U, 164U, {126U, 219U, 235U, 255U}),
            "advancing from eighteen to nineteen selects the first card on page two");
        for (std::size_t i = 18U; i < count; ++i)
        {
            const auto number = std::to_string(i + 1U);
            Check(trace.text().find(number + "SYNTHETIC SLOT " + number + " END") !=
                      std::string_view::npos,
                "page two renders every remaining roster entry through capacity");
        }
        const auto unused = static_cast<std::size_t>(count) - 18U;
        Check(BrowserPixelIs(image, 24U + (unused / 9U) * 308U,
                  164U + (unused % 9U) * 23U, {9U, 16U, 25U, 255U}),
            "unused page-two card is cleared instead of retaining a prior page row");
        Check(session.SelectScene(count - 1U), "select final paginated entry");
        trace.count = 0U;
        omega::app::RasterizeLevelBrowser(image, session, "", false, glyph);
        const auto final_slot = static_cast<std::size_t>(count) - 19U;
        Check(BrowserPixelIs(image, 24U + (final_slot / 9U) * 308U,
                  164U + (final_slot % 9U) * 23U, {126U, 219U, 235U, 255U}) &&
                  trace.count < trace.characters.size(),
            "last entry up to slot thirty-two is selectable with bounded raster work");
        Check(session.SelectScene(18U), "return to first entry on page two");
        session.SelectPreviousScene();
        trace.count = 0U;
        omega::app::RasterizeLevelBrowser(image, session, "", false, glyph);
        Check(trace.text().find("PAGE 1 / 2") != std::string_view::npos,
            "backward navigation crosses from page two to page one");
    }
}

void TestLevelBrowserRowAtBounds()
{
    using omega::app::LevelBrowserRowAt;
    BriefingRoomSession session;
    Check(session.SetScenes(BrowserScenes(18U)).has_value(),
        "hit testing accepts the existing eighteen-scene fixture");
    Check(session.SelectScene(17U), "hit testing starts on the last page-one entry");
    static_assert(noexcept(LevelBrowserRowAt(session, 24.0, 164.0)));
    for (std::size_t slot = 0U; slot < 18U; ++slot)
    {
        const double x = slot < 9U ? 24.0 : 332.0;
        const double y = 164.0 + static_cast<double>(slot % 9U) * 23.0;
        Check(LevelBrowserRowAt(session, x, y) == slot &&
                  LevelBrowserRowAt(session, x + 142.0, y + 10.5) == slot &&
                  LevelBrowserRowAt(session, std::nextafter(x + 284.0, x),
                      std::nextafter(y + 21.0, y)) == slot,
            "every visible card includes its top-left corner, center and inner bottom-right");
        Check(!LevelBrowserRowAt(session, std::nextafter(x, 0.0), y) &&
                  !LevelBrowserRowAt(session, x + 284.0, y) &&
                  !LevelBrowserRowAt(session, x, y + 21.0) &&
                  !LevelBrowserRowAt(session, x, y + 22.0) &&
                  !LevelBrowserRowAt(session, x, std::nextafter(y + 23.0, y)),
            "card edges exclude horizontal margins and the full two-pixel row gutter");
    }
    for (const double x : {0.0, 23.0, 308.0, 320.0, 331.0, 616.0, 639.0, 640.0})
        Check(!LevelBrowserRowAt(session, x, 174.0),
            "column gutter and outside horizontal margins never select a card");
    for (const double y : {0.0, 84.0, 146.0, 163.0, 369.0, 382.0, 429.0, 448.0})
        Check(!LevelBrowserRowAt(session, 38.0, y),
            "headers, status, footer and vertical margins never select a card");
    Check(session.selected_index() == 17U,
        "hit testing returns candidates without mutating selection");

    BriefingRoomSession locked;
    Check(!locked.IsSceneUnlocked(1U) && LevelBrowserRowAt(locked, 24.0, 187.0) == 1U,
        "locked visible cards still return their roster index for selection");
}

void TestLevelBrowserRowAtPagination()
{
    using omega::app::LevelBrowserRowAt;
    for (const std::size_t count : {1U, 19U, 32U})
    {
        BriefingRoomSession session;
        Check(session.SetScenes(BrowserScenes(count)).has_value(),
            "hit testing installs a sparse or paginated roster fixture");
        if (count > 18U)
        {
            Check(session.SelectScene(17U) && LevelBrowserRowAt(session, 332.0, 348.0) == 17U,
                "eighteenth entry remains the bottom-right card of page one");
            Check(session.SelectScene(18U) && LevelBrowserRowAt(session, 24.0, 164.0) == 18U,
                "nineteenth entry changes the first card to page-two roster index eighteen");
        }
        const std::size_t begin = count > 18U ? 18U : 0U;
        for (std::size_t slot = 0U; slot < 18U; ++slot)
        {
            const double x = slot < 9U ? 38.0 : 346.0;
            const double y = 174.0 + static_cast<double>(slot % 9U) * 23.0;
            const auto hit = LevelBrowserRowAt(session, x, y);
            Check(begin + slot < count ? hit == begin + slot : !hit.has_value(),
                "partial pages return only existing roster entries and reject every empty slot");
        }
        Check(session.SelectScene(count - 1U), "select final entry in hit-test fixture");
        if (count == 32U)
            Check(LevelBrowserRowAt(session, 332.0, 256.0) == 31U &&
                      !LevelBrowserRowAt(session, 332.0, 279.0),
                "entry thirty-two is row five in column two with an empty row beneath it");
        if (count > 18U)
        {
            Check(session.SelectScene(17U) && LevelBrowserRowAt(session, 24.0, 164.0) == 0U,
                "returning to page one resets hit-test roster offsets");
        }
    }
}

void TestLevelBrowserRowAtInvalidCoordinates()
{
    using omega::app::LevelBrowserRowAt;
    BriefingRoomSession session;
    const double infinity = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double maximum = std::numeric_limits<double>::max();
    for (const double invalid : {-0.25, -1.0, -maximum, maximum, -infinity, infinity, nan})
        Check(!LevelBrowserRowAt(session, invalid, 174.0) &&
                  !LevelBrowserRowAt(session, 38.0, invalid),
            "negative, nonfinite and out-of-range finite coordinates reject on either axis");
    Check(!LevelBrowserRowAt(session, nan, nan),
        "two nonfinite coordinates cannot produce a card index");
}

void TestLevelBrowserViewHitBounds()
{
    using omega::app::LevelBrowserViewHit;
    static_assert(noexcept(LevelBrowserViewHit(0U, 190.0, 166.0)));
    BriefingRoomSession session;
    Check(session.SetScenes(BrowserScenes(32U)).has_value(),
        "view hit fixture spans two pages");
    for (std::size_t row = 0U; row < 32U; ++row)
    {
        Check(session.SelectScene(row), "select view hit page");
        const auto slot = row % 18U;
        const double x = 24.0 + static_cast<double>(slot / 9U) * 308.0;
        const double y = 164.0 + static_cast<double>(slot % 9U) * 23.0;
        Check(LevelBrowserViewHit(row, x + 166.0, y + 2.0) &&
                  LevelBrowserViewHit(row, x + 211.0, y + 18.0) &&
                  LevelBrowserViewHit(row, std::nextafter(x + 212.0, x),
                      std::nextafter(y + 19.0, y)) &&
                  LevelBrowserViewHit(row, x + 188.0, y + 10.0) &&
                  omega::app::LevelBrowserRowAt(session, x + 188.0, y + 10.0) == row,
            "view badge includes both corners and agrees with page-relative row hit");
        Check(!LevelBrowserViewHit(row, std::nextafter(x + 166.0, x), y + 10.0) &&
                  !LevelBrowserViewHit(row, x + 212.0, y + 10.0) &&
                  !LevelBrowserViewHit(row, x + 188.0, std::nextafter(y + 2.0, y)) &&
                  !LevelBrowserViewHit(row, x + 188.0, y + 19.0) &&
                  !LevelBrowserViewHit(row, x + 34.0, y + 10.0) &&
                  !LevelBrowserViewHit(row, x + 225.0, y + 10.0),
            "view hit excludes label, status badge and points outside the drawn pixels");
    }
    const double infinity = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (const double invalid : {-1.0, infinity, -infinity, nan,
             std::numeric_limits<double>::max()})
        Check(!LevelBrowserViewHit(0U, invalid, 174.0) &&
                  !LevelBrowserViewHit(0U, 200.0, invalid),
            "view hit rejects invalid coordinates on either axis");
    Check(!LevelBrowserViewHit(std::numeric_limits<std::size_t>::max(), nan, nan),
        "geometry remains bounded even for an unvalidated roster index");
}

void TestLevelBrowserBookmarkRaster()
{
    using omega::app::BrowserBookmark;
    BriefingRoomSession session;
    auto scenes = BrowserScenes(32U);
    scenes[0].display_label = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    scenes[1].display_label = scenes[0].display_label;
    Check(session.SetScenes(std::move(scenes)).has_value(), "install bookmark raster fixture");
    std::array<BrowserBookmark, 32U> bookmarks{};
    bookmarks[0] = BrowserBookmark::Saved;
    bookmarks[2] = BrowserBookmark::Unavailable;
    bookmarks[18] = BrowserBookmark::Saved;
    bookmarks[31] = BrowserBookmark::Saved;
    BrowserGlyphTrace trace;
    const auto glyph = [&trace](const char ch) noexcept { return trace(ch); };
    std::vector<std::byte> image(kBrowserBytes + 8U, std::byte{0xA5U});
    omega::app::RasterizeLevelBrowser(image, session, "synthetic_1", false, glyph,
        false, bookmarks);
    Check(trace.text().find("01ABCDEFGHIJKLMNOPQR...VIEWCURRENT") != std::string_view::npos &&
              trace.text().find("02ABCDEFGHIJKLMNOPQRSTUVWXYZ...READY") != std::string_view::npos,
        "only saved rows shorten long labels while retaining CURRENT and READY badges");
    Check(BrowserPixelIs(image, 190U, 166U, {26U, 54U, 43U, 255U}) &&
              !BrowserPixelIs(image, 190U, 189U, {26U, 54U, 43U, 255U}) &&
              !BrowserPixelIs(image, 190U, 212U, {26U, 54U, 43U, 255U}),
        "Saved draws a separate view badge; None and Unavailable do not");
    Check(trace.text().find("F7 OPEN VIEW") != std::string_view::npos &&
              trace.text().find("ENTER LOAD") != std::string_view::npos &&
              trace.text().find("[ ] SELECT") != std::string_view::npos &&
              trace.text().find("F1 BACK") != std::string_view::npos &&
              trace.text().find("F11 CLEAN") != std::string_view::npos,
        "keyboard view hint preserves normal browser actions");
    const auto keyboard = image;
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(image, session, "synthetic_1", false, glyph,
        true, bookmarks);
    Check(trace.text().find("WEST OPEN VIEW") != std::string_view::npos &&
              trace.text().find("F7 OPEN VIEW") == std::string_view::npos &&
              trace.text().find("LB/RB SELECT") != std::string_view::npos &&
              trace.text().find("SOUTH LOAD") != std::string_view::npos &&
              trace.text().find("EAST BACK") != std::string_view::npos &&
              trace.text().find("L3 CLEAN") != std::string_view::npos,
        "gamepad view hint preserves normal browser actions");
    Check(std::equal(keyboard.begin(), keyboard.begin() + 388U * 640U * 4U, image.begin()),
        "gamepad guidance leaves cards and status border unchanged");
    for (std::size_t y = 388U; y < 408U; ++y)
        Check(std::equal(keyboard.data() + y * 640U * 4U,
                  keyboard.data() + (y * 640U + 436U) * 4U, image.data() + y * 640U * 4U),
            "keyboard and controller hints stay clear of the status text");
    Check(std::all_of(image.begin() + kBrowserBytes, image.end(),
              [](const auto b) { return b == std::byte{0xA5U}; }),
        "bookmark rendering preserves trailing bytes");
    const auto full = image;
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(std::span<std::byte>{image}.first(kBrowserBytes - 1U),
        session, "synthetic_1", false, glyph, true, bookmarks, true);
    Check(image == full && trace.count == 0U, "bookmark rendering preserves short buffers");

    Check(session.SelectScene(18U), "select saved bookmark on second page");
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(image, session, "synthetic_19", false, glyph,
        false, bookmarks);
    Check(trace.text().find("PAGE 2 / 2") != std::string_view::npos &&
              trace.text().find("19SYNTHETIC SLOT 19 ENDVIEWCURRENT") != std::string_view::npos &&
              trace.text().find("32SYNTHETIC SLOT 32 ENDVIEWREADY") != std::string_view::npos &&
              BrowserPixelIs(image, 498U, 258U, {26U, 54U, 43U, 255U}),
        "second page uses absolute bookmark indices including final roster entry");
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(image, session, "", false, glyph,
        false, std::span<const BrowserBookmark>{bookmarks}.first(1U));
    Check(trace.text().find("VIEW") == std::string_view::npos,
        "short bookmark snapshots treat missing page-two indices as None");
}

void TestLevelBrowserBookmarkStatus()
{
    using omega::app::BrowserBookmark;
    BriefingRoomSession session;
    std::array<BrowserBookmark, 3U> bookmarks{};
    BrowserGlyphTrace trace;
    const auto glyph = [&trace](const char ch) noexcept { return trace(ch); };
    std::vector<std::byte> image(kBrowserBytes);
    omega::app::RasterizeLevelBrowser(image, session, "", false, glyph, false, {}, true);
    Check(trace.text().find("NO SAVED VIEW") != std::string_view::npos &&
              BrowserPixelIs(image, 24U, 382U, {255U, 204U, 123U, 255U}),
        "missing view attempt reports amber NO SAVED VIEW");
    bookmarks[0] = BrowserBookmark::Unavailable;
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(image, session, "", false, glyph, false, bookmarks, true);
    Check(trace.text().find("VIEW UNAVAILABLE") != std::string_view::npos &&
              trace.text().find("OPEN VIEW") == std::string_view::npos,
        "unreadable view attempt reports VIEW UNAVAILABLE without open hint");
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(image, session, "", false, glyph, false, bookmarks);
    Check(trace.text().find("READY TO LOAD SELECTED LEVEL") != std::string_view::npos,
        "unavailable bookmark does not interfere with ordinary load readiness");
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(image, session, "", true, glyph, false, bookmarks, true);
    Check(trace.text().find("LOAD FAILED / SELECT AND RETRY") != std::string_view::npos &&
              trace.text().find("VIEW UNAVAILABLE") == std::string_view::npos,
        "load failure retains precedence over view failure");
    Check(session.SelectScene(1U), "select locked bookmark row");
    bookmarks[1] = BrowserBookmark::Saved;
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(image, session, "", false, glyph, false, bookmarks, true);
    Check(trace.text().find("VIEWLOCKED") != std::string_view::npos &&
              trace.text().find("SELECTED LEVEL LOCKED") != std::string_view::npos &&
              trace.text().find("OPEN VIEW") == std::string_view::npos &&
              !session.CanDeploySelectedScene(),
        "saved view badge preserves locked badge and lock status");
    bookmarks[1] = BrowserBookmark::Unavailable;
    trace.count = 0U;
    omega::app::RasterizeLevelBrowser(image, session, "", false, glyph, false, bookmarks, true);
    Check(trace.text().find("SELECTED LEVEL LOCKED") != std::string_view::npos &&
              trace.text().find("VIEW UNAVAILABLE") == std::string_view::npos,
        "locked status retains precedence over unavailable bookmark");
}

void TestPcControlsHitActionBounds()
{
    using omega::app::PcControlRegion;
    using omega::app::PcControlsHitAt;
    static_assert(noexcept(PcControlsHitAt(24.0, 104.0)));
    for (std::size_t action = 0U; action < 16U; ++action)
    {
        const double x = action < 8U ? 24.0 : 332.0;
        const double y = 104.0 + static_cast<double>(action % 8U) * 32.0;
        const auto matches = [action](const double px, const double py,
                                 const PcControlRegion region) {
            const auto hit = PcControlsHitAt(px, py);
            return hit.region == region && hit.action == action;
        };
        Check(matches(x, y, PcControlRegion::Row) &&
                  matches(std::nextafter(x + 284.0, x),
                      std::nextafter(y + 28.0, y), PcControlRegion::Row),
            "every controls row includes top-left and inner bottom-right with its action index");
        Check(matches(x + 171.0, y + 3.0, PcControlRegion::Binding) &&
                  matches(x + 224.0, y + 14.0, PcControlRegion::Binding) &&
                  matches(std::nextafter(x + 277.0, x),
                      std::nextafter(y + 25.0, y), PcControlRegion::Binding),
            "every binding keycap includes top-left, center and inner bottom-right");
        Check(matches(std::nextafter(x + 171.0, x), y + 14.0, PcControlRegion::Row) &&
                  matches(x + 277.0, y + 14.0, PcControlRegion::Row) &&
                  matches(x + 224.0, std::nextafter(y + 3.0, y), PcControlRegion::Row) &&
                  matches(x + 224.0, y + 25.0, PcControlRegion::Row),
            "keycap edges distinguish binding capture from surrounding row selection");
        Check(PcControlsHitAt(std::nextafter(x, 0.0), y).region == PcControlRegion::None &&
                  PcControlsHitAt(x + 284.0, y).region == PcControlRegion::None &&
                  PcControlsHitAt(x, std::nextafter(y, 0.0)).region == PcControlRegion::None &&
                  PcControlsHitAt(x, y + 28.0).region == PcControlRegion::None &&
                  PcControlsHitAt(x, y + 30.0).region == PcControlRegion::None &&
                  PcControlsHitAt(x, std::nextafter(y + 32.0, y)).region == PcControlRegion::None,
            "row rectangles exclude outer edges and the complete four-pixel vertical gutter");
    }
    for (const double x : {0.0, 23.0, 308.0, 320.0, 331.0, 616.0, 639.0, 640.0})
        Check(PcControlsHitAt(x, 118.0).region == PcControlRegion::None,
            "controls column gutter and horizontal margins do not select an action");
    for (const double y : {0.0, 72.0, 103.0, 356.0, 370.0, 400.0, 447.0, 448.0})
        Check(PcControlsHitAt(38.0, y).region == PcControlRegion::None,
            "controls headers, status, footer and vertical margins have no action hit");
}

void TestPcControlsHitButtons()
{
    using omega::app::PcControlRegion;
    using omega::app::PcControlsHitAt;
    struct Button final
    {
        double x;
        double y;
        double width;
        double height;
        PcControlRegion region;
    };
    constexpr std::array<Button, 4U> buttons{{
        {216.0, 36.0, 195.0, 25.0, PcControlRegion::Slot},
        {430.0, 34.0, 186.0, 28.0, PcControlRegion::Close},
        {444.0, 374.0, 80.0, 24.0, PcControlRegion::Clear},
        {532.0, 374.0, 84.0, 24.0, PcControlRegion::Save},
    }};
    for (const auto &button : buttons)
    {
        Check(PcControlsHitAt(button.x, button.y).region == button.region &&
                  PcControlsHitAt(button.x + button.width / 2.0,
                      button.y + button.height / 2.0).region == button.region &&
                  PcControlsHitAt(std::nextafter(button.x + button.width, button.x),
                      std::nextafter(button.y + button.height, button.y)).region == button.region,
            "slot, close, clear and save buttons include top-left, center and inner bottom-right");
        Check(PcControlsHitAt(std::nextafter(button.x, 0.0), button.y).region == PcControlRegion::None &&
                  PcControlsHitAt(button.x + button.width, button.y).region == PcControlRegion::None &&
                  PcControlsHitAt(button.x, std::nextafter(button.y, 0.0)).region == PcControlRegion::None &&
                  PcControlsHitAt(button.x, button.y + button.height).region == PcControlRegion::None,
            "button rectangles use half-open bounds on both axes");
    }
    Check(PcControlsHitAt(420.0, 48.0).region == PcControlRegion::None &&
              PcControlsHitAt(528.0, 386.0).region == PcControlRegion::None,
        "gaps between top controls and bottom buttons do not activate adjacent controls");
}

void TestPcControlsHitInvalidCoordinates()
{
    using omega::app::PcControlRegion;
    using omega::app::PcControlsHitAt;
    const double infinity = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double maximum = std::numeric_limits<double>::max();
    for (const double invalid : {-0.25, -1.0, -maximum, maximum, -infinity, infinity, nan})
        Check(PcControlsHitAt(invalid, 118.0).region == PcControlRegion::None &&
                  PcControlsHitAt(38.0, invalid).region == PcControlRegion::None &&
                  PcControlsHitAt(invalid, 386.0).region == PcControlRegion::None &&
                  PcControlsHitAt(550.0, invalid).region == PcControlRegion::None,
            "negative, nonfinite and extreme finite coordinates reject on either axis");
    Check(PcControlsHitAt(nan, nan).region == PcControlRegion::None,
        "two NaN coordinates cannot select a controls region");
}

void TestPcControlsRaster()
{
    constexpr std::size_t bytes = 640U * 448U * 4U;
    const auto glyph = [](const char ch) noexcept {
        return ch == ' ' ? std::array<std::uint8_t, 7U>{}
                         : std::array<std::uint8_t, 7U>{31U, 17U, 17U, 17U, 17U, 17U, 31U};
    };
    const auto profile = DefaultInputBindingProfile();
    std::vector<std::byte> image(bytes + 8U, std::byte{0xA5U});
    omega::app::RasterizePcControls(image, profile, 0U, false, false, "READY", glyph);
    Check(std::all_of(image.begin() + bytes, image.end(),
              [](const auto b) { return b == std::byte{0xA5U}; }),
        "controls raster preserves trailing bytes");
    bool opaque = true;
    for (std::size_t i = 3U; i < bytes; i += 4U)
        opaque = opaque && image[i] == std::byte{255U};
    Check(opaque, "controls panel writes a full opaque 640 by 448 frame");
    auto second = image;
    omega::app::RasterizePcControls(second, profile, 0U, false, false, "READY", glyph);
    Check(second == image, "controls raster is deterministic for identical state");
    constexpr std::size_t grid_begin = 640U * 72U * 4U;
    constexpr std::size_t footer_begin = 640U * 400U * 4U;
    auto pad_browsing = image;
    omega::app::RasterizePcControls(pad_browsing, profile, 0U, false, false,
        "READY", glyph, false, true);
    Check(!std::equal(image.begin(), image.begin() + grid_begin, pad_browsing.begin()),
        "pad browsing changes the slot and close hints above the action grid");
    Check(std::equal(image.begin() + grid_begin, image.begin() + footer_begin,
              pad_browsing.begin() + grid_begin),
        "pad browsing guidance leaves the action grid and status unchanged");
    Check(!std::equal(image.begin() + footer_begin, image.begin() + bytes,
              pad_browsing.begin() + footer_begin),
        "pad-enabled browsing renders distinct footer guidance below row 399");
    auto pad_repeat = pad_browsing;
    omega::app::RasterizePcControls(pad_repeat, profile, 0U, false, false,
        "READY", glyph, false, true);
    Check(pad_repeat == pad_browsing, "pad browsing guidance is deterministic");
    auto pad_capturing = image;
    omega::app::RasterizePcControls(pad_capturing, profile, 0U, true, false,
        "READY", glyph, false, true);
    Check(!std::equal(pad_browsing.begin() + footer_begin, pad_browsing.begin() + bytes,
              pad_capturing.begin() + footer_begin),
        "capture mode retains distinct cancel guidance in the footer");
    Check(std::all_of(pad_browsing.begin() + bytes, pad_browsing.end(),
              [](const auto b) { return b == std::byte{0xA5U}; }) &&
              std::all_of(pad_capturing.begin() + bytes, pad_capturing.end(),
                  [](const auto b) { return b == std::byte{0xA5U}; }),
        "pad browsing and capture guidance preserve bytes beyond the 640 by 448 frame");
    omega::app::RasterizePcControls(second, profile, 999U, true, true, "READY", glyph);
    auto clamped = image;
    omega::app::RasterizePcControls(clamped, profile, 15U, true, true, "READY", glyph);
    Check(second == clamped && second != image,
        "controls capture state is distinct and selection clamps to the final action");
    auto short_buffer = std::span<std::byte>{image}.first(bytes - 1U);
    omega::app::RasterizePcControls(short_buffer, profile, 8U, true, true, "TEST", glyph);
    auto original = image;
    omega::app::RasterizePcControls(original, profile, 0U, false, false, "READY", glyph);
    Check(original == image, "short controls buffers are unchanged");
    const auto labels_ok = [](const NeutralKeyCode code) {
        return FormatBindingDisplayToken(NeutralControlBinding::Key(code)) != "INVALID";
    };
    Check(labels_ok(NeutralKeyCode::B) && labels_ok(NeutralKeyCode::C) &&
              labels_ok(NeutralKeyCode::G) && labels_ok(NeutralKeyCode::H) &&
              labels_ok(NeutralKeyCode::I) && labels_ok(NeutralKeyCode::J) &&
              labels_ok(NeutralKeyCode::K) && labels_ok(NeutralKeyCode::L) &&
              labels_ok(NeutralKeyCode::M) && labels_ok(NeutralKeyCode::N) &&
              labels_ok(NeutralKeyCode::O) && labels_ok(NeutralKeyCode::P) &&
              labels_ok(NeutralKeyCode::T) && labels_ok(NeutralKeyCode::U) &&
              labels_ok(NeutralKeyCode::X) && labels_ok(NeutralKeyCode::Y) &&
              labels_ok(NeutralKeyCode::Z) && labels_ok(NeutralKeyCode::Key3) &&
              labels_ok(NeutralKeyCode::Key4) && labels_ok(NeutralKeyCode::Key5) &&
              labels_ok(NeutralKeyCode::Key6) && labels_ok(NeutralKeyCode::Key7) &&
              labels_ok(NeutralKeyCode::Key8) && labels_ok(NeutralKeyCode::Key9),
        "all appended keyboard codes have display tokens");
}

void TestInteractiveControlsEditorCyclingAndReset()
{
    InteractiveControlsEditor editor;
    Check(editor.profile() == DefaultInputBindingProfile() &&
              editor.selected_action_index() == 0U &&
              editor.selected_action() == LogicalInputAction::MoveForward && !editor.dirty() &&
              editor.status_label() == "READY" && DetectConflicts(editor.profile()).empty(),
          "fresh InteractiveControlsEditor starts clean with default conflict-free bindings");

    // Display token formatting across all control devices + unbound + invalid.
    Check(FormatBindingDisplayToken(NeutralControlBinding::Key(NeutralKeyCode::W)) == "KEY W" &&
              FormatBindingDisplayToken(NeutralControlBinding::Key(NeutralKeyCode::LeftShift)) ==
                  "KEY LSHIFT" &&
              FormatBindingDisplayToken(NeutralControlBinding::Mouse(NeutralMouseButton::Left)) ==
                  "MOUSE L" &&
              FormatBindingDisplayToken(
                  NeutralControlBinding::Gamepad(NeutralGamepadButton::South)) == "GP SOUTH" &&
              FormatBindingDisplayToken(NeutralControlBinding::Unbound()) == "UNBOUND" &&
              InteractiveControlsEditor::FormatBindingDisplayToken(NeutralControlBinding{
                  .device = NeutralControlDevice::Keyboard, .code = 9999U}) == "INVALID",
          "FormatBindingDisplayToken formats keyboard, mouse, gamepad, unbound, and invalid tokens");

    // Navigation bounds.
    editor.SelectPreviousAction();
    Check(editor.selected_action_index() == 0U, "SelectPreviousAction clamps at index 0");
    for (std::size_t step = 0U; step < kLogicalInputActionCount + 3U; ++step)
        editor.SelectNextAction();
    Check(editor.selected_action_index() == kLogicalInputActionCount - 1U &&
              editor.selected_action() == LogicalInputAction::SelectSidearm,
          "SelectNextAction clamps at kLogicalInputActionCount - 1");
    editor.SelectPreviousAction();
    Check(editor.selected_action_index() == kLogicalInputActionCount - 2U &&
              editor.selected_action() == LogicalInputAction::SelectPrimary,
          "SelectPreviousAction decrements from final action cleanly");
    editor.SelectNextAction();
    Check(!editor.SelectAction(kLogicalInputActionCount) &&
              editor.selected_action_index() == kLogicalInputActionCount - 1U,
          "SelectAction rejects out-of-range index");

    // Cycling every single logical action through >1 full table rotation stays 100% conflict-free.
    bool all_steps_valid = true;
    for (std::size_t action_idx = 0U; action_idx < kLogicalInputActionCount; ++action_idx)
    {
        if (!editor.SelectAction(action_idx))
        {
            all_steps_valid = false;
            break;
        }
        for (std::size_t cycle = 0U; cycle < 29U; ++cycle)
        {
            const NeutralControlBinding before = editor.profile().actions[action_idx].primary;
            editor.CycleSelectedPrimaryBinding();
            const NeutralControlBinding after = editor.profile().actions[action_idx].primary;
            if (after == before || !editor.dirty() || editor.status_label() != "MODIFIED" ||
                !DetectConflicts(editor.profile()).empty() ||
                !ValidateInputBindingProfile(editor.profile()).has_value() ||
                editor.FormatSelectedActionLine().empty())
            {
                all_steps_valid = false;
                break;
            }
        }
        if (!all_steps_valid)
            break;
    }
    Check(all_steps_valid,
          "cycling every action through full NeutralKeyCode table always changes binding and stays conflict-free");

    // ResetToDefaults restores defaults and marks dirty.
    editor.ResetToDefaults();
    Check(editor.profile() == DefaultInputBindingProfile() && editor.dirty() &&
              editor.status_label() == "DEFAULTS" && DetectConflicts(editor.profile()).empty(),
          "ResetToDefaults restores default profile and sets DEFAULTS status + dirty");

    // LoadFromProfile validates conflict-free profiles and rejects conflicted ones.
    InputBindingProfile custom = DefaultInputBindingProfile();
    Check(RebindAction(custom, LogicalInputAction::MoveForward, BindingSlot::Primary,
                       NeutralControlBinding::Key(NeutralKeyCode::Q),
                       RebindConflictPolicy::RejectOnConflict)
              .has_value(),
          "prepare valid custom profile");
    const auto load_ok = editor.LoadFromProfile(custom);
    Check(load_ok.has_value() && editor.profile() == custom && !editor.dirty() &&
              editor.status_label() == "LOADED",
          "LoadFromProfile accepts valid profile and clears dirty flag");

    InputBindingProfile conflicted = custom;
    conflicted.actions[0].primary = conflicted.actions[1].primary;
    const auto load_bad = editor.LoadFromProfile(conflicted);
    Check(!load_bad && load_bad.error().code == InputBindingErrorCode::BindingConflict &&
              editor.profile() == custom && !editor.dirty(),
          "LoadFromProfile rejects conflicted profile without mutating editor state");
}

void TestInteractiveControlsEditorFilePersistenceAndSecurity()
{
    TempDir dir("controls-editor-io");
    const std::filesystem::path cfg_path = dir.path / "canary_controls.cfg";

    InteractiveControlsEditor editor;
    Check(editor.SelectAction(static_cast<std::size_t>(LogicalInputAction::PrimaryFire)),
          "select PrimaryFire for cycling before save");
    editor.CycleSelectedPrimaryBinding();
    editor.CycleSelectedPrimaryBinding();
    Check(editor.dirty() && editor.status_label() == "MODIFIED" &&
              DetectConflicts(editor.profile()).empty(),
          "editor marks dirty after cycling PrimaryFire");

    // Atomic SaveToFile clears dirty and updates status.
    const auto saved = editor.SaveToFile(cfg_path);
    Check(saved.has_value() && !editor.dirty() && editor.status_label() == "SAVED",
          "SaveToFile persists modified bindings and clears dirty flag");

    // Fresh editor LoadFromFile round-trips identically.
    InteractiveControlsEditor reloaded;
    const auto loaded = reloaded.LoadFromFile(cfg_path);
    Check(loaded.has_value() && reloaded.profile() == editor.profile() && !reloaded.dirty() &&
              reloaded.status_label() == "LOADED" && DetectConflicts(reloaded.profile()).empty(),
          "LoadFromFile round-trips persisted profile identically");

    // Reject '..' traversal on both SaveToFile and LoadFromFile without path leak or losing dirty.
    reloaded.CycleSelectedPrimaryBinding();
    Check(reloaded.dirty(), "dirty flag set before traversal test");
    const std::filesystem::path sub_dir = dir.path / "sub";
    std::error_code ec;
    std::filesystem::create_directory(sub_dir, ec);
    Check(!ec, "create temp subdir for traversal check");

    const std::filesystem::path dotdot_save = sub_dir / ".." / "canary_dotdot_save.cfg";
    const auto bad_save = reloaded.SaveToFile(dotdot_save);
    Check(!bad_save && bad_save.error().code == InputBindingErrorCode::UnsafePath &&
              bad_save.error().message.find("canary_") == std::string::npos && reloaded.dirty() &&
              !std::filesystem::exists(dir.path / "canary_dotdot_save.cfg", ec),
          "SaveToFile rejects '..' traversal without path leak or clearing dirty");

    const std::filesystem::path dotdot_load = sub_dir / ".." / "canary_controls.cfg";
    const InputBindingProfile before_bad_load = reloaded.profile();
    const auto bad_load = reloaded.LoadFromFile(dotdot_load);
    Check(!bad_load && bad_load.error().code == InputBindingErrorCode::UnsafePath &&
              bad_load.error().message.find("canary_") == std::string::npos &&
              reloaded.profile() == before_bad_load && reloaded.dirty(),
          "LoadFromFile rejects '..' traversal without path leak or clobbering profile");

    // Missing file fails cleanly with IoError and zero path echo.
    const auto missing = reloaded.LoadFromFile(dir.path / "canary_missing.cfg");
    Check(!missing && missing.error().code == InputBindingErrorCode::IoError &&
              missing.error().message.find("canary_") == std::string::npos,
          "LoadFromFile returns IoError for missing file without path leak");

    // Ancestor junction/symlink rejection on both SaveToFile and LoadFromFile.
    const std::filesystem::path real_target = dir.path / "real_target";
    const std::filesystem::path link_dir = dir.path / "link_ancestor";
    std::filesystem::create_directory(real_target, ec);
    const auto seeded = editor.SaveToFile(real_target / "canary_seeded.cfg");
    Check(seeded.has_value(), "seed valid controls file inside junction target");

    bool link_created = false;
#if defined(_WIN32)
    const std::string mklink_cmd = "cmd /c mklink /J \"" + link_dir.string() + "\" \"" +
                                   real_target.string() + "\" >nul 2>&1";
    link_created = (std::system(mklink_cmd.c_str()) == 0);
#else
    std::filesystem::create_directory_symlink(real_target, link_dir, ec);
    link_created = !ec;
#endif
    Check(link_created, "create directory junction/symlink for security test");
    if (link_created)
    {
        const auto link_load = reloaded.LoadFromFile(link_dir / "canary_seeded.cfg");
        Check(!link_load && link_load.error().code == InputBindingErrorCode::UnsafePath &&
                  link_load.error().message.find("canary_") == std::string::npos,
              "LoadFromFile rejects ancestor junction/symlink without path leak");

        const auto link_save = reloaded.SaveToFile(link_dir / "canary_via_link.cfg");
        Check(!link_save && link_save.error().code == InputBindingErrorCode::UnsafePath &&
                  link_save.error().message.find("canary_") == std::string::npos &&
                  !std::filesystem::exists(real_target / "canary_via_link.cfg", ec),
              "SaveToFile rejects ancestor junction/symlink without path leak or file creation");

#if defined(_WIN32)
        const std::string rm_cmd = "cmd /c rmdir \"" + link_dir.string() + "\" >nul 2>&1";
        (void)std::system(rm_cmd.c_str());
#else
        std::filesystem::remove(link_dir, ec);
#endif
    }
}

void TestExpandedKeyDisplayTokensAndSlotRebinding()
{
    // 1. All 84 NeutralKeyCode display tokens are non-INVALID, unique, concise, and uppercase ASCII.
    std::vector<std::string_view> labels;
    labels.reserve(84U);
    bool all_labels_valid = true;
    for (std::uint16_t code = 1U; code <= 84U; ++code)
    {
        const std::string_view token = FormatBindingDisplayToken(
            NeutralControlBinding::Key(static_cast<NeutralKeyCode>(code)));
        if (token.empty() || token == "INVALID" || token.size() > 12U)
            all_labels_valid = false;
        for (const char ch : token)
        {
            const bool allowed =
                (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == ' ';
            if (!allowed)
                all_labels_valid = false;
        }
        labels.push_back(token);
    }
    std::sort(labels.begin(), labels.end());
    const bool all_unique =
        labels.size() == 84U && std::adjacent_find(labels.begin(), labels.end()) == labels.end();
    Check(all_labels_valid && all_unique,
        "all 84 NeutralKeyCode values have unique concise uppercase ASCII display tokens");
    Check(FormatBindingDisplayToken(NeutralControlBinding::Key(NeutralKeyCode::RightShift)) ==
                  "KEY RSHIFT" &&
              FormatBindingDisplayToken(NeutralControlBinding::Key(NeutralKeyCode::Delete)) ==
                  "KEY DEL" &&
              FormatBindingDisplayToken(NeutralControlBinding::Key(NeutralKeyCode::Grave)) ==
                  "KEY GRAVE" &&
              FormatBindingDisplayToken(NeutralControlBinding::Key(NeutralKeyCode::Kp0)) ==
                  "KEY KP0" &&
              FormatBindingDisplayToken(NeutralControlBinding::Key(NeutralKeyCode::KpDivide)) ==
                  "KEY KPDIV" &&
              FormatBindingDisplayToken(NeutralControlBinding{
                  .device = NeutralControlDevice::Keyboard, .code = 85U}) == "INVALID",
        "spot-checked expanded PC key display tokens and out-of-range fallback match contract");

    // 2. Slot selection, direct RebindSelected, ClearSelected, and FormatConflictMessage.
    InteractiveControlsEditor editor;
    Check(editor.selected_slot() == BindingSlot::Primary,
        "InteractiveControlsEditor starts with Primary slot selected");
    Check(!editor.SelectSlot(static_cast<BindingSlot>(99U)) &&
              editor.selected_slot() == BindingSlot::Primary,
        "SelectSlot rejects invalid BindingSlot value without mutating selection");
    Check(editor.SelectSlot(BindingSlot::Secondary) &&
              editor.selected_slot() == BindingSlot::Secondary,
        "SelectSlot switches cleanly to Secondary slot");

    // Bind an expanded PC key to MoveForward Secondary.
    Check(editor.SelectAction(static_cast<std::size_t>(LogicalInputAction::MoveForward)),
        "select MoveForward action");
    const auto bound_sec =
        editor.RebindSelected(NeutralControlBinding::Key(NeutralKeyCode::Kp8));
    Check(bound_sec.has_value() &&
              editor.profile().actions[0U].secondary ==
                  NeutralControlBinding::Key(NeutralKeyCode::Kp8) &&
              editor.dirty() && editor.status_label() == "MODIFIED" &&
              DetectConflicts(editor.profile()).empty(),
        "RebindSelected assigns expanded key to secondary slot and marks dirty");

    // FormatConflictMessage formats both primary and secondary conflicts and fallback.
    Check(FormatConflictMessage(
              editor.profile(), NeutralControlBinding::Key(NeutralKeyCode::S)) ==
              "IN USE BY MOVE BACK",
        "FormatConflictMessage identifies primary action conflict");
    Check(InteractiveControlsEditor::FormatConflictMessage(
              editor.profile(), NeutralControlBinding::Key(NeutralKeyCode::Kp8)) ==
              "IN USE BY SECONDARY MOVE FORWARD",
        "InteractiveControlsEditor::FormatConflictMessage identifies secondary action conflict");
    Check(FormatConflictMessage(
              editor.profile(), NeutralControlBinding::Key(NeutralKeyCode::Home)) ==
                  "BINDING UNAVAILABLE" &&
              FormatConflictMessage(editor.profile(), NeutralControlBinding::Unbound()) ==
                  "BINDING UNAVAILABLE" &&
              FormatConflictMessage(editor.profile(),
                  NeutralControlBinding{.device = NeutralControlDevice::Keyboard, .code = 999U}) ==
                  "BINDING UNAVAILABLE",
        "FormatConflictMessage returns BINDING UNAVAILABLE for unassigned, unbound, or invalid");

    // RejectOnConflict preserves profile & dirty flag and publishes conflict status message.
    Check(editor.LoadFromProfile(editor.profile()).has_value() && !editor.dirty(),
        "reload valid profile to clear dirty before conflict check");
    const InputBindingProfile before_conflict = editor.profile();
    Check(editor.SelectAction(static_cast<std::size_t>(LogicalInputAction::Jump)) &&
              editor.SelectSlot(BindingSlot::Primary),
        "select Jump Primary for conflict test");
    const auto conflict_primary = editor.RebindSelected(
        NeutralControlBinding::Key(NeutralKeyCode::S), RebindConflictPolicy::RejectOnConflict);
    Check(!conflict_primary &&
              conflict_primary.error().code == InputBindingErrorCode::BindingConflict &&
              editor.profile() == before_conflict && !editor.dirty() &&
              editor.status_label() == "IN USE BY MOVE BACK",
        "RebindSelected RejectOnConflict leaves profile clean and sets primary conflict message");

    const auto conflict_secondary = editor.RebindSelected(
        NeutralControlBinding::Key(NeutralKeyCode::Kp8), RebindConflictPolicy::RejectOnConflict);
    Check(!conflict_secondary &&
              conflict_secondary.error().code == InputBindingErrorCode::BindingConflict &&
              editor.profile() == before_conflict && !editor.dirty() &&
              editor.status_label() == "IN USE BY SECONDARY MOVE FORWARD",
        "RebindSelected RejectOnConflict sets secondary conflict message");

    // Invalid binding fails closed with BINDING UNAVAILABLE.
    const auto invalid_bind = editor.RebindSelected(
        NeutralControlBinding{.device = NeutralControlDevice::Keyboard, .code = 999U});
    Check(!invalid_bind && invalid_bind.error().code == InputBindingErrorCode::InvalidControl &&
              editor.profile() == before_conflict && !editor.dirty() &&
              editor.status_label() == "BINDING UNAVAILABLE",
        "RebindSelected rejects invalid control with BINDING UNAVAILABLE");

    // SwapWithConflictingSlot and ClearConflictingSlot resolve conflicts cleanly.
    const auto swapped = editor.RebindSelected(
        NeutralControlBinding::Key(NeutralKeyCode::Kp8),
        RebindConflictPolicy::SwapWithConflictingSlot);
    Check(swapped.has_value() &&
              editor.profile().actions[static_cast<std::size_t>(LogicalInputAction::Jump)].primary ==
                  NeutralControlBinding::Key(NeutralKeyCode::Kp8) &&
              editor.profile().actions[0U].secondary ==
                  NeutralControlBinding::Key(NeutralKeyCode::Space) &&
              editor.dirty() && editor.status_label() == "MODIFIED" &&
              DetectConflicts(editor.profile()).empty(),
        "RebindSelected SwapWithConflictingSlot swaps cleanly and stays conflict-free");

    const auto cleared_conflict = editor.RebindSelected(
        NeutralControlBinding::Key(NeutralKeyCode::Space),
        RebindConflictPolicy::ClearConflictingSlot);
    Check(cleared_conflict.has_value() &&
              editor.profile().actions[static_cast<std::size_t>(LogicalInputAction::Jump)].primary ==
                  NeutralControlBinding::Key(NeutralKeyCode::Space) &&
              !editor.profile().actions[0U].secondary.IsBound() &&
              DetectConflicts(editor.profile()).empty(),
        "RebindSelected ClearConflictingSlot clears conflicting slot cleanly");

    // ClearSelected clears Primary and Secondary slots with distinct status labels.
    const auto clear_primary = editor.ClearSelected();
    Check(clear_primary.has_value() &&
              !editor.profile().actions[static_cast<std::size_t>(LogicalInputAction::Jump)]
                   .primary.IsBound() &&
              editor.status_label() == "PRIMARY CLEARED" && editor.dirty(),
        "ClearSelected unbinds Primary slot and sets PRIMARY CLEARED");

    Check(editor.SelectSlot(BindingSlot::Secondary), "switch to Secondary for ClearSelected");
    Check(editor.RebindSelected(NeutralControlBinding::Key(NeutralKeyCode::RightAlt)).has_value(),
        "bind RightAlt to Jump Secondary");
    const auto clear_secondary = editor.ClearSelected();
    Check(clear_secondary.has_value() &&
              !editor.profile().actions[static_cast<std::size_t>(LogicalInputAction::Jump)]
                   .secondary.IsBound() &&
              editor.status_label() == "SECONDARY CLEARED" && editor.dirty() &&
              DetectConflicts(editor.profile()).empty(),
        "ClearSelected unbinds Secondary slot and sets SECONDARY CLEARED");
}

void TestApplyMountedBriefingMetadataAndBriefingLines()
{
    const auto is_clean_upper_ascii_line =
        [](const std::string_view line, const std::size_t max_cols) noexcept {
            if (line.empty() || line.size() > max_cols)
                return false;
            if (line.front() == ' ' || line.back() == ' ')
                return false;
            for (const char ch : line)
            {
                const auto byte = static_cast<unsigned char>(ch);
                if (byte < 0x20U || byte >= 0x7FU)
                    return false;
                if (ch >= 'a' && ch <= 'z')
                    return false;
            }
            return true;
        };

    // 1. Default project scenes and freshly built mounted scenes leave optional metadata empty.
    {
        const std::vector<BriefingSceneEntry> defaults = DefaultProjectBriefingScenes();
        bool defaults_empty_meta = !defaults.empty();
        for (const BriefingSceneEntry &entry : defaults)
        {
            if (!entry.location_line.empty() || !entry.sublocation_line.empty() ||
                !entry.briefing_text.empty())
            {
                defaults_empty_meta = false;
                break;
            }
        }
        Check(defaults_empty_meta,
            "DefaultProjectBriefingScenes leaves optional metadata fields empty");

        BriefingRoomSession default_session;
        Check(default_session.FormatSelectedSceneBriefingLines().empty(),
            "FormatSelectedSceneBriefingLines returns empty vector when briefing_text is empty");
    }

    // 2. ApplyMountedBriefingMetadata case-insensitively patches scenes, preserves punctuation,
    //    rejects control/non-ASCII bytes, preserves LEVEL CODE fallbacks, and bounds lengths.
    const std::vector<std::string> level_codes{"LVL01", "LVL02", "LVL03", "LVL04"};
    std::vector<BriefingSceneEntry> scenes = BuildMountedLevelBriefingScenes(level_codes);
    Check(scenes.size() == 4U, "build 4 synthetic mounted level scenes for metadata patching");

    const std::vector<BriefingSceneEntry> unpatched_snapshot = scenes;
    ApplyMountedBriefingMetadata(scenes, {});
    Check(scenes == unpatched_snapshot,
        "ApplyMountedBriefingMetadata with empty patch span leaves scenes unchanged");

    const std::vector<MountedBriefingMetadataPatch> patches{
        MountedBriefingMetadataPatch{
            .scene_id = "LVL01",
            .display_label = "  Sector Alpha: North, Pier-7's Gate.  ",
            .location_line = "  Northern District, Sector 4:\r\n",
            .sublocation_line = "  Perimeter-Gate, Pier 7's Dock  ",
            .briefing_text =
                "  Infiltrate Pier-7's north gate, disable the relay.\r\n\r\n"
                "Extract at Sector-4's harbor beacon.\r"
                "Hold position.\tCheck\x07 comms.  \r\n",
        },
        MountedBriefingMetadataPatch{
            .scene_id = "Lvl02",
            .display_label = "Bad\x01" "Control\nLabel",
            .location_line = "North\x07" "District",
            .sublocation_line = "Pier\x1B" "[31mGate",
            .briefing_text = "   \x01\x02\r\n\t\x7F  ",
        },
        MountedBriefingMetadataPatch{
            .scene_id = "lvl03",
            .display_label = "   \t\r\n  ",
            .location_line = "Sector\x80" "NonAscii",
            .sublocation_line = "Valid Sub-Zone: East",
            .briefing_text = "",
        },
        MountedBriefingMetadataPatch{
            .scene_id = "LVL04",
            .display_label = std::string(110U, 'A'),
            .location_line = std::string(78U, 'B') + "   EXTRA",
            .sublocation_line = std::string(95U, 'C'),
            .briefing_text = std::string(3000U, 'D'),
        },
        MountedBriefingMetadataPatch{
            .scene_id = "UNKNOWN_99",
            .display_label = "Should Not Match",
            .location_line = "Ignored",
            .sublocation_line = "Ignored",
            .briefing_text = "Ignored",
        },
        MountedBriefingMetadataPatch{
            .scene_id = "",
            .display_label = "Empty Scene Id Ignored",
        },
        MountedBriefingMetadataPatch{
            .scene_id = "lvl01",
            .display_label = std::string(85U, 'Z') + "\x07",
        },
    };
    ApplyMountedBriefingMetadata(scenes, patches);

    const std::string expected_briefing =
        "Infiltrate Pier-7's north gate, disable the relay.\n\n"
        "Extract at Sector-4's harbor beacon.\n"
        "Hold position. Check comms.";
    Check(scenes[0].display_label == "Sector Alpha: North, Pier-7's Gate." &&
              scenes[0].location_line == "Northern District, Sector 4:" &&
              scenes[0].sublocation_line == "Perimeter-Gate, Pier 7's Dock" &&
              scenes[0].briefing_text == expected_briefing,
        "ApplyMountedBriefingMetadata patches case-insensitively, trims whitespace, collapses CR/LF, and preserves punctuation");

    Check(scenes[1].display_label == "LEVEL LVL02" && scenes[1].location_line.empty() &&
              scenes[1].sublocation_line.empty() && scenes[1].briefing_text.empty(),
        "ApplyMountedBriefingMetadata rejects control chars and preserves LEVEL CODE fallback");

    Check(scenes[2].display_label == "LEVEL LVL03" && scenes[2].location_line.empty() &&
              scenes[2].sublocation_line == "Valid Sub-Zone: East" &&
              scenes[2].briefing_text.empty(),
        "ApplyMountedBriefingMetadata skips whitespace-only labels and non-ASCII lines while applying valid fields");

    Check(kMaxBriefingDisplayLabelBytes == 80U && kMaxBriefingMetadataLineBytes == 80U &&
              kMaxBriefingTextBytes == 2048U &&
              scenes[3].display_label == std::string(80U, 'A') &&
              scenes[3].location_line == std::string(78U, 'B') &&
              scenes[3].sublocation_line == std::string(80U, 'C') &&
              scenes[3].briefing_text == std::string(2048U, 'D'),
        "ApplyMountedBriefingMetadata bounds labels/locations to 80 bytes and briefing_text to 2048 bytes");

    // 3. Patched roster passes BriefingRoomSession::SetScenes; invalid labels fail closed.
    BriefingRoomSession session;
    const auto set_ok = session.SetScenes(scenes);
    Check(set_ok.has_value() && session.scenes() == scenes && session.selected_index() == 0U &&
              session.FormatSelectedSceneHudLine() ==
                  "SCENE 1/4 SECTOR ALPHA: NORTH, PIER-7'S GATE. - READY",
        "BriefingRoomSession::SetScenes accepts patched punctuation and 80-char display labels");

    const std::array<std::string, 9U> invalid_labels{
        "",
        "    ",
        std::string(81U, 'A'),
        "Bad\nLabel",
        "Bad\rLabel",
        "Bad\tLabel",
        "Bad\x01" "Label",
        "Bad\x7F" "Label",
        "Bad\x80" "Label",
    };
    for (const std::string &bad_label : invalid_labels)
    {
        const auto bad_res = session.SetScenes({BriefingSceneEntry{
            .mission_slot = 0U,
            .scene_id = "bad_label_scene",
            .display_label = bad_label,
            .relative_package_path = "level/bad_label_scene.oocook",
        }});
        Check(!bad_res && bad_res.error().code == BriefingSceneErrorCode::InvalidDisplayLabel,
            "SetScenes rejects empty, overlong (>80), control-char, and non-ASCII display labels");
    }
    Check(session.scenes() == scenes,
        "failed SetScenes display_label checks preserve the valid patched roster");

    // 4. FormatSelectedSceneBriefingLines wraps cleanly within max_columns and max_lines.
    const std::vector<std::string> default_lines = session.FormatSelectedSceneBriefingLines();
    Check(default_lines.size() == 3U &&
              default_lines[0] == "INFILTRATE PIER-7'S NORTH GATE, DISABLE THE RELAY." &&
              default_lines[1] == "EXTRACT AT SECTOR-4'S HARBOR BEACON." &&
              default_lines[2] == "HOLD POSITION. CHECK COMMS.",
        "FormatSelectedSceneBriefingLines uppercases ASCII, preserves punctuation, and honors explicit newlines");
    bool default_lines_valid = !default_lines.empty() && default_lines.size() <= 8U;
    for (const std::string &line : default_lines)
        default_lines_valid = default_lines_valid && is_clean_upper_ascii_line(line, 56U);
    Check(default_lines_valid,
        "default FormatSelectedSceneBriefingLines output obeys 56-column, 8-line, uppercase ASCII invariants");

    const std::vector<std::string> wrapped_24 = session.FormatSelectedSceneBriefingLines(24U, 8U);
    Check(wrapped_24.size() == 7U && wrapped_24[0] == "INFILTRATE PIER-7'S" &&
              wrapped_24[1] == "NORTH GATE, DISABLE THE" && wrapped_24[2] == "RELAY." &&
              wrapped_24[3] == "EXTRACT AT SECTOR-4'S" && wrapped_24[4] == "HARBOR BEACON." &&
              wrapped_24[5] == "HOLD POSITION. CHECK" && wrapped_24[6] == "COMMS.",
        "FormatSelectedSceneBriefingLines word-wraps cleanly within narrow 24-column bounds");

    const std::vector<std::string> capped_2 = session.FormatSelectedSceneBriefingLines(24U, 2U);
    Check(capped_2.size() == 2U && capped_2[0] == "INFILTRATE PIER-7'S" &&
              capped_2[1] == "NORTH GATE, DISABLE..." &&
              is_clean_upper_ascii_line(capped_2[0], 24U) &&
              is_clean_upper_ascii_line(capped_2[1], 24U),
        "FormatSelectedSceneBriefingLines caps at max_lines and appends bounded ellipsis on overflow");

    Check(session.FormatSelectedSceneBriefingLines(0U, 8U).empty() &&
              session.FormatSelectedSceneBriefingLines(56U, 0U).empty(),
        "FormatSelectedSceneBriefingLines returns empty for zero max_columns or max_lines");

    Check(session.SelectScene(1U) && session.FormatSelectedSceneBriefingLines().empty(),
        "FormatSelectedSceneBriefingLines returns empty for selected scene without briefing_text");

    Check(session.SelectScene(3U), "select scene 3 for unbroken long-word wrapping");
    const std::vector<std::string> long_word_lines =
        session.FormatSelectedSceneBriefingLines(20U, 3U);
    Check(long_word_lines.size() == 3U && long_word_lines[0] == std::string(20U, 'D') &&
              long_word_lines[1] == std::string(20U, 'D') &&
              long_word_lines[2] == std::string(17U, 'D') + "...",
        "FormatSelectedSceneBriefingLines hard-wraps single words exceeding max_columns");

    const std::vector<std::string> tiny_col_lines =
        session.FormatSelectedSceneBriefingLines(2U, 2U);
    Check(tiny_col_lines.size() == 2U && tiny_col_lines[0] == "DD" && tiny_col_lines[1] == "DD",
        "FormatSelectedSceneBriefingLines never exceeds tiny max_columns (< 3) on truncation");

    // 5. Exact-fit non-truncated wrapping and defensive control-char filtering on direct scenes.
    BriefingRoomSession direct_session;
    const auto direct_ok = direct_session.SetScenes({
        BriefingSceneEntry{
            .mission_slot = 0U,
            .scene_id = "exact_fit",
            .display_label = "EXACT FIT",
            .relative_package_path = "level/exact_fit.oocook",
            .briefing_text = "Alpha beta\nGamma delta  \r\n",
        },
        BriefingSceneEntry{
            .mission_slot = 1U,
            .scene_id = "direct_ctrl",
            .display_label = "DIRECT CTRL",
            .relative_package_path = "level/direct_ctrl.oocook",
            .briefing_text = "\x01  hello\x07 world\t!\r\n",
        },
    });
    Check(direct_ok.has_value(), "direct SetScenes accepts optional briefing_text entries");
    const std::vector<std::string> exact_lines =
        direct_session.FormatSelectedSceneBriefingLines(12U, 2U);
    Check(exact_lines.size() == 2U && exact_lines[0] == "ALPHA BETA" &&
              exact_lines[1] == "GAMMA DELTA",
        "FormatSelectedSceneBriefingLines does not add ellipsis when text fits max_lines exactly");

    Check(direct_session.SelectScene(1U), "select direct control-char scene");
    const std::vector<std::string> cleaned_lines =
        direct_session.FormatSelectedSceneBriefingLines(32U, 4U);
    Check(cleaned_lines.size() == 1U && cleaned_lines[0] == "HELLO WORLD !",
        "FormatSelectedSceneBriefingLines defensively strips control bytes from unpatched briefing_text");
}
} // namespace

int main()
{
    TestBriefingRoomDefaultsGatingAndNavigation();
    TestBriefingRoomRefreshFromStore();
    TestBriefingRoomSetScenesValidation();
    TestBuildMountedLevelBriefingScenes();
    TestApplyMountedBriefingMetadataAndBriefingLines();
    TestLevelBrowserRasterBounds();
    TestLevelBrowserRasterSlotsAndStates();
    TestLevelBrowserRasterPagination();
    TestLevelBrowserRowAtBounds();
    TestLevelBrowserRowAtPagination();
    TestLevelBrowserRowAtInvalidCoordinates();
    TestLevelBrowserViewHitBounds();
    TestLevelBrowserBookmarkRaster();
    TestLevelBrowserBookmarkStatus();
    TestPcControlsHitActionBounds();
    TestPcControlsHitButtons();
    TestPcControlsHitInvalidCoordinates();
    TestPcControlsRaster();
    TestInteractiveControlsEditorCyclingAndReset();
    TestExpandedKeyDisplayTokensAndSlotRebinding();
    TestInteractiveControlsEditorFilePersistenceAndSecurity();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " briefing/controls panel test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_briefing_controls_panel_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
