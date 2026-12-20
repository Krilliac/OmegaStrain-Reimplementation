// Opt-in private-data structural aggregate for the SKM, SKA, SKL and SKAS model-container
// families. Skips (exit 77) unless OPENOMEGA_PRIVATE_RETAIL_DATA names an ISO image or an
// extracted disc folder. Reads only; never writes disc data.
//
// Scope: structural only. A decoded container proves a bounded descriptor family and an
// internally consistent derived layout; it does not verify skeletal, mesh or animation playback.
//
// Privacy: the output is ONE aggregate SUMMARY line. No level code, archive or member name,
// path, hash, offset or payload byte is ever printed, and a nonzero family total below the
// fixed 32-member cohort floor is printed as "suppressed" instead of its value.
//
// For every mounted scope (the shared library plus each available level) this test walks the
// loose files and nested HOG members itself, independently of the product inventory, and:
//   1. decodes every SKM/SKA/SKL/SKAS member with its bounded structural decoder;
//   2. re-derives the SKM/SKA layout (regions, totals) straight from the raw header words and
//      compares them with the descriptor's derived fields (region tiling and sum invariants);
//   3. compares the per-scope member counts with GameDataService::InspectLevelModels /
//      InspectCommonModels, and requires zero failed, skipped and truncated members.
#include "omega/archive/hog_archive.h"
#include "omega/content/game_data_service.h"
#include "omega/retail/ska_container_descriptor.h"
#include "omega/retail/skas_text_envelope_decoder.h"
#include "omega/retail/skl_container_descriptor.h"
#include "omega/retail/skm_container_descriptor.h"
#include "omega/vfs/virtual_file_system.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
using namespace omega;

constexpr std::uint64_t kCohortFloor = 32;
constexpr std::uint32_t kMaximumHogDepth = 4;
constexpr std::uint64_t kMaximumMemberBytes = 64ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaximumScopeEntries = 65'536U;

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

enum class Kind : std::uint8_t
{
    Skm,
    Ska,
    Skl,
    Skas,
};

[[nodiscard]] bool HasSuffix(const std::string_view path, const std::string_view suffix)
{
    if (path.size() < suffix.size())
        return false;
    for (std::size_t index = 0; index < suffix.size(); ++index)
    {
        char value = path[path.size() - suffix.size() + index];
        if (value >= 'a' && value <= 'z')
            value = static_cast<char>(value - 'a' + 'A');
        if (value != suffix[index])
            return false;
    }
    return true;
}

[[nodiscard]] std::optional<Kind> Classify(const std::string_view path)
{
    if (HasSuffix(path, ".SKAS"))
        return Kind::Skas;
    if (HasSuffix(path, ".SKM"))
        return Kind::Skm;
    if (HasSuffix(path, ".SKA"))
        return Kind::Ska;
    if (HasSuffix(path, ".SKL"))
        return Kind::Skl;
    return std::nullopt;
}

struct Totals
{
    std::uint64_t skm = 0;
    std::uint64_t ska = 0;
    std::uint64_t skl = 0;
    std::uint64_t skas = 0;
    // Members that matched a model suffix but failed to read or decode.
    std::uint64_t failed = 0;
    // Archives that could not be indexed, were nested too deeply, or exceeded a member bound.
    std::uint64_t archive_failures = 0;
    std::uint64_t incomplete = 0;
    // Derived-layout checks that disagreed with an independent re-derivation from raw bytes.
    std::uint64_t invariant_violations = 0;

    void Add(const Totals& other)
    {
        skm += other.skm;
        ska += other.ska;
        skl += other.skl;
        skas += other.skas;
        failed += other.failed;
        archive_failures += other.archive_failures;
        incomplete += other.incomplete;
        invariant_violations += other.invariant_violations;
    }
};

[[nodiscard]] std::uint32_t ReadU32(const std::span<const std::byte> bytes, const std::size_t offset)
{
    std::uint32_t value = 0;
    for (unsigned shift = 0; shift < 32; shift += 8)
        value |= std::to_integer<std::uint32_t>(bytes[offset + shift / 8U]) << shift;
    return value;
}

