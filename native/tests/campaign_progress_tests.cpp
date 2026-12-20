#include "omega/profiles/campaign_progress.h"

#include "omega/persistence/save_database.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {
using omega::persistence::SaveDatabase;
using omega::persistence::SaveDatabaseConfig;
using omega::persistence::SaveMutation;
using omega::persistence::SaveWriteCondition;
using omega::profiles::AgencyMedalBit;
using omega::profiles::AgencyMedalDisplayName;
using omega::profiles::AgencyMedalSummary;
using omega::profiles::AgencyRankLadderEntry;
using omega::profiles::CampaignAgencyRankInfo;
using omega::profiles::CampaignProgress;
using omega::profiles::CampaignProgressError;
using omega::profiles::CampaignProgressErrorCode;
using omega::profiles::CampaignProgressState;
using omega::profiles::CampaignProgressStore;
using omega::profiles::CampaignSummary;
using omega::profiles::CharacterCatalog;
using omega::profiles::CharacterId;
using omega::profiles::CharacterMetadata;
using omega::profiles::ComputeCampaignAgencyRank;
using omega::profiles::ComputeCampaignSummary;
using omega::profiles::EvaluateAgencyMedals;
using omega::profiles::FormatAgencyMedalsSummaryLine;
using omega::profiles::FormatAgencyRankLadderRow;
using omega::profiles::FormatCampaignBestTime;
using omega::profiles::FormatCampaignBriefLine;
using omega::profiles::FormatCampaignStatsLine;
using omega::profiles::GetAgencyRankLadderEntry;
using omega::profiles::kAgencyMedalCount;
using omega::profiles::kAgencyRankTierCount;
using omega::profiles::IsMissionSlotUnlocked;
using omega::profiles::IsMissionUnlocked;
using omega::profiles::kCampaignProgressKeyBytes;
using omega::profiles::kCampaignProgressMaxMissions;
using omega::profiles::kCampaignProgressRecommendedMaxKeyBytes;
using omega::profiles::kCampaignProgressSchemaVersion;
using omega::profiles::MakeCampaignProgressKey;
using omega::profiles::MissionProgressRecord;
using omega::profiles::MissionProgressStatus;
using omega::profiles::ProfileCatalog;
using omega::profiles::ProfileId;
using omega::profiles::ProfileMetadata;

int g_failures = 0;

void Check(const bool condition, const std::string_view message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++g_failures;
  }
}

struct TempDir {
  std::filesystem::path path;

