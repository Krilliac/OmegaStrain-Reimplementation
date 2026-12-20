#include "omega/profiles/campaign_progress.h"

#include "omega/persistence/save_database.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace omega::profiles {
namespace {
using persistence::SaveDatabase;
using persistence::SaveDatabaseConfig;
using persistence::SaveDatabaseError;
using persistence::SaveDatabaseErrorCode;
using persistence::SaveMutation;
using persistence::SaveRecord;
using persistence::SaveWriteCondition;

constexpr std::string_view kProfilesPrefix = "profiles/";
constexpr std::string_view kCharactersSegment = "/characters/";
constexpr std::string_view kCampaignProgressSuffix = "/campaign_progress";

// OOCAMP01 (8 bytes)
constexpr std::array<std::byte, 8U> kRecordMagic{
    std::byte{0x4f}, std::byte{0x4f}, std::byte{0x43}, std::byte{0x41},
    std::byte{0x4d}, std::byte{0x50}, std::byte{0x30}, std::byte{0x31},
};

constexpr std::size_t kRecordHeaderBytes = 24U;
constexpr std::size_t kMissionEntryBytes = 16U;

[[nodiscard]] CampaignProgressError
MakeError(const CampaignProgressErrorCode code, std::string message) {
  return {.code = code, .message = std::move(message)};
}

[[nodiscard]] CampaignProgressError
MakeStorageError(const std::string_view operation,
                 const SaveDatabaseError &error) {
  std::string message(operation);
  message += ": ";
  message += error.message;
  return MakeError(CampaignProgressErrorCode::StorageFailure,
                   std::move(message));
}

[[nodiscard]] CampaignProgressError OutOfMemoryError() {
  return MakeError(CampaignProgressErrorCode::ResourceExhausted,
                   "campaign progress allocation failed");
}

[[nodiscard]] CampaignProgressError
MapParentCharacterError(const CharacterCatalogError &error) {
  CampaignProgressErrorCode code = CampaignProgressErrorCode::StorageFailure;
  switch (error.code) {
  case CharacterCatalogErrorCode::InvalidMetadata:
    code = CampaignProgressErrorCode::InvalidProgress;
    break;
  case CharacterCatalogErrorCode::AlreadyExists:
  case CharacterCatalogErrorCode::RevisionConflict:
    code = CampaignProgressErrorCode::RevisionConflict;
    break;
  case CharacterCatalogErrorCode::NotFound:
    code = CampaignProgressErrorCode::NotFound;
    break;
  case CharacterCatalogErrorCode::CorruptMetadata:
    code = CampaignProgressErrorCode::CorruptRecord;
    break;
  case CharacterCatalogErrorCode::UnsupportedMetadata:
    code = CampaignProgressErrorCode::UnsupportedVersion;
    break;
  case CharacterCatalogErrorCode::StorageFailure:
    code = CampaignProgressErrorCode::StorageFailure;
    break;
  case CharacterCatalogErrorCode::ResourceExhausted:
    code = CampaignProgressErrorCode::ResourceExhausted;
    break;
  }
  std::string message("parent character validation failed: ");
  message += error.message;
  return MakeError(code, std::move(message));
}

[[nodiscard]] std::expected<void, CampaignProgressError>
RequireParentCharacter(SaveDatabase &database, const ProfileId profile_id,
                       const CharacterId character_id) {
  CharacterCatalog characters(database);
  auto parent = characters.Read(profile_id, character_id);
  if (!parent) {
    return std::unexpected(MapParentCharacterError(parent.error()));
  }
  if (!*parent) {
    return std::unexpected(MakeError(CampaignProgressErrorCode::NotFound,
                                     "parent character does not exist"));
  }
  return {};
}

[[nodiscard]] std::expected<void, CampaignProgressError>
RequireKeyCapacity(const SaveDatabase &database) {
  const SaveDatabaseConfig *cfg = database.config();
  if (cfg == nullptr) {
    return std::unexpected(MakeError(CampaignProgressErrorCode::StorageFailure,
                                     "save database is not open"));
  }
  if (cfg->limits.max_key_bytes < kCampaignProgressKeyBytes) {
    return std::unexpected(MakeError(
        CampaignProgressErrorCode::StorageFailure,
        "save database max_key_bytes is smaller than the 103-byte "
        "campaign_progress key; configure limits.max_key_bytes >= 128"));
  }
  return {};
}

void AppendU16(std::vector<std::byte> &bytes, const std::uint16_t value) {
  bytes.push_back(static_cast<std::byte>(value & 0xffU));
  bytes.push_back(static_cast<std::byte>((value >> 8U) & 0xffU));
}

void AppendU32(std::vector<std::byte> &bytes, const std::uint32_t value) {
  for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
    bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffU));
  }
}

