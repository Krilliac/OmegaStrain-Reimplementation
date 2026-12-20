#pragma once

#include "omega/profiles/character_catalog.h"
#include "omega/profiles/profile_catalog.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::persistence {
class SaveDatabase;
}

namespace omega::profiles {
// Project-owned native campaign progression persistence over SaveDatabase.
// This schema (binary magic "OOCAMP01") is strictly OpenOmega application
// state: it models no retail save, campaign structure, scoring table, or
// PlayStation 2 memory-card record.
inline constexpr std::uint32_t kCampaignProgressSchemaVersion = 1U;
inline constexpr std::size_t kCampaignProgressMaxMissions = 64U;
// Exact byte length of:
//   profiles/<32-hex-profile-id>/characters/<32-hex-char-id>/campaign_progress
inline constexpr std::size_t kCampaignProgressKeyBytes = 103U;
// SaveDatabase::SaveDatabaseLimits::max_key_bytes defaults to 96; callers
// storing campaign progress should configure at least 128 (<= kHardMaxKeyBytes).
inline constexpr std::size_t kCampaignProgressRecommendedMaxKeyBytes = 128U;

enum class MissionProgressStatus : std::uint8_t {
  Locked = 0U,
  Unlocked = 1U,
  Completed = 2U,
};

[[nodiscard]] constexpr bool
IsValidMissionProgressStatus(const MissionProgressStatus status) noexcept {
  return static_cast<std::uint8_t>(status) <=
         static_cast<std::uint8_t>(MissionProgressStatus::Completed);
}

[[nodiscard]] std::string_view
MissionProgressStatusName(MissionProgressStatus status) noexcept;

struct MissionProgressRecord {
  std::uint16_t mission_slot = 0U;
  MissionProgressStatus status = MissionProgressStatus::Locked;
  std::uint32_t best_score = 0U;
  std::uint32_t best_time_milliseconds = 0U;
  std::uint32_t checkpoint_mask = 0U;

  [[nodiscard]] bool operator==(const MissionProgressRecord &) const = default;
};

struct CampaignProgress {
  std::vector<MissionProgressRecord> missions;
  std::uint64_t updated_unix_milliseconds = 0U;

  [[nodiscard]] bool operator==(const CampaignProgress &) const = default;
};

using CampaignProgressState = CampaignProgress;

// Clean-room aggregate summary derived purely from recorded MissionProgressRecord
// entries (zero retail campaign IDs or hardcoded mission tables).
struct CampaignSummary final {
  std::uint32_t total_missions_recorded = 0U;
  std::uint32_t completed_missions = 0U;
  std::uint32_t unlocked_missions = 0U;
  std::uint32_t total_objectives_completed = 0U;
  std::uint32_t total_checkpoints_reached = 0U;
  std::uint64_t total_best_score = 0U;
  std::uint64_t total_play_milliseconds = 0U;
  std::uint64_t total_play_seconds = 0U;

  [[nodiscard]] bool operator==(const CampaignSummary &) const noexcept = default;
};

// [any thread; reentrant] Aggregates mission, objective/checkpoint bitmask, score,
// and play-time totals across valid unique slots (< 64) in `progress`.
[[nodiscard]] CampaignSummary
ComputeCampaignSummary(const CampaignProgressState &progress) noexcept;

// [any thread; reentrant] Returns true when `mission_slot` (< 64) is either
// explicitly recorded as Unlocked/Completed in `progress` OR every slot in
// `required_prereq_slots` is recorded as Completed (rejecting self-dependencies
// and out-of-range slots >= 64).
[[nodiscard]] bool IsMissionSlotUnlocked(
    const CampaignProgressState &progress, std::uint16_t mission_slot,
    std::span<const std::uint16_t> required_prereq_slots) noexcept;

// [any thread; reentrant] Data-driven string-ID mission unlock query using
// canonical slot identifiers ("0".."63", "slot_0".."slot_63", or
// "mission_0".."mission_63"). Fails closed (false) on empty, malformed,
// self-referential, or out-of-range IDs.
[[nodiscard]] bool IsMissionUnlocked(
    const CampaignProgressState &progress, std::string_view mission_id,
    std::span<const std::string_view> required_prereq_ids) noexcept;

// [any thread; reentrant] Data-driven mission unlock query resolving arbitrary
// clean-room mission IDs through a caller-provided ordered `mission_roster`
// (index == mission_slot < 64). Fails closed (false) on unknown, duplicate, or
// out-of-range IDs.
[[nodiscard]] bool IsMissionUnlocked(
    const CampaignProgressState &progress, std::string_view mission_id,
    std::span<const std::string_view> required_prereq_ids,
    std::span<const std::string_view> mission_roster) noexcept;

// [any thread; reentrant] Formats a compact, deterministic, identity-free ASCII
// campaign summary line suitable for HUD/CLI display.
[[nodiscard]] std::string
FormatCampaignBriefLine(const CampaignProgressState &progress);

// Clean-room operative rank and aggregate campaign stats derived purely from
// CampaignSummary (zero retail rank tables or campaign identifiers).
struct CampaignAgencyRankInfo final {
  std::uint32_t rank_tier = 1U;
  std::uint32_t completed_missions = 0U;
  std::uint32_t total_campaign_missions = 18U;
  std::uint64_t total_best_score = 0U;
  std::uint64_t total_best_time_ms = 0U;
  std::string_view rank_code{};
  std::string_view rank_title{};

