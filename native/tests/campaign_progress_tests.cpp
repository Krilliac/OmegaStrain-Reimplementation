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
using omega::profiles::CampaignProgress;
using omega::profiles::CampaignProgressError;
using omega::profiles::CampaignProgressErrorCode;
using omega::profiles::CampaignProgressStore;
using omega::profiles::CharacterCatalog;
using omega::profiles::CharacterId;
using omega::profiles::CharacterMetadata;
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
} // namespace

int main() {
  TestRoundTripReopenAndRevisionChecks();
  TestValidationAndCorruptionRejections();
  if (g_failures != 0) {
    std::cerr << g_failures << " campaign_progress failure(s)\n";
    return 1;
  }
  std::cout << "omega_campaign_progress_tests: all checks passed\n";
  return 0;
}