void AppendU64(std::vector<std::byte> &bytes, const std::uint64_t value) {
  for (std::uint32_t shift = 0U; shift < 64U; shift += 8U) {
    bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffU));
  }
}

[[nodiscard]] std::uint16_t LoadU16(const std::span<const std::byte> bytes,
                                    const std::size_t offset) noexcept {
  return static_cast<std::uint16_t>(
      std::to_integer<std::uint8_t>(bytes[offset]) |
      (static_cast<std::uint16_t>(
           std::to_integer<std::uint8_t>(bytes[offset + 1U]))
       << 8U));
}

[[nodiscard]] std::uint32_t LoadU32(const std::span<const std::byte> bytes,
                                    const std::size_t offset) noexcept {
  std::uint32_t value = 0U;
  for (std::uint32_t index = 0U; index < 4U; ++index) {
    value |= static_cast<std::uint32_t>(
                 std::to_integer<std::uint8_t>(bytes[offset + index]))
             << (index * 8U);
  }
  return value;
}

[[nodiscard]] std::uint64_t LoadU64(const std::span<const std::byte> bytes,
                                    const std::size_t offset) noexcept {
  std::uint64_t value = 0U;
  for (std::uint32_t index = 0U; index < 8U; ++index) {
    value |= static_cast<std::uint64_t>(
                 std::to_integer<std::uint8_t>(bytes[offset + index]))
             << (index * 8U);
  }
  return value;
}

[[nodiscard]] std::expected<CampaignProgress, CampaignProgressError>
ValidateAndCanonicalize(CampaignProgress progress) {
  if (progress.updated_unix_milliseconds >
      kCharacterTimestampMaxUnixMilliseconds) {
    return std::unexpected(
        MakeError(CampaignProgressErrorCode::InvalidProgress,
                  "campaign progress timestamp exceeds supported UTC range"));
  }
  if (progress.missions.size() > kCampaignProgressMaxMissions) {
    return std::unexpected(
        MakeError(CampaignProgressErrorCode::InvalidProgress,
                  "campaign progress mission count exceeds 64-mission ceiling"));
  }
  for (const MissionProgressRecord &record : progress.missions) {
    if (record.mission_slot >= kCampaignProgressMaxMissions) {
      return std::unexpected(
          MakeError(CampaignProgressErrorCode::InvalidProgress,
                    "mission_slot is out of bounds (must be < 64)"));
    }
    if (!IsValidMissionProgressStatus(record.status)) {
      return std::unexpected(
          MakeError(CampaignProgressErrorCode::InvalidProgress,
                    "mission status is outside the supported enum range"));
    }
  }

  std::sort(progress.missions.begin(), progress.missions.end(),
            [](const MissionProgressRecord &lhs,
               const MissionProgressRecord &rhs) {
              return lhs.mission_slot < rhs.mission_slot;
            });

  for (std::size_t i = 1U; i < progress.missions.size(); ++i) {
    if (progress.missions[i - 1U].mission_slot ==
        progress.missions[i].mission_slot) {
      return std::unexpected(
          MakeError(CampaignProgressErrorCode::InvalidProgress,
                    "duplicate mission_slot in campaign progress"));
    }
  }

  return progress;
}

[[nodiscard]] std::vector<std::byte>
EncodeProgress(const CampaignProgress &progress) {
  std::vector<std::byte> bytes;
  bytes.reserve(kRecordHeaderBytes +
                progress.missions.size() * kMissionEntryBytes);
  bytes.insert(bytes.end(), kRecordMagic.begin(), kRecordMagic.end());
  AppendU32(bytes, kCampaignProgressSchemaVersion);
  AppendU16(bytes, static_cast<std::uint16_t>(progress.missions.size()));
  AppendU16(bytes, 0U); // reserved
  AppendU64(bytes, progress.updated_unix_milliseconds);

  for (const MissionProgressRecord &record : progress.missions) {
    AppendU16(bytes, record.mission_slot);
    bytes.push_back(static_cast<std::byte>(record.status));
    bytes.push_back(std::byte{0x00}); // reserved
    AppendU32(bytes, record.best_score);
    AppendU32(bytes, record.best_time_milliseconds);
    AppendU32(bytes, record.checkpoint_mask);
  }
  return bytes;
}