// Independent re-derivation of the SKM layout from the raw chunk table (no decoder code).
[[nodiscard]] bool SkmLayoutMatchesRawBytes(
    const std::span<const std::byte> bytes, const retail::SkmContainerDescriptor& descriptor)
{
    if (bytes.size() < 2U)
        return false;
    const std::uint64_t chunk_count = std::to_integer<std::uint64_t>(bytes[0]);
    const std::uint64_t header = (2U + 2U * chunk_count + 15U) / 16U * 16U;
    if (bytes.size() < header || descriptor.chunks.size() != chunk_count)
        return false;
    std::uint64_t qwords = 0;
    std::uint64_t secondaries = 0;
    for (std::uint64_t index = 0; index < chunk_count; ++index)
    {
        qwords += std::to_integer<std::uint64_t>(bytes[static_cast<std::size_t>(2U + 2U * index)]);
        secondaries +=
            std::to_integer<std::uint64_t>(bytes[static_cast<std::size_t>(3U + 2U * index)]);
    }
    const std::uint64_t logical = header + 16U * qwords;
    if (logical > bytes.size())
        return false;
    return descriptor.aligned_header_region.offset == 0 &&
           descriptor.aligned_header_region.size == header &&
           descriptor.payload_region.offset == header &&
           descriptor.payload_region.size == 16U * qwords &&
           descriptor.tail_region.offset == logical &&
           descriptor.tail_region.size == bytes.size() - logical &&
           descriptor.total_qword_count == qwords &&
           descriptor.total_secondary_count == secondaries &&
           descriptor.logical_extent.observed_bytes == logical &&
           header + descriptor.payload_region.size + descriptor.tail_region.size == bytes.size();
}

// Independent re-derivation of the SKA counted-word layout from the raw header words.
[[nodiscard]] bool SkaLayoutMatchesRawBytes(
    const std::span<const std::byte> bytes, const retail::SkaContainerDescriptor& descriptor)
{
    if (bytes.size() < 112U)
        return false;
    const std::uint64_t word_0x04 = ReadU32(bytes, 4);
    const std::uint64_t word_0x08 = ReadU32(bytes, 8);
    const std::uint64_t word_0x10 = ReadU32(bytes, 16);
    const std::uint64_t groups = word_0x04 + (word_0x10 == 0 ? 1U : 0U);
    const std::uint64_t counted_bytes = 4U * word_0x08 * groups;
    const std::uint64_t logical = 112U + counted_bytes;
    const bool exceeds = logical > bytes.size();
    const std::uint64_t tail_offset = exceeds ? bytes.size() : logical;
    return descriptor.header_region.offset == 0 && descriptor.header_region.size == 112U &&
           descriptor.counted_group_count == groups &&
           descriptor.counted_words_per_group == word_0x08 &&
           descriptor.counted_region.offset == 112U &&
           descriptor.counted_region.size == counted_bytes &&
           descriptor.tail_region.offset == tail_offset &&
           descriptor.tail_region.size == bytes.size() - tail_offset &&
           descriptor.logical_extent.observed_bytes == logical &&
           (exceeds == (descriptor.logical_extent.relation ==
                           retail::ObservedExtentRelation::ExceedsInput));
}

struct Walker
{
    const vfs::VirtualFileSystem& files;
    Totals totals;

    struct Source
    {
        const vfs::VirtualFileSystem* files = nullptr;
        std::string path;
    };

    static std::expected<void, std::string> ReadExact(
        void* context, const std::uint64_t offset, const std::span<std::byte> output)
    {
        const auto& source = *static_cast<const Source*>(context);
        return source.files->ReadRange(source.path, offset, output);
    }