  [[nodiscard]] bool
  operator==(const CampaignAgencyRankInfo &) const noexcept = default;
};

// [any thread; reentrant] Computes a clean-room agency rank tier (R1..R8) and
// aggregate campaign progression metrics from `summary`.
[[nodiscard]] CampaignAgencyRankInfo
ComputeCampaignAgencyRank(const CampaignSummary &summary,
                          std::uint32_t total_campaign_missions = 18U) noexcept;

inline constexpr std::uint32_t kAgencyRankTierCount = 8U;

struct AgencyRankLadderEntry final {
  std::uint32_t tier = 1U;
  std::uint32_t min_completed_missions = 0U;
  std::string_view rank_code{};
  std::string_view rank_title{};

  [[nodiscard]] bool
  operator==(const AgencyRankLadderEntry &) const noexcept = default;
};

// [any thread; reentrant] Returns clean-room rank ladder metadata for `tier`
// (clamped to [1, kAgencyRankTierCount]; `total_campaign_missions == 0`
// defaults to 18).
[[nodiscard]] AgencyRankLadderEntry
GetAgencyRankLadderEntry(std::uint32_t tier,
                         std::uint32_t total_campaign_missions = 18U) noexcept;

// [any thread; reentrant] Formats a compact ASCII rank-ladder row (<= 40 chars,
// e.g. "R1 FIELD TRAINEE (0)" or "R8 DIRECTOR (18+) [CURRENT]") suitable for
// Command Center RANKS sub-views.
[[nodiscard]] std::string
FormatAgencyRankLadderRow(std::uint32_t tier, std::uint32_t current_rank_tier,
                          std::uint32_t total_campaign_missions = 18U);

// [any thread; reentrant] Formats a compact MM:SS or H:MM:SS best-time label
// ("--:--" when `total_best_time_ms` is 0).
[[nodiscard]] std::string
FormatCampaignBestTime(std::uint64_t total_best_time_ms);

// [any thread; reentrant] Formats a compact ASCII campaign progression summary
// line ("NN/MM CLEARED  BEST MM:SS  SCORE N") suitable for Command Center and
// Pause Dossier panels.
[[nodiscard]] std::string
FormatCampaignStatsLine(const CampaignSummary &summary,
                        std::uint32_t total_campaign_missions = 18U);

// Clean-room operational commendation bits (zero retail medal IDs or prose).
enum class AgencyMedalBit : std::uint32_t {
  FirstDeployment = 1U << 0U,
  FieldVeteran = 1U << 1U,
  SeniorOperative = 1U << 2U,
  CampaignClear = 1U << 3U,
  Sharpshooter = 1U << 4U,
  GhostProtocol = 1U << 5U,
};

inline constexpr std::uint32_t kAgencyMedalCount = 6U;

struct AgencyMedalSummary final {
  std::uint32_t earned_mask = 0U;
  std::uint32_t earned_count = 0U;
  std::uint32_t total_count = kAgencyMedalCount;

  [[nodiscard]] constexpr bool Has(const AgencyMedalBit bit) const noexcept {
    return (earned_mask & static_cast<std::uint32_t>(bit)) != 0U;
  }