[[nodiscard]] std::expected<CampaignProgress, CampaignProgressError>
DecodeProgress(const SaveRecord &record) {
  if (record.schema_version != kCampaignProgressSchemaVersion) {
    return std::unexpected(
        MakeError(CampaignProgressErrorCode::UnsupportedVersion,
                  "unsupported campaign_progress database schema version"));
  }

  const std::span<const std::byte> bytes(record.value);
  if (bytes.size() < kRecordHeaderBytes) {
    return std::unexpected(MakeError(CampaignProgressErrorCode::CorruptRecord,
                                     "campaign_progress record is truncated"));
  }

  if (!std::equal(kRecordMagic.begin(), kRecordMagic.end(), bytes.begin())) {
    return std::unexpected(
        MakeError(CampaignProgressErrorCode::CorruptRecord,
                  "campaign_progress record has invalid OOCAMP01 magic"));
  }

  const std::uint32_t payload_version = LoadU32(bytes, 8U);
  if (payload_version != kCampaignProgressSchemaVersion) {
    return std::unexpected(
        MakeError(CampaignProgressErrorCode::UnsupportedVersion,
                  "unsupported OOCAMP01 payload schema version"));
  }

  const std::uint16_t mission_count = LoadU16(bytes, 12U);
  const std::uint16_t header_reserved = LoadU16(bytes, 14U);
  if (header_reserved != 0U) {
    return std::unexpected(
        MakeError(CampaignProgressErrorCode::CorruptRecord,
                  "campaign_progress header has non-zero reserved bytes"));
  }
  if (mission_count > kCampaignProgressMaxMissions) {
    return std::unexpected(
        MakeError(CampaignProgressErrorCode::CorruptRecord,
                  "campaign_progress mission_count exceeds 64-mission ceiling"));
  }

  const std::size_t expected_bytes =
      kRecordHeaderBytes +
      static_cast<std::size_t>(mission_count) * kMissionEntryBytes;
  if (bytes.size() != expected_bytes) {
    return std::unexpected(MakeError(
        CampaignProgressErrorCode::CorruptRecord,
        "campaign_progress byte size does not match declared mission_count"));
  }

  const std::uint64_t updated_ms = LoadU64(bytes, 16U);
  if (updated_ms > kCharacterTimestampMaxUnixMilliseconds) {
    return std::unexpected(MakeError(
        CampaignProgressErrorCode::CorruptRecord,
        "campaign_progress timestamp exceeds supported UTC millisecond range"));
  }

  CampaignProgress decoded;
  decoded.updated_unix_milliseconds = updated_ms;
  decoded.missions.reserve(mission_count);

  std::optional<std::uint16_t> previous_slot;
  for (std::uint16_t i = 0U; i < mission_count; ++i) {
    const std::size_t entry_offset =
        kRecordHeaderBytes + static_cast<std::size_t>(i) * kMissionEntryBytes;
    const std::uint16_t slot = LoadU16(bytes, entry_offset);
    const std::uint8_t raw_status =
        std::to_integer<std::uint8_t>(bytes[entry_offset + 2U]);
    const std::uint8_t entry_reserved =
        std::to_integer<std::uint8_t>(bytes[entry_offset + 3U]);
    if (entry_reserved != 0U) {
      return std::unexpected(
          MakeError(CampaignProgressErrorCode::CorruptRecord,
                    "campaign_progress entry has non-zero reserved byte"));
    }
    if (slot >= kCampaignProgressMaxMissions) {
      return std::unexpected(
          MakeError(CampaignProgressErrorCode::CorruptRecord,
                    "campaign_progress entry mission_slot out of bounds"));
    }
    if (previous_slot.has_value() && slot <= *previous_slot) {
      return std::unexpected(MakeError(
          CampaignProgressErrorCode::CorruptRecord,
          "campaign_progress mission slots are duplicated or unsorted"));
    }
    previous_slot = slot;

    const auto status = static_cast<MissionProgressStatus>(raw_status);
    if (!IsValidMissionProgressStatus(status)) {
      return std::unexpected(
          MakeError(CampaignProgressErrorCode::CorruptRecord,
                    "campaign_progress entry has invalid status value"));
    }

    decoded.missions.push_back(MissionProgressRecord{
        .mission_slot = slot,
        .status = status,
        .best_score = LoadU32(bytes, entry_offset + 4U),
        .best_time_milliseconds = LoadU32(bytes, entry_offset + 8U),
        .checkpoint_mask = LoadU32(bytes, entry_offset + 12U),
    });
  }

  return decoded;
}

