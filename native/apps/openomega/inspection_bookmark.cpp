#include "inspection_bookmark.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace omega::app {
namespace {
constexpr std::uint32_t kSchema = 1U;
constexpr std::size_t kPayloadBytes = 40U;
constexpr std::size_t kChecksumOffset = 36U;
constexpr std::array<std::byte, 4> kMagic{
    std::byte{'O'}, std::byte{'O'}, std::byte{'B'}, std::byte{'M'}};
static_assert(sizeof(float) == sizeof(std::uint32_t) &&
              std::numeric_limits<float>::is_iec559 &&
              std::numeric_limits<float>::digits == 24 &&
              std::numeric_limits<float>::max_exponent == 128);

// All helpers are stateless/reentrant with call-local value storage. Span,
// level, record and pose parameters are borrowed read-only; no allocation
// occurs except in MakeKey. Byte accesses follow a checked fixed-size layout.
[[nodiscard]] bool ValidLevel(const std::string_view level) noexcept {
  return !level.empty() && level.size() <= 8U &&
         std::all_of(level.begin(), level.end(), [](const char value) {
           return (value >= 'A' && value <= 'Z') ||
                  (value >= '0' && value <= '9');
         });
}

[[nodiscard]] bool ValidPose(const runtime::FreeFlyPose& pose) noexcept {
  const auto bounded = [](const float value, const float limit) noexcept {
    return std::isfinite(value) && std::abs(value) <= limit;
  };
  return bounded(pose.position.x, 1'000'000.0F) &&
         bounded(pose.position.y, 1'000'000.0F) &&
         bounded(pose.position.z, 1'000'000.0F) &&
         bounded(pose.yaw, std::numbers::pi_v<float>) &&
         bounded(pose.pitch, 1.55F);
}

[[nodiscard]] std::string MakeKey(const std::string_view level) {
  std::string key = "viewer/bookmarks/";
  for (const char value : level)
    key.push_back(value >= 'A' && value <= 'Z'
                      ? static_cast<char>(value + ('a' - 'A')) : value);
  return key;
}

void StoreU32(const std::span<std::byte> bytes, const std::size_t offset,
              const std::uint32_t value) noexcept {
  for (std::size_t i = 0U; i < 4U; ++i)
    bytes[offset + i] = static_cast<std::byte>((value >> (i * 8U)) & 0xFFU);
}

[[nodiscard]] std::uint32_t LoadU32(const std::span<const std::byte> bytes,
                                    const std::size_t offset) noexcept {
  std::uint32_t value = 0U;
  for (std::size_t i = 0U; i < 4U; ++i)
    value |= std::to_integer<std::uint32_t>(bytes[offset + i]) << (i * 8U);
  return value;
}

[[nodiscard]] std::uint32_t Checksum(const std::span<const std::byte> bytes) noexcept {
  std::uint32_t crc = 0xFFFFFFFFU;
  for (const std::byte value : bytes) {
    crc ^= std::to_integer<std::uint32_t>(value);
    for (unsigned bit = 0U; bit < 8U; ++bit)
      crc = (crc >> 1U) ^ (0xEDB88320U & (0U - (crc & 1U)));
  }
  return crc ^ 0xFFFFFFFFU;
}

[[nodiscard]] std::array<std::byte, kPayloadBytes>
Encode(const std::string_view level, const runtime::FreeFlyPose& pose) noexcept {
  std::array<std::byte, kPayloadBytes> bytes{};
  std::copy(kMagic.begin(), kMagic.end(), bytes.begin());
  bytes[4] = std::byte{1};
  bytes[5] = static_cast<std::byte>(level.size());
  for (std::size_t i = 0U; i < level.size(); ++i)
    bytes[8U + i] = static_cast<std::byte>(level[i]);
  const std::array<float, 5> values{
      pose.position.x, pose.position.y, pose.position.z, pose.yaw, pose.pitch};
  for (std::size_t i = 0U; i < values.size(); ++i)
    StoreU32(bytes, 16U + i * 4U,
             values[i] == 0.0F ? 0U : std::bit_cast<std::uint32_t>(values[i]));
  StoreU32(bytes, kChecksumOffset,
           Checksum(std::span<const std::byte>{bytes}.first(kChecksumOffset)));
  return bytes;
}

[[nodiscard]] std::expected<runtime::FreeFlyPose, InspectionBookmarkError>
Decode(const persistence::SaveRecord& record, const std::string_view level) noexcept {
  const std::span<const std::byte> bytes{record.value};
  if (record.schema_version != kSchema || bytes.size() != kPayloadBytes ||
      !std::equal(kMagic.begin(), kMagic.end(), bytes.begin()) ||
      bytes[4] != std::byte{1} ||
      bytes[5] != static_cast<std::byte>(level.size()) ||
      bytes[6] != std::byte{0} || bytes[7] != std::byte{0} ||
      LoadU32(bytes, kChecksumOffset) != Checksum(bytes.first(kChecksumOffset)))
    return std::unexpected(InspectionBookmarkError::InvalidRecord);
  for (std::size_t i = 0U; i < 8U; ++i) {
    const std::byte expected = i < level.size()
        ? static_cast<std::byte>(level[i]) : std::byte{0};
    if (bytes[8U + i] != expected)
      return std::unexpected(InspectionBookmarkError::InvalidRecord);
  }
  std::array<float, 5> values{};
  for (std::size_t i = 0U; i < values.size(); ++i) {
    const std::uint32_t bits = LoadU32(bytes, 16U + i * 4U);
    if (bits == 0x80000000U)
      return std::unexpected(InspectionBookmarkError::InvalidRecord);
    values[i] = std::bit_cast<float>(bits);
  }
  const runtime::FreeFlyPose pose{
      .position = {.x = values[0], .y = values[1], .z = values[2]},
      .yaw = values[3], .pitch = values[4]};
  if (!ValidPose(pose))
    return std::unexpected(InspectionBookmarkError::InvalidPose);
  return pose;
}
} // namespace