    void DecodeMember(const Kind kind, const std::span<const std::byte> bytes)
    {
        switch (kind)
        {
        case Kind::Skm:
        {
            const auto descriptor = retail::InspectSkmContainer(bytes);
            if (!descriptor)
            {
                ++totals.failed;
                return;
            }
            ++totals.skm;
            if (!SkmLayoutMatchesRawBytes(bytes, *descriptor))
                ++totals.invariant_violations;
            return;
        }
        case Kind::Ska:
        {
            const auto descriptor = retail::InspectSkaContainer(bytes);
            if (!descriptor)
            {
                ++totals.failed;
                return;
            }
            ++totals.ska;
            if (!SkaLayoutMatchesRawBytes(bytes, *descriptor))
                ++totals.invariant_violations;
            return;
        }
        case Kind::Skl:
        {
            if (!retail::InspectSklContainer(bytes))
            {
                ++totals.failed;
                return;
            }
            ++totals.skl;
            return;
        }
        case Kind::Skas:
        {
            const auto envelope = retail::DecodeSkasTextEnvelope(bytes);
            if (!envelope)
            {
                ++totals.failed;
                return;
            }
            // The envelope's own fixed counts must agree with its owned line table.
            if (envelope->lines.size() != retail::kSkasLineCount ||
                envelope->blank_line_count != retail::kSkasBlankLineCount ||
                envelope->single_colon_line_count != retail::kSkasSingleColonLineCount)
                ++totals.invariant_violations;
            ++totals.skas;
            return;
        }
        }
    }

    // Offsets are absolute within the root file; HogIndex validates every member range.
    void Inspect(Source& source, const std::uint64_t root_size, const std::uint64_t offset,
        const std::uint64_t size, const std::string& normalized_name, const std::uint32_t depth)
    {
        if (const auto kind = Classify(normalized_name))
        {
            if (size > kMaximumMemberBytes)
            {
                ++totals.incomplete;
                return;
            }
            std::vector<std::byte> payload(static_cast<std::size_t>(size));
            if (!ReadExact(&source, offset, payload))
            {
                ++totals.failed;
                return;
            }
            DecodeMember(*kind, payload);
            return;
        }
        if (!HasSuffix(normalized_name, ".HOG"))
            return;
        if (depth >= kMaximumHogDepth)
        {
            ++totals.incomplete;
            return;
        }
        const archive::HogReadSource read_source{
            .size = root_size, .context = &source, .read_exact = &Walker::ReadExact};
        auto index = depth == 0
            ? archive::HogIndex::Open(read_source)
            : archive::HogIndex::OpenRange(
                  read_source, archive::HogFileRange{.offset = offset, .size = size});
        if (!index)
        {
            ++totals.archive_failures;
            return;
        }
        for (const auto& entry : index->entries())
        {
            const auto normalized = vfs::NormalizeGamePath(entry.name);
            if (!normalized)
            {
                ++totals.incomplete;
                continue;
            }
            if (entry.offset > UINT64_MAX - offset)
            {
                ++totals.incomplete;
                continue;
            }
            Inspect(source, root_size, offset + entry.offset, entry.size, *normalized, depth + 1U);
        }
    }

    [[nodiscard]] bool WalkScope(const std::string& prefix)
    {
        const auto entries = files.ListFileEntriesChecked(prefix, kMaximumScopeEntries);
        if (!entries)
            return false;
        bool present = false;
        for (const auto& entry : *entries)
        {
            if (entry.game_path.size() <= prefix.size() || entry.game_path[prefix.size()] != '/')
                continue;
            present = true;
            Source source{.files = &files, .path = entry.game_path};
            Inspect(source, entry.byte_size, 0, entry.byte_size, entry.game_path, 0);
        }
        return present;
    }
};

[[nodiscard]] bool IsSuppressed(const std::uint64_t value)
{
    return value != 0 && value < kCohortFloor;
}

[[nodiscard]] std::string Shown(const std::uint64_t value)
{
    if (IsSuppressed(value))
        return "suppressed";
    return std::to_string(value);
}

[[nodiscard]] bool SameCounts(const Totals& walked, const content::MountedModelInventory& inventory)
{
    return walked.skm == inventory.skm && walked.ska == inventory.ska &&
           walked.skl == inventory.skl && walked.skas == inventory.skas;
}

[[nodiscard]] bool InventoryClean(const content::MountedModelInventory& inventory)
{
    return inventory.failed == 0 && inventory.archive_failures == 0 &&
           inventory.archive_skipped == 0 && !inventory.truncated;
}
} // namespace