[[nodiscard]] std::optional<std::uint16_t>
ParseCanonicalMissionSlotId(const std::string_view id) noexcept {
  if (id.empty()) {
    return std::nullopt;
  }
  std::string_view digits = id;
  if (digits.starts_with("mission_")) {
    digits.remove_prefix(8U);
  } else if (digits.starts_with("slot_")) {
    digits.remove_prefix(5U);
  }
  if (digits.empty() || digits.size() > 2U) {
    return std::nullopt;
  }
  if (digits.size() == 2U && digits[0] == '0') {
    return std::nullopt;
  }
  for (const char ch : digits) {
    if (ch < '0' || ch > '9') {
      return std::nullopt;
    }
  }
  std::uint16_t slot = 0U;
  const char *const begin = digits.data();
  const char *const end = digits.data() + digits.size();
  const auto [ptr, ec] = std::from_chars(begin, end, slot);
  if (ec != std::errc{} || ptr != end || slot >= kCampaignProgressMaxMissions) {
    return std::nullopt;
  }
  return slot;
}

[[nodiscard]] std::optional<std::uint16_t>
ResolveRosterMissionSlot(const std::string_view id,
                         const std::span<const std::string_view> roster) noexcept {
  if (id.empty() || roster.empty() ||
      roster.size() > kCampaignProgressMaxMissions) {
    return std::nullopt;
  }
  std::optional<std::uint16_t> matched;
  for (std::size_t i = 0U; i < roster.size(); ++i) {
    if (roster[i].empty()) {
      return std::nullopt;
    }
    if (roster[i] == id) {
      if (matched.has_value()) {
        return std::nullopt;
      }
      matched = static_cast<std::uint16_t>(i);
    }
  }
  return matched;
}

[[nodiscard]] const MissionProgressRecord *
FindValidMissionRecord(const CampaignProgressState &progress,
                       const std::uint16_t mission_slot) noexcept {
  if (mission_slot >= kCampaignProgressMaxMissions) {
    return nullptr;
  }
  for (const MissionProgressRecord &record : progress.missions) {
    if (record.mission_slot == mission_slot &&
        IsValidMissionProgressStatus(record.status)) {
      return &record;
    }
  }
  return nullptr;
}
} // namespace

CampaignSummary
ComputeCampaignSummary(const CampaignProgressState &progress) noexcept {
  CampaignSummary summary{};
  std::uint64_t seen_slots = 0ULL;
  for (const MissionProgressRecord &record : progress.missions) {
    if (record.mission_slot >= kCampaignProgressMaxMissions ||
        !IsValidMissionProgressStatus(record.status)) {
      continue;
    }
    const std::uint64_t slot_bit = std::uint64_t{1U} << record.mission_slot;
    if ((seen_slots & slot_bit) != 0ULL) {
      continue;
    }
    seen_slots |= slot_bit;

    ++summary.total_missions_recorded;
    switch (record.status) {
    case MissionProgressStatus::Locked:
      break;
    case MissionProgressStatus::Unlocked:
      ++summary.unlocked_missions;
      break;
    case MissionProgressStatus::Completed:
      ++summary.completed_missions;
      break;
    }

    const std::uint32_t bit_count =
        static_cast<std::uint32_t>(std::popcount(record.checkpoint_mask));
    summary.total_checkpoints_reached += bit_count;
    summary.total_objectives_completed += bit_count;
    summary.total_best_score += static_cast<std::uint64_t>(record.best_score);
    summary.total_play_milliseconds +=
        static_cast<std::uint64_t>(record.best_time_milliseconds);
  }
  summary.total_play_seconds = summary.total_play_milliseconds / 1000ULL;
  return summary;
}

bool IsMissionSlotUnlocked(
    const CampaignProgressState &progress, const std::uint16_t mission_slot,
    const std::span<const std::uint16_t> required_prereq_slots) noexcept {
  if (mission_slot >= kCampaignProgressMaxMissions) {
    return false;
  }

  // Validate all prerequisites up front (reject out-of-range or self-prereq).
  for (const std::uint16_t prereq_slot : required_prereq_slots) {
    if (prereq_slot >= kCampaignProgressMaxMissions ||
        prereq_slot == mission_slot) {
      return false;
    }
  }

  const MissionProgressRecord *const target =
      FindValidMissionRecord(progress, mission_slot);
  if (target != nullptr && (target->status == MissionProgressStatus::Unlocked ||
                            target->status == MissionProgressStatus::Completed)) {
    return true;
  }

  for (const std::uint16_t prereq_slot : required_prereq_slots) {
    const MissionProgressRecord *const prereq =
        FindValidMissionRecord(progress, prereq_slot);
    if (prereq == nullptr ||
        prereq->status != MissionProgressStatus::Completed) {
      return false;
    }
  }
  return true;
}