  [[nodiscard]] friend constexpr bool
  operator==(const AgencyMedalSummary &,
             const AgencyMedalSummary &) noexcept = default;
};

// [any thread; reentrant] Evaluates clean-room agency commendation bits from
// campaign progression and optional tactical session stats.
[[nodiscard]] AgencyMedalSummary EvaluateAgencyMedals(
    const CampaignSummary &summary,
    std::uint32_t total_campaign_missions = 18U,
    std::uint32_t session_shots_fired = 0U,
    std::uint32_t session_shots_hit = 0U,
    std::uint32_t session_damage_taken = 0U,
    std::uint32_t session_completed_objectives = 0U,
    std::uint32_t session_bonus_completed = 0U) noexcept;

// [any thread; reentrant] Returns the compact uppercase ASCII display label for
// an AgencyMedalBit.
[[nodiscard]] std::string_view
AgencyMedalDisplayName(AgencyMedalBit bit) noexcept;

// [any thread; reentrant] Formats "MEDALS: N/6  [NAME1, NAME2, ...]" or
// "MEDALS: 0/6  [NONE EARNED]".
[[nodiscard]] std::string
FormatAgencyMedalsSummaryLine(const AgencyMedalSummary &medals);

// [any thread; reentrant] Evaluates a clean-room mission par-time grade
// ('S', 'A', 'B', or 'C') from elapsed time, par time, and damage taken
// without altering the OOCAMP01 v1 persistence schema. Returns 'C' when
// `elapsed_ms == 0` or `par_ms == 0`.
[[nodiscard]] char EvaluateMissionParRating(std::uint32_t elapsed_ms,
                                            std::uint32_t par_ms,
                                            std::uint32_t damage_taken) noexcept;

// [any thread; reentrant] Formats a signed par-time delta ("-0:12" under/at
// par, "+0:08" over par, or "--:--" when either `elapsed_ms` or `par_ms` is 0).
[[nodiscard]] std::string FormatMissionParDelta(std::uint32_t elapsed_ms,
                                                std::uint32_t par_ms);

struct CampaignProgressSnapshot {
  ProfileId profile_id;
  CharacterId character_id;
  CampaignProgress progress;
  // Exact SaveDatabase generation that last wrote this record.
  std::uint64_t revision = 0U;
};

enum class CampaignProgressErrorCode : std::uint8_t {
  InvalidProgress = 0U,
  NotFound = 1U,
  RevisionConflict = 2U,
  CorruptRecord = 3U,
  UnsupportedVersion = 4U,
  StorageFailure = 5U,
  ResourceExhausted = 6U,
};

[[nodiscard]] std::string_view
CampaignProgressErrorCodeName(CampaignProgressErrorCode code) noexcept;

struct CampaignProgressError {
  CampaignProgressErrorCode code = CampaignProgressErrorCode::StorageFailure;
  std::string message;
};

// [any thread; reentrant] Constructs the canonical SaveDatabase key:
// profiles/<32-hex-profile-id>/characters/<32-hex-char-id>/campaign_progress
[[nodiscard]] std::string MakeCampaignProgressKey(ProfileId profile_id,
                                                  CharacterId character_id);

// Non-hot-reloadable typed facade over one externally owned SaveDatabase.
// Like CharacterCatalog, all methods are externally serialized on one
// persistence/game thread, validate parent profile + character existence, and
// enforce transactional optimistic concurrency via expected_revision.
class CampaignProgressStore final {
public:
  explicit CampaignProgressStore(persistence::SaveDatabase &database) noexcept;

  CampaignProgressStore(const CampaignProgressStore &) = delete;
  CampaignProgressStore &operator=(const CampaignProgressStore &) = delete;
  CampaignProgressStore(CampaignProgressStore &&) = delete;
  CampaignProgressStore &operator=(CampaignProgressStore &&) = delete;

  // [owning persistence/game thread] Returns empty when the parent character
  // exists but no campaign_progress record has been written yet. A missing
  // parent profile or character returns NotFound.
  [[nodiscard]]
  std::expected<std::optional<CampaignProgressSnapshot>, CampaignProgressError>
  Load(ProfileId profile_id, CharacterId character_id) const;

  // [owning persistence/game thread] Transactionally writes the character's
  // OOCAMP01 progress record.
  // - When expected_revision is empty, the record must not already exist
  //   (MustBeAbsent); an existing record fails with RevisionConflict.
  // - When expected_revision holds a value, the record must exist at that
  //   exact SaveDatabase revision (ExactRevision); any mismatch fails with
  //   RevisionConflict.
  [[nodiscard]]
  std::expected<CampaignProgressSnapshot, CampaignProgressError>
  Save(ProfileId profile_id, CharacterId character_id,
       CampaignProgress progress,
       std::optional<std::uint64_t> expected_revision = std::nullopt);

private:
  persistence::SaveDatabase *database_;
};
} // namespace omega::profiles