int main()
{
    const auto root = PrivateRetailDataPath();
    if (!root)
    {
        // 77 is registered as SKIP_RETURN_CODE so CTest reports "Not Run", not "Passed".
        std::cout << "SKIP model_structure_disc_tests: OPENOMEGA_PRIVATE_RETAIL_DATA is unset\n";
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

    // The test mounts the same source for its own independent walk.
    vfs::VirtualFileSystem files;
    std::error_code status_error;
    const auto status = std::filesystem::status(*root, status_error);
    std::expected<void, std::string> mounted = std::unexpected("unsupported source");
    if (!status_error && std::filesystem::is_directory(status))
        mounted = files.MountDirectory(*root);
    else if (!status_error && std::filesystem::is_regular_file(status))
        mounted = files.MountIso9660(*root);
    if (!mounted)
    {
        std::cout << "ERROR independent mount failed\n";
        return 1;
    }
    files.Freeze();

    Totals shared;
    Totals level_scope;
    std::uint64_t scopes = 0;
    std::uint64_t level_scopes = 0;
    std::uint64_t parity_mismatches = 0;
    std::uint64_t inventory_unclean = 0;
    std::uint64_t scope_errors = 0;

    {
        Walker walker{.files = files, .totals = {}};
        const bool present = walker.WalkScope("GAMEDATA/COMMON");
        const auto inventory = service->InspectCommonModels();
        if (!present || !inventory)
        {
            ++scope_errors;
        }
        else
        {
            ++scopes;
            if (!SameCounts(walker.totals, *inventory))
                ++parity_mismatches;
            if (!InventoryClean(*inventory))
                ++inventory_unclean;
            shared = walker.totals;
        }
    }

    for (const content::AvailableLevelInfo& info : *levels)
    {
        Walker walker{.files = files, .totals = {}};
        const bool present = walker.WalkScope("GAMEDATA/" + info.level_code);
        const auto inventory = service->InspectLevelModels(info.level_code);
        if (!present || !inventory)
        {
            ++scope_errors;
            continue;
        }
        ++scopes;
        ++level_scopes;
        if (!SameCounts(walker.totals, *inventory))
            ++parity_mismatches;
        if (!InventoryClean(*inventory))
            ++inventory_unclean;
        level_scope.Add(walker.totals);
    }

    Totals all = shared;
    all.Add(level_scope);
    const std::uint64_t containers = all.skm + all.ska + all.skl + all.skas;
    const bool any_family_suppressed = IsSuppressed(shared.skm) || IsSuppressed(shared.skl) ||
                                       IsSuppressed(shared.ska) || IsSuppressed(shared.skas) ||
                                       IsSuppressed(level_scope.skm) ||
                                       IsSuppressed(level_scope.skl) ||
                                       IsSuppressed(level_scope.ska) ||
                                       IsSuppressed(level_scope.skas);

    std::cout << "SUMMARY model_structure_disc_tests: scopes=" << scopes
              << " level_scopes=" << level_scopes
              << " containers=" << (any_family_suppressed ? "suppressed" : Shown(containers))
              << " shared{skm=" << Shown(shared.skm) << " skl=" << Shown(shared.skl)
              << " ska=" << Shown(shared.ska) << " skas=" << Shown(shared.skas)
              << "} level{skm=" << Shown(level_scope.skm) << " skl=" << Shown(level_scope.skl)
              << " ska=" << Shown(level_scope.ska) << " skas=" << Shown(level_scope.skas)
              << "} failed=" << all.failed << " archive_failures=" << all.archive_failures
              << " incomplete=" << all.incomplete
              << " invariant_violations=" << all.invariant_violations
              << " parity_mismatches=" << parity_mismatches
              << " inventory_unclean=" << inventory_unclean << " scope_errors=" << scope_errors
              << "\n";

    // Non-vacuity: a scan regression that finds nothing would otherwise agree on zero everywhere.
    if (scope_errors != 0 || shared.skm + shared.skl == 0 ||
        level_scope.skm + level_scope.skl == 0 || all.skm == 0 || all.skl == 0)
    {
        std::cout << "ERROR scan found no model containers in a required scope\n";
        return 1;
    }
    return (all.failed == 0 && all.archive_failures == 0 && all.incomplete == 0 &&
               all.invariant_violations == 0 && parity_mismatches == 0 && inventory_unclean == 0)
        ? 0
        : 1;
}