bool IsMissionUnlocked(
    const CampaignProgressState &progress, const std::string_view mission_id,
    const std::span<const std::string_view> required_prereq_ids) noexcept {
  const auto target_slot = ParseCanonicalMissionSlotId(mission_id);
  if (!target_slot.has_value()) {
    return false;
  }

  std::array<std::uint16_t, kCampaignProgressMaxMissions> prereq_slots{};
  if (required_prereq_ids.size() > prereq_slots.size()) {
    return false;
  }
  for (std::size_t i = 0U; i < required_prereq_ids.size(); ++i) {
    const auto slot = ParseCanonicalMissionSlotId(required_prereq_ids[i]);
    if (!slot.has_value()) {
      return false;
    }
    prereq_slots[i] = *slot;
  }
  return IsMissionSlotUnlocked(
      progress, *target_slot,
      std::span<const std::uint16_t>(prereq_slots.data(),
                                     required_prereq_ids.size()));
}

bool IsMissionUnlocked(
    const CampaignProgressState &progress, const std::string_view mission_id,
    const std::span<const std::string_view> required_prereq_ids,
    const std::span<const std::string_view> mission_roster) noexcept {
  // Reject duplicate entries anywhere in the caller roster.
  if (mission_roster.empty() ||
      mission_roster.size() > kCampaignProgressMaxMissions) {
    return false;
  }
  for (std::size_t i = 0U; i < mission_roster.size(); ++i) {
    if (mission_roster[i].empty()) {
      return false;
    }
    for (std::size_t j = i + 1U; j < mission_roster.size(); ++j) {
      if (mission_roster[i] == mission_roster[j]) {
        return false;
      }
    }
  }

  const auto target_slot = ResolveRosterMissionSlot(mission_id, mission_roster);
  if (!target_slot.has_value()) {
    return false;
  }

  std::array<std::uint16_t, kCampaignProgressMaxMissions> prereq_slots{};
  if (required_prereq_ids.size() > prereq_slots.size()) {
    return false;
  }
  for (std::size_t i = 0U; i < required_prereq_ids.size(); ++i) {
    const auto slot =
        ResolveRosterMissionSlot(required_prereq_ids[i], mission_roster);
    if (!slot.has_value()) {
      return false;
    }
    prereq_slots[i] = *slot;
  }
  return IsMissionSlotUnlocked(
      progress, *target_slot,
      std::span<const std::uint16_t>(prereq_slots.data(),
                                     required_prereq_ids.size()));
}

std::string FormatCampaignBriefLine(const CampaignProgressState &progress) {
  const CampaignSummary summary = ComputeCampaignSummary(progress);
  std::string line;
  line.reserve(64U);
  line += "CAMPAIGN ";
  line += std::to_string(summary.completed_missions);
  line += '/';
  line += std::to_string(summary.total_missions_recorded);
  line += " DONE  OBJ ";
  line += std::to_string(summary.total_objectives_completed);
  line += "  CHK ";
  line += std::to_string(summary.total_checkpoints_reached);
  line += "  TIME ";
  line += std::to_string(summary.total_play_seconds);
  line += 's';
  return line;
}

CampaignAgencyRankInfo
ComputeCampaignAgencyRank(const CampaignSummary &summary,
                          const std::uint32_t total_campaign_missions) noexcept {
  const std::uint32_t capped_total =
      total_campaign_missions > 0U ? total_campaign_missions : 18U;
  const std::uint32_t completed =
      std::min(summary.completed_missions, capped_total);

  std::uint32_t tier = 1U;
  std::string_view code = "R1";
  std::string_view title = "FIELD TRAINEE";
  if (completed >= capped_total) {
    tier = 8U;
    code = "R8";
    title = "DIRECTOR";
  } else if (completed >= 15U) {
    tier = 7U;
    code = "R7";
    title = "SECTION CHIEF";
  } else if (completed >= 12U) {
    tier = 6U;
    code = "R6";
    title = "LEAD OPERATIVE";
  } else if (completed >= 9U) {
    tier = 5U;
    code = "R5";
    title = "SPECIALIST";
  } else if (completed >= 6U) {
    tier = 4U;
    code = "R4";
    title = "SENIOR AGENT";
  } else if (completed >= 3U) {
    tier = 3U;
    code = "R3";
    title = "FIELD AGENT";
  } else if (completed >= 1U) {
    tier = 2U;
    code = "R2";
    title = "JUNIOR AGENT";
  }

  return CampaignAgencyRankInfo{
      .rank_tier = tier,
      .completed_missions = completed,
      .total_campaign_missions = capped_total,
      .total_best_score = summary.total_best_score,
      .total_best_time_ms = summary.total_play_milliseconds,
      .rank_code = code,
      .rank_title = title,
  };
}