std::expected<std::optional<runtime::FreeFlyPose>, InspectionBookmarkError>
ReadInspectionBookmark(persistence::SaveDatabase& database, const std::string_view level) noexcept {
  if (!ValidLevel(level))
    return std::unexpected(InspectionBookmarkError::InvalidLevel);
  try {
    const std::string key = MakeKey(level);
    const auto record = database.Read(key);
    if (!record)
      return std::unexpected(InspectionBookmarkError::Storage);
    if (!record->has_value())
      return std::optional<runtime::FreeFlyPose>{};
    if ((**record).key != key)
      return std::unexpected(InspectionBookmarkError::InvalidRecord);
    const auto pose = Decode(**record, level);
    if (!pose)
      return std::unexpected(pose.error());
    return std::optional<runtime::FreeFlyPose>{*pose};
  } catch (...) {
    return std::unexpected(InspectionBookmarkError::Storage);
  }
}

std::expected<void, InspectionBookmarkError>
WriteInspectionBookmark(persistence::SaveDatabase& database, const std::string_view level,
                        const runtime::FreeFlyPose& pose) noexcept {
  if (!ValidLevel(level))
    return std::unexpected(InspectionBookmarkError::InvalidLevel);
  if (!ValidPose(pose))
    return std::unexpected(InspectionBookmarkError::InvalidPose);
  try {
    std::string key = MakeKey(level);
    const auto record = database.Read(key);
    if (!record)
      return std::unexpected(InspectionBookmarkError::Storage);
    auto condition = persistence::SaveWriteCondition::MustBeAbsent();
    const auto bytes = Encode(level, pose);
    if (record->has_value()) {
      if ((**record).key != key)
        return std::unexpected(InspectionBookmarkError::InvalidRecord);
      const auto previous = Decode(**record, level);
      if (!previous)
        return std::unexpected(previous.error());
      if (std::equal(bytes.begin(), bytes.end(), (**record).value.begin()))
        return {};
      condition = persistence::SaveWriteCondition::ExactRevision((**record).revision);
    }
    // Key and payload ownership transfer into the one mutation. No application
    // state changes until the database publishes the guarded commit.
    const auto mutation = persistence::SaveMutation::Put(
        std::move(key), kSchema, std::vector<std::byte>{bytes.begin(), bytes.end()}, condition);
    if (!database.Commit(std::span<const persistence::SaveMutation>{&mutation, 1U}))
      return std::unexpected(InspectionBookmarkError::Storage);
    return {};
  } catch (...) {
    return std::unexpected(InspectionBookmarkError::Storage);
  }
}
} // namespace omega::app
