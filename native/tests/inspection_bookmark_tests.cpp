#include "inspection_bookmark.h"

#include "omega/persistence/save_database.h"
#include "omega/runtime/free_fly_camera.h"

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {
using omega::app::InspectionBookmarkError;
using omega::app::ReadInspectionBookmark;
using omega::app::WriteInspectionBookmark;
using omega::persistence::SaveDatabase;
using omega::persistence::SaveMutation;
using omega::persistence::SaveRecord;
using omega::runtime::FreeFlyPose;

static_assert(noexcept(ReadInspectionBookmark(std::declval<SaveDatabase&>(), "A1")));
static_assert(noexcept(WriteInspectionBookmark(std::declval<SaveDatabase&>(), "A1",
                                               std::declval<const FreeFlyPose&>())));

int failures = 0;

void Check(bool condition, std::string_view message) {
  if (!condition) {
    ++failures;
    std::cerr << "FAILED: " << message << '\n';
  }
}

template <class T>
void CheckError(const std::expected<T, InspectionBookmarkError>& result,
                InspectionBookmarkError error, std::string_view message) {
  Check(!result && result.error() == error, message);
}

// Delete only the three known database fixture leaves. Never recursively delete
// a computed directory or an unexpected file left by a failing implementation.
class TempDirectory final {
public:
  TempDirectory() {
    static std::atomic<unsigned> sequence{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
      path_ = std::filesystem::temp_directory_path() /
          ("openomega-bookmark-test-" + std::to_string(stamp) + "-" +
           std::to_string(sequence.fetch_add(1)));
      std::error_code error;
      if (std::filesystem::create_directory(path_, error))
        return;
      if (error)
        throw std::runtime_error("cannot create bookmark test directory");
    }
    throw std::runtime_error("cannot reserve unique bookmark test directory");
  }
  ~TempDirectory() {
    for (const auto leaf : {omega::persistence::kSaveDatabaseSlotAFileName,
                            omega::persistence::kSaveDatabaseSlotBFileName,
                            omega::persistence::kSaveDatabaseLockFileName}) {
      std::error_code error;
      std::filesystem::remove(path_ / std::string(leaf), error);
      Check(!error, "remove known bookmark fixture leaf");
    }
    std::error_code error;
    std::filesystem::remove(path_, error);
    Check(!error, "remove empty bookmark fixture directory");
  }
  TempDirectory(const TempDirectory&) = delete;
  TempDirectory& operator=(const TempDirectory&) = delete;
  const std::filesystem::path& path() const noexcept { return path_; }
private:
  std::filesystem::path path_;
};

bool SamePoseBits(const FreeFlyPose& a, const FreeFlyPose& b) {
  const std::array av{a.position.x, a.position.y, a.position.z, a.yaw, a.pitch};
  const std::array bv{b.position.x, b.position.y, b.position.z, b.yaw, b.pitch};
  for (std::size_t i = 0; i < av.size(); ++i)
    if (std::bit_cast<std::uint32_t>(av[i]) != std::bit_cast<std::uint32_t>(bv[i]))
      return false;
  return true;
}

void CheckPose(SaveDatabase& database, std::string_view level,
               const FreeFlyPose& expected) {
  const auto result = ReadInspectionBookmark(database, level);
  Check(result && *result && SamePoseBits(**result, expected),
        "bookmark preserves each float exactly");
}

bool PutRecord(SaveDatabase& database, const SaveRecord& record) {
  const std::array mutation{
      SaveMutation::Put(record.key, record.schema_version, record.value)};
  const auto result = database.Commit(mutation);
  Check(result.has_value(), "commit captured/tampered bookmark fixture");
  return result.has_value();
}

void TestRoundTripAndUpdates() {
  TempDirectory directory;
  const FreeFlyPose first{{1.25F, -2.5F, 12345.625F}, -0.75F, 0.5F};
  const FreeFlyPose second{{-1000000.0F, 1000000.0F, 0.0F},
                           std::numbers::pi_v<float>, -1.55F};
  {
    auto opened = SaveDatabase::Open({.directory = directory.path()});
    Check(opened.has_value(), "open fresh database");
    if (!opened) return;
    auto& database = *opened;
    const auto missing = ReadInspectionBookmark(database, "A1");
    Check(missing && !*missing, "missing bookmark is empty success");
    Check(database.generation() == 0, "missing read does not commit");
    Check(WriteInspectionBookmark(database, "A1", first).has_value(), "save first level");
    Check(WriteInspectionBookmark(database, "Z9ABCDEF", second).has_value(),
          "accept eight-character level and inclusive pose limits");
    CheckPose(database, "A1", first);
    CheckPose(database, "Z9ABCDEF", second);
    const auto record = database.Read("viewer/bookmarks/a1");
    Check(record && *record && (**record).schema_version == 1,
          "bookmark uses canonical lowercase key and schema one");
    if (!record || !*record) return;
    const auto generation = database.generation();
    Check(WriteInspectionBookmark(database, "A1", first).has_value(), "identical save succeeds");
    const auto unchanged = database.Read("viewer/bookmarks/a1");
    Check(database.generation() == generation && unchanged && *unchanged &&
              (**unchanged).revision == (**record).revision &&
              (**unchanged).value == (**record).value,
          "identical save preserves generation, revision and payload");
    Check(WriteInspectionBookmark(database, "A1", second).has_value(), "explicit pose update succeeds");
    Check(database.generation() == generation + 1, "explicit update commits once");
    CheckPose(database, "A1", second);
    CheckPose(database, "Z9ABCDEF", second);
    Check(WriteInspectionBookmark(database, "0", {}).has_value(), "single digit level and zero pose accepted");
  }
  auto reopened = SaveDatabase::Open({.directory = directory.path()});
  Check(reopened.has_value(), "reopen saved database");
  if (!reopened) return;
  CheckPose(*reopened, "A1", second);
  CheckPose(*reopened, "Z9ABCDEF", second);
  CheckPose(*reopened, "0", {});
}

void TestInvalidInput() {
  TempDirectory directory;
  auto opened = SaveDatabase::Open({.directory = directory.path()});
  Check(opened.has_value(), "open input validation database");
  if (!opened) return;
  auto& database = *opened;
  const FreeFlyPose valid{{1, 2, 3}, 0.5F, -0.25F};
  Check(WriteInspectionBookmark(database, "A1", valid).has_value(), "seed validation bookmark");
  const auto generation = database.generation();
  const std::array invalid_levels{
      std::string{}, std::string{"ABCDEFGHI"}, std::string{"a1"},
      std::string{"A/B"}, std::string{"A B"}, std::string{"A_1"},
      std::string{"A.1"}, std::string{"A\0B", 3}, std::string{"\xC0", 1}};
  for (const auto& level : invalid_levels) {
    CheckError(ReadInspectionBookmark(database, level), InspectionBookmarkError::InvalidLevel,
               "read rejects invalid level");
    CheckError(WriteInspectionBookmark(database, level, valid), InspectionBookmarkError::InvalidLevel,
               "write rejects invalid level");
  }
  const std::array bad_floats{
      std::numeric_limits<float>::quiet_NaN(),
      std::numeric_limits<float>::infinity(),
      -std::numeric_limits<float>::infinity()};
  for (std::size_t component = 0; component < 5; ++component) {
    auto bad = valid;
    const std::array fields{&bad.position.x, &bad.position.y, &bad.position.z, &bad.yaw, &bad.pitch};
    for (float value : bad_floats) {
      *fields[component] = value;
      CheckError(WriteInspectionBookmark(database, "A1", bad), InspectionBookmarkError::InvalidPose,
                 "each nonfinite pose component rejected");
    }
    const float limit = component < 3 ? 1000000.0F :
                        component == 3 ? std::numbers::pi_v<float> : 1.55F;
    for (float sign : {-1.0F, 1.0F}) {
      *fields[component] = sign * std::nextafter(limit, std::numeric_limits<float>::infinity());
      CheckError(WriteInspectionBookmark(database, "A1", bad), InspectionBookmarkError::InvalidPose,
                 "next float beyond each signed limit rejected");
      *fields[component] = sign * limit;
      Check(WriteInspectionBookmark(database, "BOUND", bad).has_value(),
            "each signed pose boundary accepted");
    }
  }
  CheckPose(database, "A1", valid);
  // Only the deliberately valid BOUND writes may have advanced the database.
  Check(database.generation() == generation + 10, "rejected writes never advance generation");
}

// Schema authority: native/apps/openomega/inspection_bookmark.h (W28).
// W28 native bookmark schema: 40 bytes, five LE binary32 fields at offset 16,
// followed by IEEE CRC32 at offset 36 over the preceding 36 bytes. Mutations
// start with an actual writer-produced payload, not invented golden bytes.
void StoreU32(std::vector<std::byte>& bytes, std::size_t offset, std::uint32_t value) {
  for (std::size_t i = 0; i < 4; ++i)
    bytes[offset + i] = static_cast<std::byte>((value >> (8 * i)) & 0xffU);
}

void RefreshCrc(std::vector<std::byte>& bytes) {
  std::uint32_t crc = 0xffffffffU;
  for (std::size_t i = 0; i < 36; ++i) {
    crc ^= std::to_integer<std::uint8_t>(bytes[i]);
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
  }
  StoreU32(bytes, 36, crc ^ 0xffffffffU);
}

void CheckRejectedRecord(SaveDatabase& database, const SaveRecord& record,
                         InspectionBookmarkError expected) {
  if (!PutRecord(database, record)) return;
  const auto generation = database.generation();
  CheckError(ReadInspectionBookmark(database, "A1"), expected, "read rejects tampered record");
  CheckError(WriteInspectionBookmark(database, "A1", {}), expected,
             "write refuses to overwrite rejected record");
  const auto after = database.Read(record.key);
  Check(database.generation() == generation && after && *after &&
            (**after).schema_version == record.schema_version && (**after).value == record.value,
        "rejected overwrite preserves original record and generation");
}

void TestMalformedAndFutureRecords() {
  TempDirectory directory;
  auto opened = SaveDatabase::Open({.directory = directory.path()});
  Check(opened.has_value(), "open record validation database");
  if (!opened) return;
  auto& database = *opened;
  Check(WriteInspectionBookmark(database, "A1", {}).has_value(), "capture canonical writer payload");
  const auto captured = database.Read("viewer/bookmarks/a1");
  Check(captured && *captured, "read captured record");
  if (!captured || !*captured) return;
  const SaveRecord canonical = **captured;
  Check(canonical.value.size() == 40, "schema one has documented fixed size");
  if (canonical.value.size() != 40) return;
  // The database rejects schema zero before the bookmark reader can see it.
  const auto original_generation = database.generation();
  const std::array zero_schema{SaveMutation::Put(canonical.key, 0U, canonical.value)};
  const auto rejected = database.Commit(zero_schema);
  Check(!rejected && rejected.error().code ==
          omega::persistence::SaveDatabaseErrorCode::InvalidMutation &&
          database.generation() == original_generation,
        "schema zero is refused by the storage layer without publishing");
  CheckPose(database, "A1", {});
  for (auto schema : {2U, std::numeric_limits<std::uint32_t>::max()}) {
    auto record = canonical;
    record.schema_version = schema;
    CheckRejectedRecord(database, record, InspectionBookmarkError::InvalidRecord);
  }
  for (std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{39}, std::size_t{41}}) {
    auto record = canonical;
    record.value.resize(size);
    CheckRejectedRecord(database, record, InspectionBookmarkError::InvalidRecord);
  }
  // Independently flip every byte: includes header, identity, floats and CRC.
  for (std::size_t i = 0; i < canonical.value.size(); ++i) {
    auto record = canonical;
    record.value[i] ^= std::byte{1};
    CheckRejectedRecord(database, record, InspectionBookmarkError::InvalidRecord);
  }
  for (std::size_t offset : {std::size_t{4}, std::size_t{6}, std::size_t{15}}) {
    auto record = canonical;
    record.value[offset] ^= std::byte{2};
    RefreshCrc(record.value);
    CheckRejectedRecord(database, record, InspectionBookmarkError::InvalidRecord);
  }
  auto negative_zero = canonical;
  StoreU32(negative_zero.value, 16, std::bit_cast<std::uint32_t>(-0.0F));
  RefreshCrc(negative_zero.value);
  CheckRejectedRecord(database, negative_zero, InspectionBookmarkError::InvalidRecord);
  for (std::size_t component = 0; component < 5; ++component) {
    for (float invalid : {std::numeric_limits<float>::infinity(),
                          std::numeric_limits<float>::quiet_NaN(), 1000001.0F}) {
      auto record = canonical;
      StoreU32(record.value, 16 + component * 4, std::bit_cast<std::uint32_t>(invalid));
      RefreshCrc(record.value);
      CheckRejectedRecord(database, record, InspectionBookmarkError::InvalidPose);
    }
  }
  Check(WriteInspectionBookmark(database, "B2", {}).has_value(), "capture other level payload");
  const auto other = database.Read("viewer/bookmarks/b2");
  Check(other && *other, "read other level payload");
  if (other && *other) {
    auto wrong_level = **other;
    wrong_level.key = canonical.key;
    CheckRejectedRecord(database, wrong_level, InspectionBookmarkError::InvalidRecord);
    CheckPose(database, "B2", {});
  }
}