AgencyRankLadderEntry
GetAgencyRankLadderEntry(const std::uint32_t tier,
                         const std::uint32_t total_campaign_missions) noexcept {
  struct BaseAgencyRankSpec {
    std::uint32_t rank_tier;
    std::uint32_t base_min_completed;
    std::string_view code;
    std::string_view title;
  };
  static constexpr std::array<BaseAgencyRankSpec, kAgencyRankTierCount> kSpecs{{
      {1U, 0U, "R1", "FIELD TRAINEE"},
      {2U, 1U, "R2", "JUNIOR AGENT"},
      {3U, 3U, "R3", "FIELD AGENT"},
      {4U, 6U, "R4", "SENIOR AGENT"},
      {5U, 9U, "R5", "SPECIALIST"},
      {6U, 12U, "R6", "LEAD OPERATIVE"},
      {7U, 15U, "R7", "SECTION CHIEF"},
      {8U, 18U, "R8", "DIRECTOR"},
  }};

  const std::uint32_t capped_total =
      total_campaign_missions > 0U ? total_campaign_missions : 18U;
  const std::uint32_t clamped_tier =
      std::clamp(tier, 1U, kAgencyRankTierCount);
  const BaseAgencyRankSpec &spec = kSpecs[clamped_tier - 1U];
  const std::uint32_t min_completed =
      (clamped_tier == kAgencyRankTierCount)
          ? capped_total
          : std::min(spec.base_min_completed, capped_total);
  return AgencyRankLadderEntry{
      .tier = spec.rank_tier,
      .min_completed_missions = min_completed,
      .rank_code = spec.code,
      .rank_title = spec.title,
  };
}

std::string
FormatAgencyRankLadderRow(const std::uint32_t tier,
                          const std::uint32_t current_rank_tier,
                          const std::uint32_t total_campaign_missions) {
  const AgencyRankLadderEntry entry =
      GetAgencyRankLadderEntry(tier, total_campaign_missions);
  std::string out;
  out.reserve(40U);
  out += entry.rank_code;
  out.push_back(' ');
  out += entry.rank_title;
  out += " (";
  out += std::to_string(entry.min_completed_missions);
  if (entry.min_completed_missions > 0U) {
    out.push_back('+');
  }
  out.push_back(')');
  if (current_rank_tier == entry.tier) {
    out += " [CURRENT]";
  }
  return out;
}

std::string FormatCampaignBestTime(const std::uint64_t total_best_time_ms) {
  if (total_best_time_ms == 0ULL) {
    return "--:--";
  }
  const std::uint64_t total_seconds = total_best_time_ms / 1000ULL;
  const std::uint64_t hours = total_seconds / 3600ULL;
  const std::uint64_t minutes = (total_seconds % 3600ULL) / 60ULL;
  const std::uint64_t seconds = total_seconds % 60ULL;
  auto push_two = [](std::string &out, const std::uint64_t value) {
    out.push_back(static_cast<char>('0' + (value / 10ULL) % 10ULL));
    out.push_back(static_cast<char>('0' + (value % 10ULL)));
  };
  std::string out;
  out.reserve(12U);
  if (hours > 0ULL) {
    out += std::to_string(hours);
    out.push_back(':');
  }
  push_two(out, minutes);
  out.push_back(':');
  push_two(out, seconds);
  return out;
}

std::string FormatCampaignStatsLine(const CampaignSummary &summary,
                                    const std::uint32_t total_campaign_missions) {
  const CampaignAgencyRankInfo rank =
      ComputeCampaignAgencyRank(summary, total_campaign_missions);
  std::string out;
  out.reserve(48U);
  if (rank.completed_missions < 10U) {
    out.push_back('0');
  }
  out += std::to_string(rank.completed_missions);
  out.push_back('/');
  if (rank.total_campaign_missions < 10U) {
    out.push_back('0');
  }
  out += std::to_string(rank.total_campaign_missions);
  out += " CLEARED  BEST ";
  out += FormatCampaignBestTime(rank.total_best_time_ms);
  out += "  SCORE ";
  out += std::to_string(rank.total_best_score);
  return out;
}