  explicit TempDir(const std::string_view tag) {
    static std::atomic<std::uint64_t> counter{0U};
    const auto ticks = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::uint64_t id = counter.fetch_add(1U, std::memory_order_relaxed);
    path = std::filesystem::temp_directory_path() /
           ("openomega-" + std::string(tag) + "-" + std::to_string(ticks) +
            "-" + std::to_string(id));
    std::filesystem::create_directories(path);
  }

  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

SaveDatabaseConfig MakeConfig(const std::filesystem::path &dir) {
  SaveDatabaseConfig config;
  config.directory = dir;
  config.limits.max_key_bytes = kCampaignProgressRecommendedMaxKeyBytes;
  return config;
}

ProfileId TestProfileId() {
  return ProfileId::FromBytes({0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
                               0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f});
}

CharacterId TestCharacterId() {
  return CharacterId::FromBytes({0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
                                 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf});
}

void SeedProfileAndCharacter(SaveDatabase &db, const ProfileId profile_id,
                             const CharacterId character_id) {
  ProfileCatalog profiles(db);
  auto p = profiles.Create(
      profile_id, ProfileMetadata{.display_name = "TestProfile",
                                  .created_unix_milliseconds = 1000U,
                                  .modified_unix_milliseconds = 1000U});
  Check(p.has_value(), "seed parent profile succeeds");

  CharacterCatalog characters(db);
  auto c = characters.Create(
      profile_id, character_id,
      CharacterMetadata{.display_name = "TestOperative",
                        .created_unix_milliseconds = 2000U,
                        .modified_unix_milliseconds = 2000U});
  Check(c.has_value(), "seed parent character succeeds");
}

void TestRoundTripReopenAndRevisionChecks() {
  TempDir dir("campaign-progress-rt");
  const ProfileId profile_id = TestProfileId();
  const CharacterId character_id = TestCharacterId();

  const std::string key = MakeCampaignProgressKey(profile_id, character_id);
  Check(key.size() == kCampaignProgressKeyBytes,
        "campaign_progress key is exactly 103 bytes");

  std::uint64_t saved_revision = 0U;
  {
    auto opened = SaveDatabase::Open(MakeConfig(dir.path));
    Check(opened.has_value(), "open temp database");
    if (!opened)
      return;
    SaveDatabase &db = *opened;
    CampaignProgressStore store(db);

    // Missing parent fails closed with NotFound.
    const auto missing_parent = store.Load(profile_id, character_id);
    Check(!missing_parent &&
              missing_parent.error().code == CampaignProgressErrorCode::NotFound,
          "Load before parent creation returns NotFound");

    SeedProfileAndCharacter(db, profile_id, character_id);

    // Absent progress returns empty optional.
    const auto empty_load = store.Load(profile_id, character_id);
    Check(empty_load.has_value() && !empty_load->has_value(),
          "Load with existing character but no progress returns nullopt");

    // Save with unsorted mission slots -> canonicalized in ascending slot order.
    CampaignProgress initial{
        .missions =
            {
                MissionProgressRecord{.mission_slot = 3U,
                                      .status = MissionProgressStatus::Unlocked,
                                      .best_score = 0U,
                                      .best_time_milliseconds = 0U,
                                      .checkpoint_mask = 0x1U},
                MissionProgressRecord{.mission_slot = 0U,
                                      .status = MissionProgressStatus::Completed,
                                      .best_score = 4'200U,
                                      .best_time_milliseconds = 95'000U,
                                      .checkpoint_mask = 0x7U},
            },
        .updated_unix_milliseconds = 3'000U,
    };

    auto created = store.Save(profile_id, character_id, initial, std::nullopt);
    Check(created.has_value(), "initial Save succeeds");
    if (!created)
      return;
    Check(created->progress.missions.size() == 2U &&
              created->progress.missions[0].mission_slot == 0U &&
              created->progress.missions[1].mission_slot == 3U,
          "saved missions are canonicalized in ascending slot order");

    // Duplicate create (MustBeAbsent) fails with RevisionConflict.
    const auto dup_create =
        store.Save(profile_id, character_id, initial, std::nullopt);
    Check(!dup_create && dup_create.error().code ==
                             CampaignProgressErrorCode::RevisionConflict,
          "second MustBeAbsent Save fails with RevisionConflict");

    // Stale revision fails with RevisionConflict.
    const auto stale =
        store.Save(profile_id, character_id, initial, created->revision - 1U);
    Check(!stale &&
              stale.error().code == CampaignProgressErrorCode::RevisionConflict,
          "stale expected_revision fails with RevisionConflict");

    // Valid optimistic update succeeds.
    CampaignProgress updated = created->progress;
    updated.missions[1].status = MissionProgressStatus::Completed;
    updated.missions[1].best_score = 5'100U;
    updated.missions[1].best_time_milliseconds = 82'500U;
    updated.missions[1].checkpoint_mask = 0x0fU;
    updated.updated_unix_milliseconds = 4'000U;

    auto saved =
        store.Save(profile_id, character_id, updated, created->revision);
    Check(saved.has_value() && saved->revision > created->revision,
          "optimistic update advances revision");
    if (!saved)
      return;
    saved_revision = saved->revision;
  }

  // Reopen database from disk and confirm durability.
  {
    auto reopened = SaveDatabase::Open(MakeConfig(dir.path));
    Check(reopened.has_value(), "reopen database from disk");
    if (!reopened)
      return;
    CampaignProgressStore store(*reopened);
    auto loaded = store.Load(profile_id, character_id);
    Check(loaded.has_value() && loaded->has_value(),
          "Load after reopen recovers persisted record");
    if (!loaded || !*loaded)
      return;
    Check((*loaded)->revision == saved_revision,
          "recovered revision matches committed revision");
    Check((*loaded)->progress.updated_unix_milliseconds == 4'000U &&
              (*loaded)->progress.missions.size() == 2U &&
              (*loaded)->progress.missions[1].mission_slot == 3U &&
              (*loaded)->progress.missions[1].status ==
                  MissionProgressStatus::Completed &&
              (*loaded)->progress.missions[1].best_score == 5'100U &&
              (*loaded)->progress.missions[1].best_time_milliseconds ==
                  82'500U &&
              (*loaded)->progress.missions[1].checkpoint_mask == 0x0fU,
          "recovered fields match committed state exactly");
  }
}

void TestValidationAndCorruptionRejections() {
  TempDir dir("campaign-progress-corrupt");
  auto opened = SaveDatabase::Open(MakeConfig(dir.path));
  Check(opened.has_value(), "open corruption-test database");
  if (!opened)
    return;
  SaveDatabase &db = *opened;
  const ProfileId profile_id = TestProfileId();
  const CharacterId character_id = TestCharacterId();
  SeedProfileAndCharacter(db, profile_id, character_id);

  CampaignProgressStore store(db);

  // Reject duplicate mission_slot.
  CampaignProgress dup_slots{
      .missions = {MissionProgressRecord{.mission_slot = 2U},
                   MissionProgressRecord{.mission_slot = 2U}},
      .updated_unix_milliseconds = 100U,
  };
  const auto r_dup = store.Save(profile_id, character_id, dup_slots);
  Check(!r_dup &&
            r_dup.error().code == CampaignProgressErrorCode::InvalidProgress,
        "duplicate mission_slot rejected");

  // Reject out-of-bounds mission_slot (>= 64).
  CampaignProgress oob_slot{
      .missions = {MissionProgressRecord{
          .mission_slot = static_cast<std::uint16_t>(kCampaignProgressMaxMissions)}},
      .updated_unix_milliseconds = 100U,
  };
  const auto r_oob = store.Save(profile_id, character_id, oob_slot);
  Check(!r_oob &&
            r_oob.error().code == CampaignProgressErrorCode::InvalidProgress,
        "mission_slot >= 64 rejected");

  // Reject > 64 missions.
  CampaignProgress too_many;
  for (std::uint16_t i = 0U; i <= kCampaignProgressMaxMissions; ++i) {
    too_many.missions.push_back(MissionProgressRecord{.mission_slot = i});
  }
  const auto r_many = store.Save(profile_id, character_id, too_many);
  Check(!r_many &&
            r_many.error().code == CampaignProgressErrorCode::InvalidProgress,
        "65 missions rejected");

  // Write valid baseline, then inject corruption directly into SaveDatabase.
  const std::string key = MakeCampaignProgressKey(profile_id, character_id);
  auto baseline = store.Save(
      profile_id, character_id,
      CampaignProgress{.missions = {MissionProgressRecord{
                           .mission_slot = 1U,
                           .status = MissionProgressStatus::Unlocked}},
                       .updated_unix_milliseconds = 500U});
  Check(baseline.has_value(), "baseline valid save succeeds");
  if (!baseline)
    return;

  auto raw_record = db.Read(key);
  Check(raw_record.has_value() && raw_record->has_value(),
        "raw record readable");
  if (!raw_record || !*raw_record)
    return;
  const std::vector<std::byte> good_bytes = (*raw_record)->value;

  auto inject = [&](std::vector<std::byte> payload,
                    const std::uint32_t db_schema_ver) {
    const std::array<SaveMutation, 1U> muts{
        SaveMutation::Put(key, db_schema_ver, std::move(payload),
                          SaveWriteCondition::Unconditional()),
    };
    const auto c = db.Commit(muts);
    Check(c.has_value(), "corruption injection commit succeeds");
  };

  // 1. Truncated record.
  inject(std::vector<std::byte>(good_bytes.begin(), good_bytes.begin() + 10),
         kCampaignProgressSchemaVersion);
  auto r = store.Load(profile_id, character_id);
  Check(!r && r.error().code == CampaignProgressErrorCode::CorruptRecord,
        "truncated record rejected as CorruptRecord");

  // 2. Trailing byte.
  std::vector<std::byte> trailing = good_bytes;
  trailing.push_back(std::byte{0x00});
  inject(std::move(trailing), kCampaignProgressSchemaVersion);
  r = store.Load(profile_id, character_id);
  Check(!r && r.error().code == CampaignProgressErrorCode::CorruptRecord,
        "trailing byte rejected as CorruptRecord");

  // 3. Bad magic.
  std::vector<std::byte> bad_magic = good_bytes;
  bad_magic[0] = std::byte{0x00};
  inject(std::move(bad_magic), kCampaignProgressSchemaVersion);
  r = store.Load(profile_id, character_id);
  Check(!r && r.error().code == CampaignProgressErrorCode::CorruptRecord,
        "bad OOCAMP01 magic rejected as CorruptRecord");

  // 4. Unknown payload version.
  std::vector<std::byte> bad_ver = good_bytes;
  bad_ver[8] = std::byte{0x02};
  inject(std::move(bad_ver), kCampaignProgressSchemaVersion);
  r = store.Load(profile_id, character_id);
  Check(!r && r.error().code == CampaignProgressErrorCode::UnsupportedVersion,
        "unknown payload version rejected as UnsupportedVersion");

  // 5. Unknown SaveDatabase schema version.
  inject(good_bytes, kCampaignProgressSchemaVersion + 1U);
  r = store.Load(profile_id, character_id);
  Check(!r && r.error().code == CampaignProgressErrorCode::UnsupportedVersion,
        "unknown db schema version rejected as UnsupportedVersion");

  // 6. Out-of-bounds mission_slot in stored bytes.
  std::vector<std::byte> bad_slot = good_bytes;
  bad_slot[24] = std::byte{64};
  inject(std::move(bad_slot), kCampaignProgressSchemaVersion);
  r = store.Load(profile_id, character_id);
  Check(!r && r.error().code == CampaignProgressErrorCode::CorruptRecord,
        "out-of-bounds stored slot rejected as CorruptRecord");

  // 7. Invalid status byte in stored bytes.
  std::vector<std::byte> bad_status = good_bytes;
  bad_status[26] = std::byte{9};
  inject(std::move(bad_status), kCampaignProgressSchemaVersion);
  r = store.Load(profile_id, character_id);
  Check(!r && r.error().code == CampaignProgressErrorCode::CorruptRecord,
        "invalid stored status rejected as CorruptRecord");
}

void TestCampaignSummaryUnlockQueriesAndBriefLine() {
  // 1. Empty state summary & brief line.
  {
    const CampaignProgressState empty{};
    const CampaignSummary sum = ComputeCampaignSummary(empty);
    Check(sum.total_missions_recorded == 0U && sum.completed_missions == 0U &&
              sum.unlocked_missions == 0U &&
              sum.total_objectives_completed == 0U &&
              sum.total_checkpoints_reached == 0U &&
              sum.total_best_score == 0U && sum.total_play_milliseconds == 0U &&
              sum.total_play_seconds == 0U,
          "empty campaign progress summarizes to all zeros");
    Check(FormatCampaignBriefLine(empty) ==
              "CAMPAIGN 0/0 DONE  OBJ 0  CHK 0  TIME 0s",
          "empty campaign brief line matches exact deterministic format");
    Check(IsMissionUnlocked(empty, "mission_0", {}),
          "root mission with empty prerequisites is unlocked on fresh state");
    const std::array<std::string_view, 1U> req0{"mission_0"};
    Check(!IsMissionUnlocked(empty, "mission_1", req0),
          "mission with uncompleted prerequisite is locked on fresh state");
  }

  // 2. Populated multi-mission state summary, bitmask popcount, and play time.
  CampaignProgressState state{
      .missions =
          {
              MissionProgressRecord{.mission_slot = 0U,
                                    .status = MissionProgressStatus::Completed,
                                    .best_score = 4'200U,
                                    .best_time_milliseconds = 95'400U,
                                    .checkpoint_mask = 0b0111U}, // 3 bits
              MissionProgressRecord{.mission_slot = 1U,
                                    .status = MissionProgressStatus::Completed,
                                    .best_score = 5'800U,
                                    .best_time_milliseconds = 82'600U,
                                    .checkpoint_mask = 0b1111U}, // 4 bits
              MissionProgressRecord{.mission_slot = 2U,
                                    .status = MissionProgressStatus::Unlocked,
                                    .best_score = 0U,
                                    .best_time_milliseconds = 12'000U,
                                    .checkpoint_mask = 0b0001U}, // 1 bit
              MissionProgressRecord{.mission_slot = 3U,
                                    .status = MissionProgressStatus::Locked,
                                    .best_score = 0U,
                                    .best_time_milliseconds = 0U,
                                    .checkpoint_mask = 0U},
          },
      .updated_unix_milliseconds = 10'000U,
  };

  const CampaignSummary sum = ComputeCampaignSummary(state);
  Check(sum.total_missions_recorded == 4U && sum.completed_missions == 2U &&
            sum.unlocked_missions == 1U &&
            sum.total_objectives_completed == 8U &&
            sum.total_checkpoints_reached == 8U &&
            sum.total_best_score == 10'000U &&
            sum.total_play_milliseconds == 190'000U &&
            sum.total_play_seconds == 190U,
        "populated campaign summary aggregates exact counts, bits, score, and time");
  Check(FormatCampaignBriefLine(state) ==
            "CAMPAIGN 2/4 DONE  OBJ 8  CHK 8  TIME 190s",
        "populated campaign brief line matches exact deterministic format");

  // 3. Canonical slot-ID IsMissionUnlocked (mission_N / slot_N / N).
  {
    const std::array<std::string_view, 2U> both_done{"mission_0", "slot_1"};
    Check(IsMissionUnlocked(state, "3", both_done),
          "mission 3 unlocks once both prerequisites 0 and 1 are completed");

    const std::array<std::string_view, 2U> one_unfinished{"mission_0",
                                                          "mission_2"};
    Check(!IsMissionUnlocked(state, "mission_3", one_unfinished),
          "mission 3 stays locked when prereq mission_2 is only Unlocked");

    // Explicitly Unlocked mission 2 remains unlocked even with an uncompleted prereq.
    const std::array<std::string_view, 1U> req3{"mission_3"};
    Check(IsMissionUnlocked(state, "mission_2", req3),
          "explicitly Unlocked mission stays unlocked");

    // Reject malformed, leading-zero, out-of-range, and self-referential IDs.
    const std::array<std::string_view, 1U> self_req{"mission_4"};
    Check(!IsMissionUnlocked(state, "mission_4", self_req),
          "self-referential prerequisite fails closed");
    Check(!IsMissionUnlocked(state, "mission_64", {}),
          "out-of-range mission_64 fails closed");
    Check(!IsMissionUnlocked(state, "mission_01", {}),
          "leading-zero mission_01 fails closed");
    Check(!IsMissionUnlocked(state, "", {}), "empty mission_id fails closed");
    Check(!IsMissionUnlocked(state, "unknown_level", {}),
          "non-canonical mission_id without roster fails closed");
    const std::array<std::string_view, 1U> bad_prereq{"bad_prereq"};
    Check(!IsMissionUnlocked(state, "mission_0", bad_prereq),
          "malformed prerequisite ID fails closed");
  }

  // 4. Data-driven roster overload (arbitrary clean-room scene IDs).
  {
    const std::array<std::string_view, 4U> roster{
        "training_courtyard",
        "dockyard_infiltration",
        "research_facility",
        "final_extraction",
    };
    const std::array<std::string_view, 2U> done_prereqs{
        "training_courtyard", "dockyard_infiltration"};
    Check(IsMissionUnlocked(state, "final_extraction", done_prereqs, roster),
          "roster-mapped mission unlocks when all prereq IDs are completed");

    const std::array<std::string_view, 1U> incomplete_prereq{
        "research_facility"};
    Check(!IsMissionUnlocked(state, "final_extraction", incomplete_prereq,
                             roster),
          "roster-mapped mission stays locked while prereq is not completed");

    Check(!IsMissionUnlocked(state, "not_in_roster", {}, roster),
          "unknown roster mission ID fails closed");

    const std::array<std::string_view, 2U> dup_roster{"training_courtyard",
                                                      "training_courtyard"};
    Check(!IsMissionUnlocked(state, "training_courtyard", {}, dup_roster),
          "duplicate entries in roster fail closed");
  }

  // 5. Slot-based overload and resilience against unvalidated duplicate/invalid slots.
  {
    const std::array<std::uint16_t, 2U> slot_prereqs{0U, 1U};
    Check(IsMissionSlotUnlocked(state, 3U, slot_prereqs),
          "IsMissionSlotUnlocked succeeds when prerequisite slots are Completed");
    Check(!IsMissionSlotUnlocked(state, 64U, {}),
          "IsMissionSlotUnlocked rejects out-of-range slot 64");

    CampaignProgressState dirty = state;
    dirty.missions.push_back(MissionProgressRecord{
        .mission_slot = 0U, // duplicate slot 0
        .status = MissionProgressStatus::Completed,
        .best_score = 99'999U,
        .best_time_milliseconds = 99'999U,
        .checkpoint_mask = 0xFFFFFFFFU,
    });
    dirty.missions.push_back(MissionProgressRecord{
        .mission_slot = 70U, // out-of-range slot
        .status = MissionProgressStatus::Completed,
        .best_score = 50'000U,
    });
    dirty.missions.push_back(MissionProgressRecord{
        .mission_slot = 5U,
        .status = static_cast<MissionProgressStatus>(99U), // invalid status
        .best_score = 50'000U,
    });
    const CampaignSummary clean_sum = ComputeCampaignSummary(dirty);
    Check(clean_sum == sum,
          "ComputeCampaignSummary ignores duplicate, out-of-range, and invalid-status records");
  }

  // 6. Agency rank tiering and campaign stats/best-time formatting.
  {
    const CampaignAgencyRankInfo empty_rank =
        ComputeCampaignAgencyRank(CampaignSummary{}, 18U);
    Check(empty_rank.rank_tier == 1U && empty_rank.rank_code == "R1" &&
              empty_rank.rank_title == "FIELD TRAINEE" &&
              empty_rank.completed_missions == 0U &&
              empty_rank.total_campaign_missions == 18U &&
              empty_rank.total_best_time_ms == 0U,
          "empty summary maps to rank R1 FIELD TRAINEE");

    const CampaignAgencyRankInfo mid_rank = ComputeCampaignAgencyRank(sum, 18U);
    Check(mid_rank.rank_tier == 2U && mid_rank.rank_code == "R2" &&
              mid_rank.rank_title == "JUNIOR AGENT" &&
              mid_rank.completed_missions == 2U &&
              mid_rank.total_best_score == 10'000U &&
              mid_rank.total_best_time_ms == 190'000U,
          "2-mission summary maps to rank R2 JUNIOR AGENT with summed score/time");

    CampaignSummary full_sum{};
    full_sum.completed_missions = 22U;
    full_sum.total_best_score = 99'000U;
    full_sum.total_play_milliseconds = 3'665'000ULL;
    const CampaignAgencyRankInfo top_rank =
        ComputeCampaignAgencyRank(full_sum, 18U);
    Check(top_rank.rank_tier == 8U && top_rank.rank_code == "R8" &&
              top_rank.rank_title == "DIRECTOR" &&
              top_rank.completed_missions == 18U,
          "completed count clamps to campaign total and reaches R8 DIRECTOR");

    Check(FormatCampaignBestTime(0ULL) == "--:--",
          "zero best time formats as --:--");
    Check(FormatCampaignBestTime(190'000ULL) == "03:10",
          "190s best time formats as 03:10");
    Check(FormatCampaignBestTime(3'665'000ULL) == "1:01:05",
          "over-1h best time formats as 1:01:05");
    Check(FormatCampaignStatsLine(sum, 18U) ==
              "02/18 CLEARED  BEST 03:10  SCORE 10000",
          "FormatCampaignStatsLine produces compact deterministic summary");
  }

  // 7. Clean-room agency commendation evaluation and formatting.
  {
    const AgencyMedalSummary none = EvaluateAgencyMedals(CampaignSummary{}, 18U);
    Check(none.earned_mask == 0U && none.earned_count == 0U &&
              none.total_count == kAgencyMedalCount &&
              !none.Has(AgencyMedalBit::FirstDeployment) &&
              !none.Has(AgencyMedalBit::Sharpshooter) &&
              !none.Has(AgencyMedalBit::GhostProtocol),
          "empty summary and zero session stats earn 0 medals");
    Check(FormatAgencyMedalsSummaryLine(none) == "MEDALS: 0/6  [NONE EARNED]",
          "zero medals format cleanly as NONE EARNED");

    // Zero-mission total must not falsely award CampaignClear; <5 shots guards Sharpshooter.
    CampaignSummary zero_total_sum{};
    zero_total_sum.completed_missions = 1U;
    const AgencyMedalSummary guarded = EvaluateAgencyMedals(
        zero_total_sum, 0U, 4U, 4U, 10U, 1U, 0U);
    Check(guarded.Has(AgencyMedalBit::FirstDeployment) &&
              !guarded.Has(AgencyMedalBit::CampaignClear) &&
              !guarded.Has(AgencyMedalBit::Sharpshooter) &&
              !guarded.Has(AgencyMedalBit::GhostProtocol) &&
              guarded.earned_count == 1U,
          "zero campaign total prevents CampaignClear and <5 shots prevents Sharpshooter");

    // Threshold boundaries: 5 completed (FieldVeteran), 12 completed (SeniorOperative),
    // 60% of 5 shots = 3 hits (Sharpshooter), 0 damage with objective (GhostProtocol),
    // and bonus objective even with damage > 0 (GhostProtocol).
    CampaignSummary vet_sum{};
    vet_sum.completed_missions = 5U;
    const AgencyMedalSummary vet = EvaluateAgencyMedals(
        vet_sum, 18U, 5U, 3U, 0U, 1U, 0U);
    Check(vet.Has(AgencyMedalBit::FirstDeployment) &&
              vet.Has(AgencyMedalBit::FieldVeteran) &&
              !vet.Has(AgencyMedalBit::SeniorOperative) &&
              !vet.Has(AgencyMedalBit::CampaignClear) &&
              vet.Has(AgencyMedalBit::Sharpshooter) &&
              vet.Has(AgencyMedalBit::GhostProtocol) &&
              vet.earned_count == 4U,
          "threshold checks award FirstDeployment, FieldVeteran, 60% Sharpshooter, and no-damage GhostProtocol");

    CampaignSummary almost_sharp_sum{};
    almost_sharp_sum.completed_missions = 12U;
    const AgencyMedalSummary senior = EvaluateAgencyMedals(
        almost_sharp_sum, 18U, 10U, 5U, 25U, 2U, 1U);
    Check(senior.Has(AgencyMedalBit::SeniorOperative) &&
              !senior.Has(AgencyMedalBit::Sharpshooter) &&
              senior.Has(AgencyMedalBit::GhostProtocol) &&
              senior.earned_count == 4U,
          "12 missions grants SeniorOperative, 5/10 fails Sharpshooter, bonus grants GhostProtocol");

    // Overflow-safe accuracy check with large UINT32 counts (~75% hit rate).
    CampaignSummary clear_sum{};
    clear_sum.completed_missions = 18U;
    const AgencyMedalSummary all_earned = EvaluateAgencyMedals(
        clear_sum, 18U, 100'000'000U, 75'000'000U, 0U, 3U, 1U);
    Check(all_earned.earned_count == 6U &&
              all_earned.Has(AgencyMedalBit::CampaignClear) &&
              all_earned.Has(AgencyMedalBit::Sharpshooter),
          "18/18 missions and large 75% hit counts earn all 6 medals without overflow");

    Check(AgencyMedalDisplayName(AgencyMedalBit::FirstDeployment) == "FIRST DEPLOY" &&
              AgencyMedalDisplayName(AgencyMedalBit::FieldVeteran) == "FIELD VETERAN" &&
              AgencyMedalDisplayName(AgencyMedalBit::SeniorOperative) == "SENIOR AGENT" &&
              AgencyMedalDisplayName(AgencyMedalBit::CampaignClear) == "CAMPAIGN CLEAR" &&
              AgencyMedalDisplayName(AgencyMedalBit::Sharpshooter) == "SHARPSHOOTER" &&
              AgencyMedalDisplayName(AgencyMedalBit::GhostProtocol) == "GHOST PROTOCOL" &&
              AgencyMedalDisplayName(static_cast<AgencyMedalBit>(0U)) == "UNKNOWN",
          "AgencyMedalDisplayName returns exact uppercase labels and UNKNOWN fallback");
    Check(all_earned.earned_mask == 0x3FU &&
              all_earned.Has(AgencyMedalBit::FirstDeployment) &&
              all_earned.Has(AgencyMedalBit::FieldVeteran) &&
              all_earned.Has(AgencyMedalBit::SeniorOperative) &&
              all_earned.Has(AgencyMedalBit::CampaignClear) &&
              all_earned.Has(AgencyMedalBit::Sharpshooter) &&
              all_earned.Has(AgencyMedalBit::GhostProtocol),
          "all 6 earned medals populate exact 6-bit earned_mask 0x3F");
    Check(FormatAgencyMedalsSummaryLine(all_earned) ==
              "MEDALS: 6/6  [FIRST DEPLOY, FIELD VETERAN, SENIOR AGENT, CAMPAIGN CLEAR, SHARPSHOOTER, GHOST PROTOCOL]",
          "FormatAgencyMedalsSummaryLine lists all 6 earned medals in bit order");

    // Formatting and evaluation across 3, 4, and 5 earned medals.
    CampaignSummary three_medal_sum{};
    three_medal_sum.completed_missions = 1U;
    const AgencyMedalSummary three_earned = EvaluateAgencyMedals(
        three_medal_sum, 18U, 5U, 3U, 0U, 1U, 0U);
    Check(three_earned.earned_count == 3U &&
              FormatAgencyMedalsSummaryLine(three_earned) ==
                  "MEDALS: 3/6  [FIRST DEPLOY, SHARPSHOOTER, GHOST PROTOCOL]",
          "3 earned medals format in deterministic bit order");
    Check(FormatAgencyMedalsSummaryLine(vet) ==
              "MEDALS: 4/6  [FIRST DEPLOY, FIELD VETERAN, SHARPSHOOTER, GHOST PROTOCOL]" &&
              FormatAgencyMedalsSummaryLine(senior) ==
                  "MEDALS: 4/6  [FIRST DEPLOY, FIELD VETERAN, SENIOR AGENT, GHOST PROTOCOL]",
          "4 earned medals format exact earned subsets in deterministic bit order");

    CampaignSummary five_medal_sum{};
    five_medal_sum.completed_missions = 12U;
    const AgencyMedalSummary five_earned = EvaluateAgencyMedals(
        five_medal_sum, 18U, 10U, 6U, 15U, 2U, 1U);
    Check(five_earned.earned_count == 5U &&
              !five_earned.Has(AgencyMedalBit::CampaignClear) &&
              five_earned.Has(AgencyMedalBit::Sharpshooter) &&
              five_earned.Has(AgencyMedalBit::GhostProtocol) &&
              FormatAgencyMedalsSummaryLine(five_earned) ==
                  "MEDALS: 5/6  [FIRST DEPLOY, FIELD VETERAN, SENIOR AGENT, SHARPSHOOTER, GHOST PROTOCOL]",
          "5 earned medals format exact 5/6 summary line without CampaignClear");

    // Clamping & zero-total edge cases:
    // (a) 0 completed with total_campaign_missions == 0 must not trigger 0 >= 0 CampaignClear.
    const AgencyMedalSummary zero_both =
        EvaluateAgencyMedals(CampaignSummary{}, 0U);
    Check(zero_both.earned_mask == 0U && zero_both.earned_count == 0U &&
              !zero_both.Has(AgencyMedalBit::CampaignClear),
          "0 completed and 0 campaign total earns 0 medals without 0>=0 CampaignClear");

    // (b) High completed count with total_campaign_missions == 0 keeps tier medals but omits CampaignClear.
    CampaignSummary zero_total_veteran_sum{};
    zero_total_veteran_sum.completed_missions = 15U;
    const AgencyMedalSummary zero_total_five = EvaluateAgencyMedals(
        zero_total_veteran_sum, 0U, 8U, 6U, 0U, 2U, 0U);
    Check(zero_total_five.earned_count == 5U &&
              zero_total_five.Has(AgencyMedalBit::FirstDeployment) &&
              zero_total_five.Has(AgencyMedalBit::FieldVeteran) &&
              zero_total_five.Has(AgencyMedalBit::SeniorOperative) &&
              !zero_total_five.Has(AgencyMedalBit::CampaignClear) &&
              zero_total_five.Has(AgencyMedalBit::Sharpshooter) &&
              zero_total_five.Has(AgencyMedalBit::GhostProtocol),
          "total_campaign_missions == 0 preserves progression medals while suppressing CampaignClear");

    // (c) completed_missions > total_campaign_missions clamps before tier thresholds (2 -> blocks >=5, 8 -> allows >=5 but blocks >=12, 30/18 -> 6/6).
    CampaignSummary clamped_sum{};
    clamped_sum.completed_missions = 5U;
    const AgencyMedalSummary clamped_medals =
        EvaluateAgencyMedals(clamped_sum, 2U);
    Check(clamped_medals.Has(AgencyMedalBit::FirstDeployment) &&
              clamped_medals.Has(AgencyMedalBit::CampaignClear) &&
              !clamped_medals.Has(AgencyMedalBit::FieldVeteran) &&
              clamped_medals.earned_count == 2U,
          "EvaluateAgencyMedals clamps completed_missions to total_campaign_missions=2");

    CampaignSummary clamped_mid_sum{};
    clamped_mid_sum.completed_missions = 25U;
    const AgencyMedalSummary clamped_mid =
        EvaluateAgencyMedals(clamped_mid_sum, 8U);
    Check(clamped_mid.earned_count == 3U &&
              clamped_mid.Has(AgencyMedalBit::FirstDeployment) &&
              clamped_mid.Has(AgencyMedalBit::FieldVeteran) &&
              clamped_mid.Has(AgencyMedalBit::CampaignClear) &&
              !clamped_mid.Has(AgencyMedalBit::SeniorOperative) &&
              FormatAgencyMedalsSummaryLine(clamped_mid) ==
                  "MEDALS: 3/6  [FIRST DEPLOY, FIELD VETERAN, CAMPAIGN CLEAR]",
          "EvaluateAgencyMedals clamps completed_missions=25 to total=8 (earns FieldVeteran + CampaignClear, blocks SeniorOperative)");

    CampaignSummary over_full_sum{};
    over_full_sum.completed_missions = 30U;
    const AgencyMedalSummary clamped_all = EvaluateAgencyMedals(
        over_full_sum, 18U, 12U, 9U, 0U, 4U, 1U);
    Check(clamped_all.earned_count == 6U &&
              clamped_all.earned_mask == 0x3FU &&
              FormatAgencyMedalsSummaryLine(clamped_all) ==
                  "MEDALS: 6/6  [FIRST DEPLOY, FIELD VETERAN, SENIOR AGENT, CAMPAIGN CLEAR, SHARPSHOOTER, GHOST PROTOCOL]",
          "completed_missions > 18 clamps cleanly to 18/18 and formats all 6 earned medals");

    AgencyMedalSummary zero_total_field = three_earned;
    zero_total_field.total_count = 0U;
    Check(FormatAgencyMedalsSummaryLine(zero_total_field) ==
              "MEDALS: 3/6  [FIRST DEPLOY, SHARPSHOOTER, GHOST PROTOCOL]",
          "FormatAgencyMedalsSummaryLine falls back to kAgencyMedalCount when total_count is 0");
  }

  // 8. Clean-room 8-tier Agency Rank ladder metadata and compact row formatting.
  {
    constexpr std::array<std::uint32_t, kAgencyRankTierCount> kExpectedMins{{
        0U, 1U, 3U, 6U, 9U, 12U, 15U, 18U,
    }};
    for (std::uint32_t t = 1U; t <= kAgencyRankTierCount; ++t) {
      const AgencyRankLadderEntry entry = GetAgencyRankLadderEntry(t, 18U);
      Check(entry.tier == t &&
                entry.min_completed_missions == kExpectedMins[t - 1U],
            "GetAgencyRankLadderEntry matches expected 18-mission threshold");

      CampaignSummary at_threshold{};
      at_threshold.completed_missions = entry.min_completed_missions;
      const CampaignAgencyRankInfo computed =
          ComputeCampaignAgencyRank(at_threshold, 18U);
      Check(computed.rank_tier == entry.tier &&
                computed.rank_code == entry.rank_code &&
                computed.rank_title == entry.rank_title,
            "ladder entry matches ComputeCampaignAgencyRank at exact threshold");

      if (t >= 2U) {
        CampaignSummary below_threshold{};
        below_threshold.completed_missions = entry.min_completed_missions - 1U;
        Check(ComputeCampaignAgencyRank(below_threshold, 18U).rank_tier ==
                  t - 1U,
              "one mission below ladder threshold stays in prior rank tier");
      }

      // Zero campaign total defaults to 18 missions.
      Check(GetAgencyRankLadderEntry(t, 0U) == entry,
            "GetAgencyRankLadderEntry treats total_campaign_missions=0 as 18");

      // Both highlighted and plain rows stay strictly <= 40 chars for RANKS.HOG.
      const std::string plain_row = FormatAgencyRankLadderRow(t, 0U, 18U);
      const std::string current_row = FormatAgencyRankLadderRow(t, t, 18U);
      Check(!plain_row.empty() && plain_row.size() <= 40U &&
                current_row.size() <= 40U &&
                current_row == plain_row + " [CURRENT]",
            "FormatAgencyRankLadderRow stays <= 40 chars with and without [CURRENT]");
    }

    // Tier clamping and exact formatted strings.
    Check(GetAgencyRankLadderEntry(0U, 18U) == GetAgencyRankLadderEntry(1U, 18U) &&
              GetAgencyRankLadderEntry(99U, 18U) ==
                  GetAgencyRankLadderEntry(kAgencyRankTierCount, 18U),
          "GetAgencyRankLadderEntry clamps out-of-range tiers to [1..8]");
    Check(FormatAgencyRankLadderRow(1U, 3U, 18U) == "R1 FIELD TRAINEE (0)" &&
              FormatAgencyRankLadderRow(1U, 1U, 18U) ==
                  "R1 FIELD TRAINEE (0) [CURRENT]" &&
              FormatAgencyRankLadderRow(6U, 6U, 18U) ==
                  "R6 LEAD OPERATIVE (12+) [CURRENT]" &&
              FormatAgencyRankLadderRow(8U, 8U, 18U) ==
                  "R8 DIRECTOR (18+) [CURRENT]" &&
              FormatAgencyRankLadderRow(0U, 1U, 18U) ==
                  "R1 FIELD TRAINEE (0) [CURRENT]" &&
              FormatAgencyRankLadderRow(99U, 8U, 18U) ==
                  "R8 DIRECTOR (18+) [CURRENT]",
          "FormatAgencyRankLadderRow formats exact compact ASCII rank rows");

    // Short 6-mission campaign caps thresholds monotonically at total=6.
    const std::array<std::uint32_t, kAgencyRankTierCount> kShortExpected{{
        0U, 1U, 3U, 6U, 6U, 6U, 6U, 6U,
    }};
    for (std::uint32_t t = 1U; t <= kAgencyRankTierCount; ++t) {
      const AgencyRankLadderEntry short_entry = GetAgencyRankLadderEntry(t, 6U);
      Check(short_entry.min_completed_missions == kShortExpected[t - 1U],
            "total_campaign_missions=6 clamps ladder thresholds monotonically to <= 6");
    }
    CampaignSummary six_done{};
    six_done.completed_missions = 6U;
    Check(ComputeCampaignAgencyRank(six_done, 6U).rank_tier == 8U &&
              FormatAgencyRankLadderRow(8U, 8U, 6U) ==
                  "R8 DIRECTOR (6+) [CURRENT]" &&
              FormatAgencyRankLadderRow(8U, 8U, 0U) ==
                  "R8 DIRECTOR (18+) [CURRENT]",
          "total=6 reaches R8 DIRECTOR at 6+ while total=0 defaults to 18+");
  }

  // 9. Clean-room mission par-time rating and signed delta formatting (Wave 64).
  {
    using omega::profiles::EvaluateMissionParRating;
    using omega::profiles::FormatMissionParDelta;

    Check(EvaluateMissionParRating(0U, 120000U, 0U) == 'C' &&
              EvaluateMissionParRating(90000U, 0U, 0U) == 'C' &&
              EvaluateMissionParRating(0U, 0U, 0U) == 'C',
          "EvaluateMissionParRating fails safe to 'C' when elapsed_ms or par_ms is 0");
    Check(EvaluateMissionParRating(108000U, 120000U, 0U) == 'S' &&
              EvaluateMissionParRating(120000U, 120000U, 0U) == 'S',
          "EvaluateMissionParRating awards 'S' at or under par with zero damage");
    Check(EvaluateMissionParRating(120000U, 120000U, 10U) == 'A' &&
              EvaluateMissionParRating(150000U, 120000U, 25U) == 'A' &&
              EvaluateMissionParRating(150000U, 120000U, 26U) == 'B',
          "EvaluateMissionParRating awards 'A' under par with damage or <=125% par with <=25 damage");
    Check(EvaluateMissionParRating(192000U, 120000U, 80U) == 'B' &&
              EvaluateMissionParRating(192001U, 120000U, 0U) == 'C',
          "EvaluateMissionParRating transitions 'B' -> 'C' cleanly past 160% par");

    Check(FormatMissionParDelta(0U, 120000U) == "--:--" &&
              FormatMissionParDelta(120000U, 0U) == "--:--" &&
              FormatMissionParDelta(108000U, 120000U) == "-0:12" &&
              FormatMissionParDelta(128000U, 120000U) == "+0:08" &&
              FormatMissionParDelta(120000U, 120000U) == "-0:00" &&
              FormatMissionParDelta(120000U, 195000U) == "-1:15" &&
              FormatMissionParDelta(255000U, 120000U) == "+2:15",
          "FormatMissionParDelta formats signed M:SS deltas and '--:--' fail-safe");
  }
}
} // namespace

int main() {
  TestRoundTripReopenAndRevisionChecks();
  TestValidationAndCorruptionRejections();
  TestCampaignSummaryUnlockQueriesAndBriefLine();
  if (g_failures != 0) {
    std::cerr << g_failures << " campaign_progress failure(s)\n";
    return 1;
  }
  std::cout << "omega_campaign_progress_tests: all checks passed\n";
  return 0;
}