void TestStorageFailureAndCanonicalZero() {
  TempDirectory directory;
  auto opened = SaveDatabase::Open({.directory = directory.path(), .limits = {.max_records = 1}});
  Check(opened.has_value(), "open bounded database");
  if (!opened) return;
  FreeFlyPose zero{{-0.0F, -0.0F, -0.0F}, -0.0F, -0.0F};
  Check(WriteInspectionBookmark(*opened, "A1", zero).has_value(), "negative zero input canonicalizes");
  CheckPose(*opened, "A1", {});
  const auto generation = opened->generation();
  Check(WriteInspectionBookmark(*opened, "A1", {}).has_value(), "positive zero is identical to saved negative zero");
  Check(opened->generation() == generation, "zero normalization skips redundant commit");
  CheckError(WriteInspectionBookmark(*opened, "B2", {}), InspectionBookmarkError::Storage,
             "ordinary database capacity failure maps to storage");
  Check(opened->generation() == generation, "failed storage write preserves generation");
  CheckPose(*opened, "A1", {});
  const auto missing = ReadInspectionBookmark(*opened, "B2");
  Check(missing && !*missing, "failed write leaves target absent");
  auto owner = std::move(*opened);
  CheckError(ReadInspectionBookmark(*opened, "A1"), InspectionBookmarkError::Storage,
             "invalid database read maps to storage");
  CheckError(WriteInspectionBookmark(*opened, "A1", {}), InspectionBookmarkError::Storage,
             "invalid database write maps to storage");
  CheckPose(owner, "A1", {});
}
} // namespace

int main() {
  try {
    TestRoundTripAndUpdates();
    TestInvalidInput();
    TestMalformedAndFutureRecords();
    TestStorageFailureAndCanonicalZero();
  } catch (const std::exception& error) {
    std::cerr << "FAILED: exception: " << error.what() << '\n';
    ++failures;
  }
  if (failures) return 1;
  std::cout << "inspection bookmark tests passed\n";
  return 0;
}