AgencyMedalSummary EvaluateAgencyMedals(
    const CampaignSummary &summary,
    const std::uint32_t total_campaign_missions,
    const std::uint32_t session_shots_fired,
    const std::uint32_t session_shots_hit,
    const std::uint32_t session_damage_taken,
    const std::uint32_t session_completed_objectives,
    const std::uint32_t session_bonus_completed) noexcept {
  const std::uint32_t completed =
      (total_campaign_missions > 0U)
          ? std::min(summary.completed_missions, total_campaign_missions)
          : summary.completed_missions;
  std::uint32_t mask = 0U;
  if (completed >= 1U) {
    mask |= static_cast<std::uint32_t>(AgencyMedalBit::FirstDeployment);
  }
  if (completed >= 5U) {
    mask |= static_cast<std::uint32_t>(AgencyMedalBit::FieldVeteran);
  }
  if (completed >= 12U) {
    mask |= static_cast<std::uint32_t>(AgencyMedalBit::SeniorOperative);
  }
  if (total_campaign_missions > 0U && completed >= total_campaign_missions) {
    mask |= static_cast<std::uint32_t>(AgencyMedalBit::CampaignClear);
  }
  if (session_shots_fired >= 5U &&
      static_cast<std::uint64_t>(session_shots_hit) * 100ULL >=
          static_cast<std::uint64_t>(session_shots_fired) * 60ULL) {
    mask |= static_cast<std::uint32_t>(AgencyMedalBit::Sharpshooter);
  }
  if (session_bonus_completed > 0U ||
      (session_completed_objectives > 0U && session_damage_taken == 0U)) {
    mask |= static_cast<std::uint32_t>(AgencyMedalBit::GhostProtocol);
  }

  return AgencyMedalSummary{
      .earned_mask = mask,
      .earned_count = static_cast<std::uint32_t>(std::popcount(mask)),
      .total_count = kAgencyMedalCount,
  };
}

std::string_view AgencyMedalDisplayName(const AgencyMedalBit bit) noexcept {
  switch (bit) {
  case AgencyMedalBit::FirstDeployment:
    return "FIRST DEPLOY";
  case AgencyMedalBit::FieldVeteran:
    return "FIELD VETERAN";
  case AgencyMedalBit::SeniorOperative:
    return "SENIOR AGENT";
  case AgencyMedalBit::CampaignClear:
    return "CAMPAIGN CLEAR";
  case AgencyMedalBit::Sharpshooter:
    return "SHARPSHOOTER";
  case AgencyMedalBit::GhostProtocol:
    return "GHOST PROTOCOL";
  }
  return "UNKNOWN";
}

std::string FormatAgencyMedalsSummaryLine(const AgencyMedalSummary &medals) {
  constexpr std::array<AgencyMedalBit, kAgencyMedalCount> kOrderedBits{{
      AgencyMedalBit::FirstDeployment,
      AgencyMedalBit::FieldVeteran,
      AgencyMedalBit::SeniorOperative,
      AgencyMedalBit::CampaignClear,
      AgencyMedalBit::Sharpshooter,
      AgencyMedalBit::GhostProtocol,
  }};

  std::string names;
  std::uint32_t count = 0U;
  for (const AgencyMedalBit bit : kOrderedBits) {
    if (medals.Has(bit)) {
      if (count > 0U) {
        names += ", ";
      }
      names += AgencyMedalDisplayName(bit);
      ++count;
    }
  }

  const std::uint32_t total =
      medals.total_count > 0U ? medals.total_count : kAgencyMedalCount;
  std::string out;
  out.reserve(32U + names.size());
  out += "MEDALS: ";
  out += std::to_string(count);
  out.push_back('/');
  out += std::to_string(total);
  out += "  [";
  out += (count > 0U ? std::string_view(names) : std::string_view("NONE EARNED"));
  out.push_back(']');
  return out;
}

char EvaluateMissionParRating(const std::uint32_t elapsed_ms,
                              const std::uint32_t par_ms,
                              const std::uint32_t damage_taken) noexcept {
  if (elapsed_ms == 0U || par_ms == 0U) {
    return 'C';
  }
  const std::uint64_t elapsed = static_cast<std::uint64_t>(elapsed_ms);
  const std::uint64_t par = static_cast<std::uint64_t>(par_ms);
  if (elapsed <= par && damage_taken == 0U) {
    return 'S';
  }
  if (elapsed <= par ||
      (elapsed * 100ULL <= par * 125ULL && damage_taken <= 25U)) {
    return 'A';
  }
  if (elapsed * 100ULL <= par * 160ULL) {
    return 'B';
  }
  return 'C';
}

std::string FormatMissionParDelta(const std::uint32_t elapsed_ms,
                                  const std::uint32_t par_ms) {
  if (elapsed_ms == 0U || par_ms == 0U) {
    return "--:--";
  }
  const bool under_or_equal = (elapsed_ms <= par_ms);
  const std::uint32_t diff_ms =
      under_or_equal ? (par_ms - elapsed_ms) : (elapsed_ms - par_ms);
  const std::uint32_t total_seconds = diff_ms / 1000U;
  const std::uint32_t minutes = total_seconds / 60U;
  const std::uint32_t seconds = total_seconds % 60U;

  std::string out;
  out.reserve(12U);
  out.push_back(under_or_equal ? '-' : '+');
  out += std::to_string(minutes);
  out.push_back(':');
  out.push_back(static_cast<char>('0' + (seconds / 10U) % 10U));
  out.push_back(static_cast<char>('0' + (seconds % 10U)));
  return out;
}

std::string_view
MissionProgressStatusName(const MissionProgressStatus status) noexcept {
  switch (status) {
  case MissionProgressStatus::Locked:
    return "locked";
  case MissionProgressStatus::Unlocked:
    return "unlocked";
  case MissionProgressStatus::Completed:
    return "completed";
  }
  return "unknown";
}

std::string_view
CampaignProgressErrorCodeName(const CampaignProgressErrorCode code) noexcept {
  switch (code) {
  case CampaignProgressErrorCode::InvalidProgress:
    return "invalid_progress";
  case CampaignProgressErrorCode::NotFound:
    return "not_found";
  case CampaignProgressErrorCode::RevisionConflict:
    return "revision_conflict";
  case CampaignProgressErrorCode::CorruptRecord:
    return "corrupt_record";
  case CampaignProgressErrorCode::UnsupportedVersion:
    return "unsupported_version";
  case CampaignProgressErrorCode::StorageFailure:
    return "storage_failure";
  case CampaignProgressErrorCode::ResourceExhausted:
    return "resource_exhausted";
  }
  return "unknown";
}

std::string MakeCampaignProgressKey(const ProfileId profile_id,
                                    const CharacterId character_id) {
  std::string key;
  key.reserve(kCampaignProgressKeyBytes);
  key += kProfilesPrefix;
  key += profile_id.ToString();
  key += kCharactersSegment;
  key += character_id.ToString();
  key += kCampaignProgressSuffix;
  return key;
}

CampaignProgressStore::CampaignProgressStore(SaveDatabase &database) noexcept
    : database_(&database) {}

std::expected<std::optional<CampaignProgressSnapshot>, CampaignProgressError>
CampaignProgressStore::Load(const ProfileId profile_id,
                            const CharacterId character_id) const {
  try {
    if (auto cap = RequireKeyCapacity(*database_); !cap) {
      return std::unexpected(cap.error());
    }
    if (auto parent = RequireParentCharacter(*database_, profile_id, character_id);
        !parent) {
      return std::unexpected(parent.error());
    }

    const std::string key = MakeCampaignProgressKey(profile_id, character_id);
    auto record = database_->Read(key);
    if (!record) {
      return std::unexpected(
          MakeStorageError("read campaign progress failed", record.error()));
    }
    if (!*record) {
      return std::optional<CampaignProgressSnapshot>{};
    }

    auto decoded = DecodeProgress(**record);
    if (!decoded) {
      return std::unexpected(decoded.error());
    }
    return std::optional<CampaignProgressSnapshot>{CampaignProgressSnapshot{
        .profile_id = profile_id,
        .character_id = character_id,
        .progress = std::move(*decoded),
        .revision = (*record)->revision,
    }};
  } catch (const std::bad_alloc &) {
    return std::unexpected(OutOfMemoryError());
  }
}

std::expected<CampaignProgressSnapshot, CampaignProgressError>
CampaignProgressStore::Save(
    const ProfileId profile_id, const CharacterId character_id,
    CampaignProgress progress,
    const std::optional<std::uint64_t> expected_revision) {
  try {
    if (auto cap = RequireKeyCapacity(*database_); !cap) {
      return std::unexpected(cap.error());
    }
    if (auto parent = RequireParentCharacter(*database_, profile_id, character_id);
        !parent) {
      return std::unexpected(parent.error());
    }

    auto canonical = ValidateAndCanonicalize(std::move(progress));
    if (!canonical) {
      return std::unexpected(canonical.error());
    }

    const SaveWriteCondition condition =
        expected_revision.has_value()
            ? SaveWriteCondition::ExactRevision(*expected_revision)
            : SaveWriteCondition::MustBeAbsent();

    const std::string key = MakeCampaignProgressKey(profile_id, character_id);
    const std::array<SaveMutation, 1U> mutations{
        SaveMutation::Put(key, kCampaignProgressSchemaVersion,
                          EncodeProgress(*canonical), condition),
    };

    auto committed = database_->Commit(mutations);
    if (!committed) {
      if (committed.error().code == SaveDatabaseErrorCode::PreconditionFailed) {
        return std::unexpected(MakeError(
            CampaignProgressErrorCode::RevisionConflict,
            expected_revision.has_value()
                ? "campaign_progress revision mismatch or record absent"
                : "campaign_progress record already exists"));
      }
      return std::unexpected(
          MakeStorageError("commit campaign progress failed", committed.error()));
    }

    return CampaignProgressSnapshot{
        .profile_id = profile_id,
        .character_id = character_id,
        .progress = std::move(*canonical),
        .revision = *committed,
    };
  } catch (const std::bad_alloc &) {
    return std::unexpected(OutOfMemoryError());
  }
}
} // namespace omega::profiles
